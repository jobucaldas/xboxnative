// SPDX-License-Identifier: GPL-3.0-or-later
// GameInput bridge: export routing, v0..v4 version negotiation, and the pad,
// keyboard and mouse snapshots it reports from the launcher's sources.
// c++ -std=c++17 -O2 -Wall -Wextra -Werror core-test.cpp && ./a.out
#include "core.h"
#include <cstdio>
#include <cstdlib>
#include <atomic>

using namespace gameinput_core;

static unsigned checks;
#define CHECK(x) do { ++checks; if (!(x)) { std::fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

// The fake launcher: four XInput slots and the record's hardware totals.
static PadSample pads[4];
static uwph_input::Totals totals;
static bool have_totals = false;
static std::recursive_mutex user32_input_mutex;
static std::mutex hardware_snapshot_mutex;
static std::mutex totals_signal_mutex;
static std::condition_variable totals_signal_cv;
static bool pause_totals_after_copy = false, totals_copy_paused = false, release_totals_copy = false;
static uint64_t clock_us = 1000;
static unsigned rumbled_slot = 99, rumble_calls; static uint64_t rumbled_connection_id; static uint16_t rumbled_low, rumbled_high;
static bool block_rumble, rumble_entered, rumble_release;
static std::mutex rumble_mutex;
static std::condition_variable rumble_cv;
static bool fake_pad(unsigned slot, PadSample* out) {
    std::lock_guard<std::mutex> lock(hardware_snapshot_mutex);
    if (slot >= 4 || !pads[slot].connected) return false;
    *out = pads[slot];
    return true;
}
static bool fake_totals(uwph_input::Totals* out) {
    bool available;
    {
        std::lock_guard<std::mutex> lock(hardware_snapshot_mutex);
        available = have_totals;
        if (available) *out = totals;
    }
    {
        std::unique_lock<std::mutex> lock(totals_signal_mutex);
        if (pause_totals_after_copy) {
            pause_totals_after_copy = false; totals_copy_paused = true; totals_signal_cv.notify_all();
            totals_signal_cv.wait(lock, [] { return release_totals_copy; });
        }
    }
    return available;
}
static uint64_t fake_now() { return clock_us; }
static uint32_t fake_rumble(unsigned slot, uint64_t connection_id, uint16_t low, uint16_t high) {
    std::unique_lock<std::mutex> lock(rumble_mutex);
    if (block_rumble) { rumble_entered = true; rumble_cv.notify_all(); rumble_cv.wait(lock, [] { return rumble_release; }); }
    ++rumble_calls; rumbled_slot = slot; rumbled_connection_id = connection_id; rumbled_low = low; rumbled_high = high;
    return 0;
}

static std::vector<uint32_t> device_events;   // device index << 8 | current status
static void GI_CALL on_device(uint64_t, void*, void* device, uint64_t, uint32_t current, uint32_t) {
    device_events.push_back(static_cast<Device*>(device)->index << 8 | current);
}
static std::vector<GamepadState> reading_events;
static void GI_CALL on_reading(uint64_t, void*, void* reading, bool) {
    auto r = static_cast<Reading*>(reading);
    GamepadState g{};
    if (r->vtbl->GetGamepadState(r, &g)) reading_events.push_back(g);
}
static unsigned reading_a, reading_b;
static std::vector<uint32_t> keyboard_reading_counts, mouse_reading_buttons;
static void GI_CALL on_input_reading(uint64_t, void*, void* reading, bool) {
    auto r = static_cast<Reading*>(reading);
    if (r->vtbl->GetInputKind(r) == kind_keyboard) keyboard_reading_counts.push_back(r->vtbl->GetKeyCount(r));
    else if (r->vtbl->GetInputKind(r) == kind_mouse) {
        MouseState state{};
        if (r->vtbl->GetMouseState(r, &state)) mouse_reading_buttons.push_back(state.buttons);
    }
}
static void GI_CALL on_reading_a(uint64_t, void*, void*, bool) { ++reading_a; }
static void GI_CALL on_reading_b(uint64_t, void*, void*, bool) { ++reading_b; }
static void GI_CALL throwing_reading(uint64_t, void*, void*, bool) { throw 1; }
static void fake_callback_invoke(GuestCall call, void* context) { try { call(context); } catch (...) {} }
static std::atomic<bool> poller_attached{false}, poller_callback_saw_attach{false};
static std::atomic<unsigned> poller_attach_count{0}, poller_detach_count{0};
static std::mutex poller_mutex;
static std::condition_variable poller_cv;
static void fake_poller_runner(PollerLoop loop, void* context) {
    poller_attached.store(true); ++poller_attach_count;
    loop(context);
    poller_attached.store(false); ++poller_detach_count; poller_cv.notify_all();
}
static void GI_CALL on_poller_device(uint64_t, void*, void*, uint64_t, uint32_t, uint32_t) {
    poller_callback_saw_attach.store(poller_attached.load());
    poller_cv.notify_all();
}
static Factory* reentrant_factory = nullptr;
static std::mutex reentrant_mutex;
static std::condition_variable reentrant_cv;
static uint64_t reentrant_nested_token = 0;
static bool reentrant_entered = false, external_registration_done = false;
static std::atomic<HR> external_registration_result{e_notimpl}, nested_registration_result{e_notimpl};
static void GI_CALL reentrant_poller_callback(uint64_t token, void*, void*, uint64_t, uint32_t, uint32_t) {
    reentrant_factory->vtbl->StopCallback(reentrant_factory, token);
    { std::unique_lock<std::mutex> lock(reentrant_mutex); reentrant_entered = true; reentrant_cv.notify_all(); reentrant_cv.wait(lock, [] { return external_registration_done; }); }
    nested_registration_result.store(reentrant_factory->vtbl->RegisterDeviceCallback(reentrant_factory, nullptr, kind_keyboard,
        status_connected, enumerate_async, nullptr, on_device, &reentrant_nested_token));
}
static std::atomic<bool> exit_cleanup_unregistered{false}, exit_cleanup_unlocked{false};
static Factory* exit_cleanup_factory = nullptr;
static Hub* exit_cleanup_hub = nullptr;
static void GI_CALL exit_cleanup_reading(uint64_t token, void*, void*, bool) {
    gameinput_core::drain_exit_cleanups();
    std::thread probe([token] {
        const bool unlocked = exit_cleanup_hub->dispatching.try_lock();
        if (unlocked) exit_cleanup_hub->dispatching.unlock();
        exit_cleanup_unlocked.store(unlocked);
        exit_cleanup_unregistered.store(exit_cleanup_factory->vtbl->UnregisterCallback(exit_cleanup_factory, token, 0));
    });
    probe.join();
}
static std::atomic<bool> exit_enum_seen{false}, exit_enum_cleaned{false}, exit_enum_unregistered{false};
static void GI_CALL exit_cleanup_enum(uint64_t token, void*, void*, uint64_t, uint32_t, uint32_t) {
    if (exit_enum_seen.exchange(true)) return;
    gameinput_core::drain_exit_cleanups();
    std::thread probe([token] {
        bool zero_enums = false;
        {
            std::lock_guard<std::mutex> lock(exit_cleanup_hub->mutex);
            zero_enums = exit_cleanup_hub->active_enumerations == 0;
        }
        exit_enum_cleaned.store(zero_enums);
        exit_enum_unregistered.store(exit_cleanup_factory->vtbl->UnregisterCallback(exit_cleanup_factory, token, 0));
    });
    probe.join();
}
static void GI_CALL noop_device(uint64_t, void*, void*, uint64_t, uint32_t, uint32_t) {}
static std::mutex poller_race_mutex;
static std::condition_variable poller_race_cv;
static bool poller_race_entered = false, poller_race_release = false;
static void GI_CALL blocking_poller_race(uint64_t, void*, void*, uint64_t, uint32_t, uint32_t) {
    std::unique_lock<std::mutex> lock(poller_race_mutex);
    poller_race_entered = true;
    poller_race_cv.notify_all();
    poller_race_cv.wait(lock, [] { return poller_race_release; });
}
static Factory* callback_factory = nullptr;
static std::mutex overlap_mutex;
static std::condition_variable overlap_cv;
static bool overlap_entered, overlap_release;
static std::atomic<unsigned> overlap_calls{0};
static std::atomic<bool> overlap_unregistered{false};
static std::atomic<long long> overlap_wait_ms{0};
static void GI_CALL overlap_device(uint64_t token, void*, void*, uint64_t, uint32_t, uint32_t) {
    if (overlap_calls.fetch_add(1) == 0) {
        std::unique_lock<std::mutex> lock(overlap_mutex);
        overlap_entered = true; overlap_cv.notify_all();
        overlap_cv.wait(lock, [] { return overlap_release; });
    } else {
        const auto start = std::chrono::steady_clock::now();
        overlap_unregistered.store(callback_factory->vtbl->UnregisterCallback(callback_factory, token, 1000000));
        overlap_wait_ms.store(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
    }
}
static std::mutex blocking_mutex;
static std::condition_variable blocking_cv;
static bool blocking_entered, blocking_release;
static std::atomic<uint64_t> blocking_token{0};
static std::atomic<uint64_t> cross_thread_token{0}, cross_thread_timeout{0};
static std::atomic<bool> cross_thread_result{true};
static void GI_CALL unregister_other(uint64_t, void*, void*, bool) {
    cross_thread_result.store(callback_factory->vtbl->UnregisterCallback(callback_factory, cross_thread_token.load(), cross_thread_timeout.load()));
}
static void GI_CALL blocking_device(uint64_t token, void*, void*, uint64_t, uint32_t, uint32_t) {
    blocking_token.store(token);
    std::unique_lock<std::mutex> lock(blocking_mutex);
    blocking_entered = true;
    blocking_cv.notify_all();
    blocking_cv.wait(lock, [] { return blocking_release; });
}

int main() {
    Hub& h = hub();
    h.threaded = false;   // callbacks run from pump(), deterministically
    Factory* gi = nullptr;

    // Routing: both DLL names, both exports, case-insensitive DLL, exact symbol.
    CHECK(resolve("gameinput.dll", "GameInputCreate") == reinterpret_cast<uintptr_t>(&create));
    CHECK(resolve("GAMEINPUT.DLL", "GameInputInitialize") == reinterpret_cast<uintptr_t>(&initialize));
    CHECK(resolve("GameInputRedist.dll", "GameInputCreate") == reinterpret_cast<uintptr_t>(&create));
    CHECK(resolve("gameinputredist.dll", "GameInputInitialize") == reinterpret_cast<uintptr_t>(&initialize));
    CHECK(!resolve("gameinput.dll", "gameinputcreate"));
    CHECK(!resolve("gameinput.dll", "DllCanUnloadNow"));
    CHECK(!resolve("gameinput.dll", nullptr));
    CHECK(!resolve("xinput1_4.dll", "GameInputCreate"));
    CHECK(!resolve(nullptr, "GameInputCreate"));

    // ABI: vtable slot counts of the v0 interfaces (IUnknown + methods).
    CHECK(sizeof(FactoryVtbl) == sizeof(void*) * (3 + 19));
    CHECK(sizeof(ReadingVtbl) == sizeof(void*) * (3 + 22));
    CHECK(sizeof(DeviceVtbl) == sizeof(void*) * (3 + 19));

    // Version negotiation: v0 (and IUnknown) only; v1..v4 are E_NOINTERFACE.
    void* out = reinterpret_cast<void*>(1);
    CHECK(initialize(&iid_game_input[0], &out) == s_ok && out == &h.object);
    gi = static_cast<Factory*>(out);
    callback_factory = gi;
    for (unsigned v = 1; v < 5; ++v) {
        out = reinterpret_cast<void*>(1);
        CHECK(initialize(&iid_game_input[v], &out) == e_nointerface && !out);
        out = reinterpret_cast<void*>(1);
        CHECK(gi->vtbl->QueryInterface(gi, &iid_game_input[v], &out) == e_nointerface && !out);
    }
    CHECK(initialize(&iid_unknown, &out) == s_ok && out == gi);
    CHECK(initialize(&iid_device_v0, &out) == e_nointerface && !out);
    CHECK(initialize(&iid_game_input[0], nullptr) == e_pointer);
    CHECK(create(&out) == s_ok && out == gi);
    CHECK(create(nullptr) == e_pointer);

    // No sources bound: nothing is connected and nothing is invented.
    Reading* r = nullptr;
    CHECK(gi->vtbl->GetCurrentReading(gi, kind_gamepad, nullptr, &r) == e_reading_not_found && !r);
    CHECK(gi->vtbl->GetCurrentReading(gi, kind_keyboard | kind_mouse, nullptr, &r) == e_reading_not_found && !r);
    h.set_source({fake_pad, fake_totals, fake_now, fake_rumble});
    CHECK(gi->vtbl->GetCurrentReading(gi, kind_gamepad, nullptr, &r) == e_reading_not_found && !r);
    CHECK(h.devices[0].vtbl->GetDeviceStatus(&h.devices[0]) == status_none);

    // Blocking enumeration reports only devices that exist.
    pads[1] = {}; pads[1].connected = true; pads[1].rumble = true; pads[1].connection_id = 1;
    pads[1].buttons = 0x1000 | 0x0010 | 0x0001;   // A, START, DPAD_UP
    pads[1].leftTrigger = 255; pads[1].thumbLX = 32767; pads[1].thumbLY = -32768;
    uint64_t device_token = 0;
    CHECK(gi->vtbl->RegisterDeviceCallback(gi, nullptr, kind_gamepad, status_connected, enumerate_blocking,
                                           nullptr, on_device, &device_token) == s_ok && device_token);
    CHECK(device_events.size() == 1 && device_events[0] == (1u << 8 | (status_connected | status_input | status_output)));

    // A timed-out unregister leaves an active blocking-enumeration token retryable.
    blocking_entered = false; blocking_release = false; blocking_token.store(0);
    std::atomic<HR> blocking_result{e_notimpl};
    std::thread registering([&] {
        uint64_t ignored = 0;
        blocking_result.store(gi->vtbl->RegisterDeviceCallback(gi, nullptr, kind_gamepad, status_connected, enumerate_blocking,
                                                               nullptr, blocking_device, &ignored));
    });
    {
        std::unique_lock<std::mutex> lock(blocking_mutex);
        blocking_cv.wait(lock, [] { return blocking_entered; });
    }
    const uint64_t blocking_id = blocking_token.load();
    CHECK(blocking_id && !gi->vtbl->UnregisterCallback(gi, blocking_id, 0));
    {
        std::lock_guard<std::mutex> lock(blocking_mutex);
        blocking_release = true;
    }
    blocking_cv.notify_all();
    registering.join();
    CHECK(blocking_result.load() == s_ok && gi->vtbl->UnregisterCallback(gi, blocking_id, 1000000));

    // StopCallback blocks future dispatch but leaves the in-flight token waitable.
    blocking_entered = false; blocking_release = false; blocking_token.store(0);
    blocking_result.store(e_notimpl);
    std::thread stopping_registering([&] {
        uint64_t ignored = 0;
        blocking_result.store(gi->vtbl->RegisterDeviceCallback(gi, nullptr, kind_gamepad, status_connected, enumerate_blocking,
                                                               nullptr, blocking_device, &ignored));
    });
    {
        std::unique_lock<std::mutex> lock(blocking_mutex);
        blocking_cv.wait(lock, [] { return blocking_entered; });
    }
    const uint64_t stopped_id = blocking_token.load();
    gi->vtbl->StopCallback(gi, stopped_id);
    CHECK(stopped_id && !gi->vtbl->UnregisterCallback(gi, stopped_id, 0));
    {
        std::lock_guard<std::mutex> lock(blocking_mutex);
        blocking_release = true;
    }
    blocking_cv.notify_all();
    stopping_registering.join();
    CHECK(blocking_result.load() == s_ok && gi->vtbl->UnregisterCallback(gi, stopped_id, 1000000));

    // Pad snapshot through IGameInputReading.
    const uint32_t pad_refs_before_reading = h.current_devices[1]->refs.load();
    CHECK(gi->vtbl->GetCurrentReading(gi, kind_gamepad, nullptr, &r) == s_ok && r);
    CHECK(h.current_devices[1]->refs.load() == pad_refs_before_reading + 1);
    GamepadState g{};
    CHECK(r->vtbl->GetInputKind(r) == kind_gamepad);
    CHECK(r->vtbl->GetGamepadState(r, &g));
    CHECK(g.buttons == (pad_a | pad_menu | pad_up));
    CHECK(g.leftTrigger == 1.f && g.rightTrigger == 0.f && g.leftThumbstickX == 1.f && g.leftThumbstickY == -1.f);
    CHECK(r->vtbl->GetSequenceNumber(r, kind_gamepad) == 1 && r->vtbl->GetSequenceNumber(r, kind_mouse) == 0);
    CHECK(r->vtbl->GetTimestamp(r) == 1000);
    MouseState m{};
    CHECK(!r->vtbl->GetMouseState(r, &m) && r->vtbl->GetKeyCount(r) == 0 && r->vtbl->GetControllerAxisCount(r) == 0);
    void* raw = reinterpret_cast<void*>(1);
    CHECK(!r->vtbl->GetRawReport(r, &raw) && !raw);
    Device* d = nullptr;
    r->vtbl->GetDevice(r, &d);
    CHECK(d == h.current_devices[1]);
    const DeviceInfo* info = d->vtbl->GetDeviceInfo(d);
    CHECK(info->infoSize == sizeof(DeviceInfo) && info->supportedInput == kind_gamepad && info->gamepadInfo);
    CHECK(info->deviceFamily == -1 && info->vendorId == 0 && info->supportedRumbleMotors == 0x3);
    CHECK(d->vtbl->GetDeviceStatus(d) == (status_connected | status_input | status_output));
    BatteryState battery{1, 1, 1, 1, 1};
    d->vtbl->GetBatteryState(d, &battery);
    CHECK(battery.status == -1 && battery.remainingCapacity == 0);
    RumbleParams rumble{0.5f, 1.f, 0, 0};
    d->vtbl->SetRumbleState(d, &rumble);
    CHECK(rumbled_slot == 1 && rumbled_connection_id == pads[1].connection_id && rumbled_low == 32767 && rumbled_high == 65535);
    CHECK(d->vtbl->CreateRawDeviceReport(d, 0, 0, &raw) == e_notimpl && !raw);
    Device* found = nullptr;
    CHECK(gi->vtbl->FindDeviceFromId(gi, &info->deviceId, &found) == s_ok && found == d);
    found->vtbl->Release(found);
    DeviceId unknown{};
    CHECK(gi->vtbl->FindDeviceFromId(gi, &unknown, &found) == e_device_not_found && !found);
    d->vtbl->Release(d);
    CHECK(h.current_devices[1]->refs.load() == pad_refs_before_reading + 1);

    // A change is a new reading; history walks both ways; nothing is invented after the latest.
    Reading* first = r;
    Reading* next = nullptr;
    CHECK(gi->vtbl->GetNextReading(gi, first, kind_gamepad, nullptr, &next) == e_reading_not_found && !next);
    clock_us = 2000; pads[1].buttons = 0x2000;   // B
    CHECK(gi->vtbl->GetNextReading(gi, first, kind_gamepad, nullptr, &next) == s_ok && next);
    CHECK(next->vtbl->GetGamepadState(next, &g) && g.buttons == pad_b && next->vtbl->GetTimestamp(next) == 2000);
    Reading* prev = nullptr;
    CHECK(gi->vtbl->GetPreviousReading(gi, next, kind_gamepad, nullptr, &prev) == s_ok && prev);
    CHECK(prev->vtbl->GetGamepadState(prev, &g) && g.buttons == (pad_a | pad_menu | pad_up));
    prev->vtbl->Release(prev); next->vtbl->Release(next); first->vtbl->Release(first);
    CHECK(h.current_devices[1]->refs.load() == pad_refs_before_reading);

    // WM_ENABLE holds user32::mutex while its guest callback reads GameInput; sampling uses only hw_mutex.
    std::atomic<HR> waiting_sample_result{e_notimpl};
    { std::lock_guard<std::mutex> lock(totals_signal_mutex); pause_totals_after_copy = true; totals_copy_paused = false; release_totals_copy = false; }
    std::thread sampling([&] {
        Reading* sample = nullptr;
        waiting_sample_result.store(gi->vtbl->GetCurrentReading(gi, kind_gamepad, nullptr, &sample));
        if (sample) sample->vtbl->Release(sample);
    });
    {
        std::unique_lock<std::mutex> lock(totals_signal_mutex);
        totals_signal_cv.wait(lock, [] { return totals_copy_paused; });
    }
    CHECK(h.mutex.try_lock());
    h.mutex.unlock();
    std::thread release_sample([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        { std::lock_guard<std::mutex> lock(totals_signal_mutex); release_totals_copy = true; }
        totals_signal_cv.notify_all();
    });
    std::atomic<HR> enable_reading_result{e_notimpl};
    {
        std::lock_guard<std::recursive_mutex> ui_lock(user32_input_mutex);
        Reading* from_enable = nullptr;
        enable_reading_result.store(gi->vtbl->GetCurrentReading(gi, kind_gamepad, nullptr, &from_enable));
        if (from_enable) from_enable->vtbl->Release(from_enable);
    }
    release_sample.join(); sampling.join();
    CHECK(waiting_sample_result.load() == s_ok && enable_reading_result.load() == s_ok);

    // Concurrent polling cannot mutate the device-info snapshot returned to callers.
    std::atomic<uint32_t> info_reads{0};
    std::thread poller([&] {
        for (unsigned i = 0; i < 1000; ++i) {
            Reading* sample = nullptr;
            if (gi->vtbl->GetCurrentReading(gi, kind_gamepad, h.current_devices[1], &sample) == s_ok) sample->vtbl->Release(sample);
        }
    });
    std::thread info_reader([&] {
        for (unsigned i = 0; i < 1000; ++i)
            if (h.current_devices[1]->vtbl->GetDeviceInfo(h.current_devices[1])->supportedRumbleMotors == 0x3) ++info_reads;
    });
    poller.join(); info_reader.join();
    CHECK(info_reads == 1000);

    // Registering a second subscriber does not consume the first subscriber's queued event.
    uint64_t reading_a_token = 0, reading_b_token = 0;
    CHECK(gi->vtbl->RegisterReadingCallback(gi, nullptr, kind_gamepad, 0, nullptr, on_reading_a, &reading_a_token) == s_ok);
    clock_us = 2500; pads[1].buttons = 0x8000;
    h.sample();
    CHECK(gi->vtbl->RegisterReadingCallback(gi, nullptr, kind_gamepad, 0, nullptr, on_reading_b, &reading_b_token) == s_ok);
    h.pump();
    CHECK(reading_a == 1 && reading_b == 0);
    clock_us = 2600; pads[1].buttons = 0x2000;
    h.pump();
    CHECK(reading_a == 2 && reading_b == 1);
    CHECK(gi->vtbl->UnregisterCallback(gi, reading_a_token, 0));
    CHECK(gi->vtbl->UnregisterCallback(gi, reading_b_token, 0));

    // A poller callback cannot unregister another token still active on another thread.
    blocking_entered = false; blocking_release = false; blocking_token.store(0);
    blocking_result.store(e_notimpl);
    std::thread cross_registering([&] {
        uint64_t ignored = 0;
        blocking_result.store(gi->vtbl->RegisterDeviceCallback(gi, nullptr, kind_gamepad, status_connected, enumerate_blocking,
                                                               nullptr, blocking_device, &ignored));
    });
    {
        std::unique_lock<std::mutex> lock(blocking_mutex);
        blocking_cv.wait(lock, [] { return blocking_entered; });
    }
    cross_thread_token.store(blocking_token.load());
    cross_thread_result.store(true);
    uint64_t cross_reader_token = 0;
    CHECK(gi->vtbl->RegisterReadingCallback(gi, nullptr, kind_gamepad, 0, nullptr, unregister_other, &cross_reader_token) == s_ok);
    clock_us = 2700; pads[1].buttons = 0x8000;
    h.pump();
    CHECK(!cross_thread_result.load());
    CHECK(gi->vtbl->UnregisterCallback(gi, cross_reader_token, 0));
    {
        std::lock_guard<std::mutex> lock(blocking_mutex);
        blocking_release = true;
    }
    blocking_cv.notify_all();
    cross_registering.join();
    CHECK(blocking_result.load() == s_ok && gi->vtbl->UnregisterCallback(gi, cross_thread_token.load(), 1000000));

    // A positive unregister timeout waits for the other thread's callback to finish.
    blocking_entered = false; blocking_release = false; blocking_token.store(0);
    blocking_result.store(e_notimpl);
    std::thread waiting_registering([&] {
        uint64_t ignored = 0;
        blocking_result.store(gi->vtbl->RegisterDeviceCallback(gi, nullptr, kind_gamepad, status_connected, enumerate_blocking,
                                                               nullptr, blocking_device, &ignored));
    });
    {
        std::unique_lock<std::mutex> lock(blocking_mutex);
        blocking_cv.wait(lock, [] { return blocking_entered; });
    }
    cross_thread_token.store(blocking_token.load());
    cross_thread_timeout.store(1000000);
    cross_thread_result.store(false);
    uint64_t waiting_reader_token = 0;
    CHECK(gi->vtbl->RegisterReadingCallback(gi, nullptr, kind_gamepad, 0, nullptr, unregister_other, &waiting_reader_token) == s_ok);
    std::thread releasing([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        { std::lock_guard<std::mutex> lock(blocking_mutex); blocking_release = true; }
        blocking_cv.notify_all();
    });
    clock_us = 2800; pads[1].buttons = 0x2000;
    h.pump();
    CHECK(cross_thread_result.load());
    CHECK(gi->vtbl->UnregisterCallback(gi, waiting_reader_token, 0));
    releasing.join(); waiting_registering.join();
    CHECK(blocking_result.load() == s_ok);

    // Same-token self-unregister wakes when a concurrent invocation drops active 2 -> 1.
    overlap_entered = false; overlap_release = false; overlap_calls.store(0);
    overlap_unregistered.store(false); overlap_wait_ms.store(0);
    std::atomic<HR> overlap_registration{e_notimpl};
    std::thread overlapping_registering([&] {
        uint64_t ignored = 0;
        overlap_registration.store(gi->vtbl->RegisterDeviceCallback(gi, nullptr, kind_gamepad, status_connected, enumerate_blocking,
                                                                     nullptr, overlap_device, &ignored));
    });
    {
        std::unique_lock<std::mutex> lock(overlap_mutex);
        overlap_cv.wait(lock, [] { return overlap_entered; });
    }
    std::thread release_overlap([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        { std::lock_guard<std::mutex> lock(overlap_mutex); overlap_release = true; }
        overlap_cv.notify_all();
    });
    pads[1].connected = false;
    h.pump();
    release_overlap.join(); overlapping_registering.join();
    CHECK(overlap_registration.load() == s_ok && overlap_unregistered.load() && overlap_wait_ms.load() < 500);
    pads[1].connected = true; h.pump();

    // Reading callbacks see changes after registration.
    uint64_t reading_token = 0;
    CHECK(gi->vtbl->RegisterReadingCallback(gi, nullptr, kind_gamepad, 0, nullptr, on_reading, &reading_token) == s_ok);
    clock_us = 3000; pads[1].buttons = 0x4000;   // X
    h.pump();
    CHECK(reading_events.size() == 1 && reading_events[0].buttons == pad_x);
    CHECK(gi->vtbl->UnregisterCallback(gi, reading_token, 0));
    CHECK(!gi->vtbl->UnregisterCallback(gi, reading_token, 0));

    // Initial no-rumble capability is immutable; a live capability change creates a new instance.
    device_events.clear(); pads[2].connected = true; pads[2].rumble = false;
    h.pump();
    Device* without_rumble = h.current_devices[2];
    const DeviceInfo* without_rumble_info = without_rumble->vtbl->GetDeviceInfo(without_rumble);
    CHECK(without_rumble_info->supportedRumbleMotors == 0 && device_events.size() == 1);
    pads[2].rumble = true;
    h.pump();
    Device* with_rumble = h.current_devices[2];
    CHECK(with_rumble != without_rumble && without_rumble_info->supportedRumbleMotors == 0);
    CHECK(with_rumble->info.supportedRumbleMotors == 0x3 &&
          memcmp(with_rumble->info.deviceId.value, without_rumble_info->deviceId.value, sizeof(DeviceId)) != 0);
    CHECK(without_rumble->vtbl->GetDeviceStatus(without_rumble) == status_none);
    CHECK(with_rumble->vtbl->GetDeviceStatus(with_rumble) == (status_connected | status_input | status_output));
    CHECK(device_events.size() == 3);
    Device* old_connection = with_rumble;
    pads[2].connection_id = 77;   // physical replacement, same advertised rumble capability
    h.pump();
    with_rumble = h.current_devices[2];
    CHECK(with_rumble != old_connection && with_rumble->info.supportedRumbleMotors == 0x3 &&
          with_rumble->connection_id == 77 && old_connection->connection_id != with_rumble->connection_id);
    const unsigned rumble_before_replaced_handle = rumble_calls;
    old_connection->vtbl->SetRumbleState(old_connection, &rumble);
    CHECK(rumble_calls == rumble_before_replaced_handle);
    CHECK(device_events.size() == 5);
    {
        std::lock_guard<std::mutex> lock(rumble_mutex);
        block_rumble = true; rumble_entered = false; rumble_release = false;
    }
    std::thread rumbling([&] { with_rumble->vtbl->SetRumbleState(with_rumble, &rumble); });
    {
        std::unique_lock<std::mutex> lock(rumble_mutex);
        rumble_cv.wait(lock, [] { return rumble_entered; });
    }
    std::atomic<bool> capability_cycle_started{false}, capability_cycle_done{false};
    pads[2].rumble = false;
    std::thread cycling([&] { capability_cycle_started.store(true); h.sample(); capability_cycle_done.store(true); });
    while (!capability_cycle_started.load()) std::this_thread::yield();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK(!capability_cycle_done.load());
    {
        std::lock_guard<std::mutex> lock(rumble_mutex);
        rumble_release = true; block_rumble = false;
    }
    rumble_cv.notify_all();
    rumbling.join(); cycling.join();
    Device* no_rumble_replacement = h.current_devices[2];
    CHECK(no_rumble_replacement != with_rumble && no_rumble_replacement->info.supportedRumbleMotors == 0);
    h.dispatch();
    CHECK(device_events.size() == 7);
    const unsigned rumble_calls_before_stale = rumble_calls;
    with_rumble->vtbl->SetRumbleState(with_rumble, &rumble);
    CHECK(rumble_calls == rumble_calls_before_stale);
    pads[2].connected = false;
    h.pump();
    device_events.clear();

    // Hotplug: a disconnect and a connect reach the device callback; the gone pad has no reading.
    device_events.clear();
    pads[1].connected = false; pads[2].connected = true; pads[2].rumble = false;
    h.pump();
    CHECK(device_events.size() == 2);
    CHECK(device_events[0] == (1u << 8 | status_none) && device_events[1] == (2u << 8 | (status_connected | status_input)));
    CHECK(gi->vtbl->GetCurrentReading(gi, kind_gamepad, h.current_devices[1], &r) == e_reading_not_found);
    CHECK(gi->vtbl->GetCurrentReading(gi, kind_gamepad, nullptr, &r) == s_ok);
    r->vtbl->GetDevice(r, &d);
    CHECK(d == h.current_devices[2] && d->info.supportedRumbleMotors == 0);   // no rumble capability
    d->vtbl->Release(d); r->vtbl->Release(r);
    CHECK(gi->vtbl->UnregisterCallback(gi, device_token, 0));

    // Stopped registrations remain waitable but do not accumulate 1,000 polls of deliveries.
    uint64_t stopped_reading_token = 0, stopped_device_token = 0;
    CHECK(gi->vtbl->RegisterReadingCallback(gi, nullptr, kind_gamepad, 0, nullptr, on_reading_a, &stopped_reading_token) == s_ok);
    CHECK(gi->vtbl->RegisterDeviceCallback(gi, nullptr, kind_gamepad, status_connected, enumerate_none,
                                           nullptr, on_device, &stopped_device_token) == s_ok);
    gi->vtbl->StopCallback(gi, stopped_reading_token);
    gi->vtbl->StopCallback(gi, stopped_device_token);
    for (unsigned i = 0; i < 1000; ++i) {
        pads[1].buttons ^= 0x1000;
        pads[1].connected = (i & 1) == 0;
        h.sample();
    }
    { std::lock_guard<std::mutex> lock(h.mutex); CHECK(h.new_entries.empty() && h.new_status.empty()); }
    CHECK(gi->vtbl->UnregisterCallback(gi, stopped_reading_token, 0));
    CHECK(gi->vtbl->UnregisterCallback(gi, stopped_device_token, 0));
    pads[1].connected = true; h.sample();

    // Pruning uses each subscriber's cursor for both event types.
    uint64_t early_reading = 0, late_reading = 0;
    CHECK(gi->vtbl->RegisterReadingCallback(gi, nullptr, kind_gamepad, 0, nullptr, on_reading_a, &early_reading) == s_ok);
    pads[2].buttons ^= 0x1000; h.sample();
    CHECK(!h.new_entries.empty());
    CHECK(gi->vtbl->RegisterReadingCallback(gi, nullptr, kind_gamepad, 0, nullptr, on_reading_b, &late_reading) == s_ok);
    gi->vtbl->StopCallback(gi, early_reading);
    CHECK(h.new_entries.empty());
    h.pump();
    CHECK(gi->vtbl->UnregisterCallback(gi, early_reading, 0));
    CHECK(gi->vtbl->UnregisterCallback(gi, late_reading, 0));

    uint64_t early_status = 0, late_status = 0;
    CHECK(gi->vtbl->RegisterDeviceCallback(gi, nullptr, kind_gamepad, status_connected, enumerate_none,
                                           nullptr, on_device, &early_status) == s_ok);
    pads[1].connected = false; h.sample();
    CHECK(!h.new_status.empty());
    CHECK(gi->vtbl->RegisterDeviceCallback(gi, nullptr, kind_gamepad, status_connected, enumerate_none,
                                           nullptr, on_device, &late_status) == s_ok);
    gi->vtbl->StopCallback(gi, early_status);
    CHECK(h.new_status.empty());
    h.pump();
    CHECK(gi->vtbl->UnregisterCallback(gi, early_status, 0));
    CHECK(gi->vtbl->UnregisterCallback(gi, late_status, 0));
    pads[1].connected = true; h.pump();

    // Keyboard and mouse: absent until the hardware feed delivered input.
    have_totals = true;
    CHECK(gi->vtbl->GetCurrentReading(gi, kind_keyboard, nullptr, &r) == e_reading_not_found);
    CHECK(gi->vtbl->GetCurrentReading(gi, kind_mouse, nullptr, &r) == e_reading_not_found);
    uwph_input::note_key(totals, 0x41, 0x1E, false, true);   // A down, then its edge is overwritten
    for (unsigned i = 0; i < uwph_input::transition_capacity; ++i) uwph_input::note_mouse(totals, 0, 0, 0, 0);
    h.pump();
    CHECK(h.latest[keyboard_index].id != 0 && h.devices[keyboard_index].vtbl->GetDeviceStatus(&h.devices[keyboard_index]) == (status_connected | status_input));
    CHECK(gi->vtbl->GetCurrentReading(gi, kind_keyboard, nullptr, &r) == s_ok);
    CHECK(r->vtbl->GetKeyCount(r) == 1);
    r->vtbl->Release(r);
    uwph_input::note_key(totals, 0x41, 0x1E, false, true);   // A down
    uwph_input::note_key(totals, 0x10, 0x36, false, true);   // right Shift down
    uwph_input::note_key(totals, 0x26, 0x48, true, true);    // Up arrow (E0) down
    uwph_input::note_key(totals, 0x26, 0x48, true, false);   // ... and up
    CHECK(gi->vtbl->GetCurrentReading(gi, kind_keyboard, nullptr, &r) == s_ok);
    KeyState keys[4]{};
    CHECK(r->vtbl->GetKeyCount(r) == 2 && r->vtbl->GetKeyState(r, 4, keys) == 2);
    CHECK(keys[0].scanCode == 0x1E && keys[0].virtualKey == 0x41 && keys[1].scanCode == 0x36 && keys[1].virtualKey == 0xA1);
    Reading* key_tap = nullptr;
    CHECK(gi->vtbl->GetPreviousReading(gi, r, kind_keyboard, nullptr, &key_tap) == s_ok);
    CHECK(key_tap->vtbl->GetKeyCount(key_tap) == 3 && key_tap->vtbl->GetKeyState(key_tap, 4, keys) == 3);
    CHECK(keys[2].scanCode == 0xE048 && keys[2].virtualKey == 0x26);
    key_tap->vtbl->Release(key_tap);
    CHECK(r->vtbl->GetKeyState(r, 1, keys) == 1);
    r->vtbl->GetDevice(r, &d);
    CHECK(d == &h.devices[keyboard_index] && d->info.keyboardInfo && d->info.supportedInput == kind_keyboard);
    d->vtbl->Release(d); r->vtbl->Release(r);
    uwph_input::note_key(totals, 0x26, 0x48, true, true);
    CHECK(gi->vtbl->GetCurrentReading(gi, kind_keyboard, nullptr, &r) == s_ok);
    CHECK(r->vtbl->GetKeyState(r, 4, keys) == 3 && keys[2].scanCode == 0xE048);
    const uint64_t keyboard_sequence = r->vtbl->GetSequenceNumber(r, kind_keyboard);
    r->vtbl->Release(r);
    uwph_input::note_key(totals, 0x41, 0x1E, false, false);
    uwph_input::note_key(totals, 0x41, 0x1E, false, true);
    CHECK(gi->vtbl->GetCurrentReading(gi, kind_keyboard, nullptr, &r) == s_ok);
    CHECK(r->vtbl->GetSequenceNumber(r, kind_keyboard) == keyboard_sequence + 2);
    CHECK(r->vtbl->GetKeyCount(r) == 3);
    CHECK(gi->vtbl->GetPreviousReading(gi, r, kind_keyboard, nullptr, &key_tap) == s_ok);
    CHECK(key_tap->vtbl->GetKeyCount(key_tap) == 2);
    key_tap->vtbl->Release(key_tap);
    r->vtbl->Release(r);

    uwph_input::note_mouse(totals, 5, -3, uwph_input::mouse_left_down, 0);
    uwph_input::note_mouse(totals, 2, 1, uwph_input::mouse_wheel, uint16_t(-120));
    uwph_input::note_mouse(totals, 0, 0, uwph_input::mouse_x1_down | uwph_input::mouse_left_up, 0);
    CHECK(gi->vtbl->GetCurrentReading(gi, kind_mouse, nullptr, &r) == s_ok);
    CHECK(r->vtbl->GetMouseState(r, &m));
    CHECK(m.buttons == uwph_input::button_4 && m.positionX == 7 && m.positionY == -2 && m.wheelY == -120 && m.wheelX == 0);
    CHECK(!r->vtbl->GetGamepadState(r, &g) && r->vtbl->GetKeyCount(r) == 0);
    const uint64_t mouse_sequence = r->vtbl->GetSequenceNumber(r, kind_mouse);
    r->vtbl->Release(r);
    uwph_input::note_mouse(totals, 0, 0, uwph_input::mouse_left_down, 0);
    uwph_input::note_mouse(totals, 0, 0, uwph_input::mouse_left_up, 0);
    CHECK(gi->vtbl->GetCurrentReading(gi, kind_mouse, nullptr, &r) == s_ok);
    CHECK(r->vtbl->GetSequenceNumber(r, kind_mouse) == mouse_sequence + 2);
    CHECK(r->vtbl->GetMouseState(r, &m) && m.buttons == uwph_input::button_4);
    Reading* mouse_tap = nullptr;
    CHECK(gi->vtbl->GetPreviousReading(gi, r, kind_mouse, nullptr, &mouse_tap) == s_ok);
    CHECK(mouse_tap->vtbl->GetMouseState(mouse_tap, &m) && m.buttons == (uwph_input::button_4 | uwph_input::button_left));
    mouse_tap->vtbl->Release(mouse_tap);
    r->vtbl->Release(r);

    // Concurrent source captures commit monotonically without reapplying mouse deltas.
    const int64_t sampled_x = totals.x;
    uwph_input::note_mouse(totals, 10, 0, 0, 0);
    {
        std::lock_guard<std::mutex> lock(totals_signal_mutex);
        pause_totals_after_copy = true; totals_copy_paused = false; release_totals_copy = false;
    }
    std::thread older_sample([&] { h.sample(); });
    {
        std::unique_lock<std::mutex> lock(totals_signal_mutex);
        totals_signal_cv.wait(lock, [] { return totals_copy_paused; });
    }
    { std::lock_guard<std::mutex> lock(hardware_snapshot_mutex); uwph_input::note_mouse(totals, 7, 0, 0, 0); }
    std::atomic<bool> newer_started{false};
    std::thread newer_sample([&] { newer_started.store(true); h.sample(); });
    while (!newer_started.load()) std::this_thread::yield();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    { std::lock_guard<std::mutex> lock(totals_signal_mutex); release_totals_copy = true; }
    totals_signal_cv.notify_all();
    older_sample.join(); newer_sample.join(); h.sample();
    CHECK(gi->vtbl->GetCurrentReading(gi, kind_mouse, nullptr, &r) == s_ok);
    CHECK(r->vtbl->GetMouseState(r, &m) && m.positionX == sampled_x + 17);
    r->vtbl->Release(r);

    // Overflow the 64-event hardware ring, retaining both keyboard and mouse tap edges.
    keyboard_reading_counts.clear(); mouse_reading_buttons.clear();
    uint64_t overflow_token = 0;
    CHECK(gi->vtbl->RegisterReadingCallback(gi, nullptr, kind_keyboard | kind_mouse, 0, nullptr, on_input_reading, &overflow_token) == s_ok);
    for (unsigned i = 0; i < 63; ++i) uwph_input::note_mouse(totals, 0, 0, 0, 0);
    uwph_input::note_mouse(totals, 0, 0, uwph_input::mouse_left_down, 0);
    uwph_input::note_mouse(totals, 0, 0, uwph_input::mouse_left_up, 0);
    uwph_input::note_key(totals, 0x42, 0x30, false, true);
    uwph_input::note_key(totals, 0x42, 0x30, false, false);
    h.pump();
    CHECK(keyboard_reading_counts.size() == 2 && keyboard_reading_counts[0] == 4 && keyboard_reading_counts[1] == 3);
    CHECK(mouse_reading_buttons.size() == uwph_input::transition_capacity - 2);
    CHECK(mouse_reading_buttons[mouse_reading_buttons.size() - 2] == (uwph_input::button_4 | uwph_input::button_left));
    CHECK(mouse_reading_buttons.back() == uwph_input::button_4);
    Reading* mouse_after_tap = nullptr;
    CHECK(gi->vtbl->GetCurrentReading(gi, kind_mouse, nullptr, &mouse_after_tap) == s_ok);
    Reading* mouse_down = nullptr;
    CHECK(gi->vtbl->GetPreviousReading(gi, mouse_after_tap, kind_mouse, nullptr, &mouse_down) == s_ok);
    CHECK(mouse_down->vtbl->GetMouseState(mouse_down, &m) && m.buttons == (uwph_input::button_4 | uwph_input::button_left));
    Reading* mouse_before_tap = nullptr;
    CHECK(gi->vtbl->GetPreviousReading(gi, mouse_down, kind_mouse, nullptr, &mouse_before_tap) == s_ok);
    Reading* mouse_forward_down = nullptr;
    CHECK(gi->vtbl->GetNextReading(gi, mouse_before_tap, kind_mouse, nullptr, &mouse_forward_down) == s_ok);
    CHECK(mouse_forward_down->vtbl->GetMouseState(mouse_forward_down, &m) && m.buttons == (uwph_input::button_4 | uwph_input::button_left));
    Reading* mouse_forward_up = nullptr;
    CHECK(gi->vtbl->GetNextReading(gi, mouse_forward_down, kind_mouse, nullptr, &mouse_forward_up) == s_ok);
    CHECK(mouse_forward_up->vtbl->GetMouseState(mouse_forward_up, &m) && m.buttons == uwph_input::button_4);
    Reading* overflow_down = nullptr;
    CHECK(gi->vtbl->GetNextReading(gi, mouse_after_tap, kind_keyboard, nullptr, &overflow_down) == s_ok);
    CHECK(overflow_down->vtbl->GetKeyCount(overflow_down) == 4);
    Reading* overflow_up = nullptr;
    CHECK(gi->vtbl->GetNextReading(gi, overflow_down, kind_keyboard, nullptr, &overflow_up) == s_ok);
    CHECK(overflow_up->vtbl->GetKeyCount(overflow_up) == 3);
    overflow_up->vtbl->Release(overflow_up); overflow_down->vtbl->Release(overflow_down);
    mouse_forward_up->vtbl->Release(mouse_forward_up); mouse_forward_down->vtbl->Release(mouse_forward_down);
    mouse_before_tap->vtbl->Release(mouse_before_tap); mouse_down->vtbl->Release(mouse_down);
    mouse_after_tap->vtbl->Release(mouse_after_tap);
    CHECK(gi->vtbl->UnregisterCallback(gi, overflow_token, 0));

    // Unimplemented parts fail honestly.
    uint64_t token = 1;
    CHECK(gi->vtbl->GetTemporalReading(gi, 0, nullptr, &r) == e_notimpl && !r);
    CHECK(gi->vtbl->RegisterSystemButtonCallback(gi, nullptr, 0, nullptr, nullptr, &token) == e_notimpl && !token);
    CHECK(gi->vtbl->CreateDispatcher(gi, &out) == e_notimpl && !out);
    CHECK(gi->vtbl->CreateAggregateDevice(gi, kind_gamepad, &d) == e_notimpl && !d);
    CHECK(gi->vtbl->EnableOemDeviceSupport(gi, 1, 2, 0, 0) == e_notimpl);

    // Async enumeration snapshots attachments once when a pad connects before first dispatch.
    pads[3].connected = false; h.pump();
    device_events.clear();
    uint64_t async_no_dup_token = 0;
    CHECK(gi->vtbl->RegisterDeviceCallback(gi, nullptr, kind_gamepad, status_connected, enumerate_async,
                                           nullptr, on_device, &async_no_dup_token) == s_ok);
    pads[3].connected = true; pads[3].connection_id = 900;
    h.pump();
    unsigned slot3_connects = 0;
    for (unsigned event : device_events) if ((event >> 8) == 3 && (event & status_connected)) ++slot3_connects;
    CHECK(slot3_connects == 1);
    CHECK(gi->vtbl->UnregisterCallback(gi, async_no_dup_token, 0));
    pads[3].connected = false; h.pump();

    // Cycling a physical slot does not accumulate retired Device objects once ring entries roll over.
    for (unsigned cycle = 0; cycle < 80; ++cycle) {
        pads[0].connected = true; pads[0].connection_id = 1000 + cycle; pads[0].buttons = uint16_t(cycle);
        h.pump();
        if (cycle == 0 || cycle == 79) {
            Reading* tmp = nullptr; Device* tmp_dev = nullptr;
            if (gi->vtbl->GetCurrentReading(gi, kind_gamepad, nullptr, &tmp) == s_ok) {
                tmp->vtbl->GetDevice(tmp, &tmp_dev);
                if (tmp_dev) tmp_dev->vtbl->Release(tmp_dev);
                tmp->vtbl->Release(tmp);
            }
        }
    }
    for (unsigned i = 0; i < uwph_input::transition_capacity + 8; ++i) {
        uwph_input::note_mouse(totals, 1, 0, 0, 0);
        h.sample();
    }
    CHECK(h.generations.size() <= pad_slots);

    // ExitThread cleanup drains both CallbackGuard (active) and DispatchGuard (dispatching mutex).
    exit_cleanup_factory = gi; exit_cleanup_hub = &h;
    exit_cleanup_unregistered.store(false); exit_cleanup_unlocked.store(false);
    uint64_t exit_cleanup_token = 0;
    CHECK(gi->vtbl->RegisterReadingCallback(gi, nullptr, kind_gamepad, 0, nullptr, exit_cleanup_reading, &exit_cleanup_token) == s_ok);
    pads[2].buttons ^= 0x2000; h.pump();
    CHECK(exit_cleanup_unregistered.load() && exit_cleanup_unlocked.load());

    // ExitThread inside blocking enumeration on a non-poller thread clears active_enumerations so reclamation continues.
    exit_cleanup_factory = gi; exit_cleanup_hub = &h;
    exit_enum_seen.store(false); exit_enum_cleaned.store(false); exit_enum_unregistered.store(false);
    uint64_t exit_enum_token = 0;
    CHECK(gi->vtbl->RegisterDeviceCallback(gi, nullptr, kind_gamepad, status_connected, enumerate_blocking,
                                           nullptr, exit_cleanup_enum, &exit_enum_token) == s_ok);
    CHECK(exit_enum_seen.load() && exit_enum_cleaned.load() && exit_enum_unregistered.load());
    {
        std::lock_guard<std::mutex> lock(hardware_snapshot_mutex);
        pads[0].connected = true; pads[0].connection_id = 1200; pads[0].buttons = 1;
    }
    h.pump();
    for (unsigned i = 0; i < uwph_input::transition_capacity + 8; ++i) {
        { std::lock_guard<std::mutex> lock(hardware_snapshot_mutex); uwph_input::note_mouse(totals, 1, 0, 0, 0); }
        h.sample();
    }
    CHECK(h.generations.size() <= pad_slots);

    // Concurrent GetCurrentReading/GetPreviousReading/GetNextReading never UAFs while sample() purges retired devices.
    std::atomic<bool> uaf_stress_done{false};
    std::thread uaf_reader([&] {
        while (!uaf_stress_done.load(std::memory_order_acquire)) {
            Reading* cur = nullptr;
            if (gi->vtbl->GetCurrentReading(gi, kind_gamepad, nullptr, &cur) == s_ok && cur) {
                Device* dev = nullptr;
                cur->vtbl->GetDevice(cur, &dev);
                if (dev) dev->vtbl->Release(dev);
                Reading* prev = nullptr;
                if (gi->vtbl->GetPreviousReading(gi, cur, kind_gamepad, nullptr, &prev) == s_ok && prev) {
                    Reading* nxt = nullptr;
                    if (gi->vtbl->GetNextReading(gi, prev, kind_gamepad, nullptr, &nxt) == s_ok && nxt) nxt->vtbl->Release(nxt);
                    prev->vtbl->Release(prev);
                }
                cur->vtbl->Release(cur);
            }
        }
    });
    for (unsigned cycle = 0; cycle < 40; ++cycle) {
        {
            std::lock_guard<std::mutex> lock(hardware_snapshot_mutex);
            pads[0].connected = true; pads[0].connection_id = 2000 + cycle; pads[0].buttons = uint16_t(cycle);
        }
        h.sample();
        for (unsigned i = 0; i < 72; ++i) {
            { std::lock_guard<std::mutex> lock(hardware_snapshot_mutex); uwph_input::note_mouse(totals, 1, 0, 0, 0); }
            h.sample();
        }
    }
    uaf_stress_done.store(true, std::memory_order_release);
    uaf_reader.join();
    h.sample();
    CHECK(h.generations.size() <= pad_slots);

    // A callback exception still runs active-count cleanup and wakes unregister.
    h.set_thread_hooks({nullptr, fake_callback_invoke});
    uint64_t throwing_token = 0;
    CHECK(gi->vtbl->RegisterReadingCallback(gi, nullptr, kind_gamepad, 0, nullptr, throwing_reading, &throwing_token) == s_ok);
    pads[2].buttons ^= 0x1000; h.pump();
    CHECK(gi->vtbl->UnregisterCallback(gi, throwing_token, 0));

    // The idle poller attaches before its first guest callback and detaches on last unregister.
    h.set_thread_hooks({fake_poller_runner, fake_callback_invoke}); h.threaded = true;
    uint64_t poller_token = 0;
    CHECK(gi->vtbl->RegisterDeviceCallback(gi, nullptr, kind_keyboard, status_connected, enumerate_async,
                                           nullptr, on_poller_device, &poller_token) == s_ok);
    {
        std::unique_lock<std::mutex> lock(poller_mutex);
        CHECK(poller_cv.wait_for(lock, std::chrono::seconds(2), [] { return poller_callback_saw_attach.load(); }));
    }
    gi->vtbl->StopCallback(gi, poller_token);
    CHECK(gi->vtbl->UnregisterCallback(gi, poller_token, 1000000));
    CHECK(poller_attach_count == 1 && poller_detach_count == 1 && !poller_attached);
    poller_callback_saw_attach.store(false);
    uint64_t restarted_token = 0;
    CHECK(gi->vtbl->RegisterDeviceCallback(gi, nullptr, kind_keyboard, status_connected, enumerate_async,
                                           nullptr, on_poller_device, &restarted_token) == s_ok);
    {
        std::unique_lock<std::mutex> lock(poller_mutex);
        CHECK(poller_cv.wait_for(lock, std::chrono::seconds(2), [] { return poller_callback_saw_attach.load(); }));
    }
    CHECK(gi->vtbl->UnregisterCallback(gi, restarted_token, 1000000));
    CHECK(poller_attach_count == 2 && poller_detach_count == 2 && !poller_attached);

    // An in-flight callback and external registration reuse the existing poller without joining it.
    reentrant_factory = gi; reentrant_entered = false; external_registration_done = false;
    nested_registration_result.store(e_notimpl); external_registration_result.store(e_notimpl);
    uint64_t reentrant_token = 0;
    CHECK(gi->vtbl->RegisterDeviceCallback(gi, nullptr, kind_keyboard, status_connected, enumerate_async,
                                           nullptr, reentrant_poller_callback, &reentrant_token) == s_ok);
    {
        std::unique_lock<std::mutex> lock(reentrant_mutex);
        CHECK(reentrant_cv.wait_for(lock, std::chrono::seconds(2), [] { return reentrant_entered; }));
    }
    uint64_t external_token = 0;
    std::thread external_register([&] {
        external_registration_result.store(gi->vtbl->RegisterDeviceCallback(gi, nullptr, kind_keyboard, status_connected,
            enumerate_async, nullptr, on_device, &external_token));
        { std::lock_guard<std::mutex> lock(reentrant_mutex); external_registration_done = true; }
        reentrant_cv.notify_all();
    });
    external_register.join();
    CHECK(external_registration_result.load() == s_ok);
    CHECK(gi->vtbl->UnregisterCallback(gi, reentrant_token, 1000000));
    CHECK(nested_registration_result.load() == s_ok);
    CHECK(gi->vtbl->UnregisterCallback(gi, external_token, 1000000));
    CHECK(gi->vtbl->UnregisterCallback(gi, reentrant_nested_token, 1000000));
    CHECK(poller_attach_count == 3 && poller_detach_count == 3 && !poller_attached);

    // Concurrent StopCallback + UnregisterCallback (+ optional RegisterDeviceCallback) never deadlocks while another thread blocks in enumerate_blocking.
    auto run_poller_race = [&](bool start_register) {
        uint64_t t1 = 0, t2 = 0, t3 = 0;
        CHECK(gi->vtbl->RegisterDeviceCallback(gi, nullptr, kind_keyboard, status_connected, enumerate_async,
                                               nullptr, noop_device, &t1) == s_ok);
        {
            std::lock_guard<std::mutex> lock(poller_race_mutex);
            poller_race_entered = false; poller_race_release = false;
        }
        std::atomic<HR> reg_e{e_notimpl};
        std::thread thread_e([&] {
            reg_e.store(gi->vtbl->RegisterDeviceCallback(gi, nullptr, kind_keyboard, status_connected, enumerate_blocking,
                                                         nullptr, blocking_poller_race, &t2));
        });
        {
            std::unique_lock<std::mutex> lock(poller_race_mutex);
            CHECK(poller_race_cv.wait_for(lock, std::chrono::seconds(2), [] { return poller_race_entered; }));
        }
        gi->vtbl->StopCallback(gi, t2);
        std::atomic<HR> reg_r{s_ok};
        std::atomic<bool> unreg_u{false};
        std::thread thread_u([&] { unreg_u.store(gi->vtbl->UnregisterCallback(gi, t1, 1000000)); });
        std::thread thread_r;
        if (start_register) {
            reg_r.store(e_notimpl);
            thread_r = std::thread([&] {
                reg_r.store(gi->vtbl->RegisterDeviceCallback(gi, nullptr, kind_keyboard, status_connected, enumerate_async,
                                                             nullptr, noop_device, &t3));
            });
        }
        thread_u.join();
        if (thread_r.joinable()) thread_r.join();
        CHECK(unreg_u.load() && (!start_register || reg_r.load() == s_ok));
        {
            std::lock_guard<std::mutex> lock(poller_race_mutex);
            poller_race_release = true;
            poller_race_cv.notify_all();
        }
        thread_e.join();
        CHECK(reg_e.load() == s_ok);
        CHECK(gi->vtbl->UnregisterCallback(gi, t2, 1000000));
        if (start_register) CHECK(gi->vtbl->UnregisterCallback(gi, t3, 1000000));
    };
    for (unsigned iter = 0; iter < 20; ++iter) run_poller_race(true);
    run_poller_race(false);
    CHECK(!poller_attached && poller_attach_count == poller_detach_count);

    // Infinite (~uint64_t(0)) and large finite ((~uint64_t(0)) >> 1) timeouts wait without negative cast or signed overflow.
    for (uint64_t timeout_us : {~uint64_t(0), (~uint64_t(0)) >> 1}) {
        uint64_t tok = 0;
        {
            std::lock_guard<std::mutex> lock(poller_race_mutex);
            poller_race_entered = false; poller_race_release = false;
        }
        std::atomic<HR> reg_e{e_notimpl};
        std::thread cb_thread([&] {
            reg_e.store(gi->vtbl->RegisterDeviceCallback(gi, nullptr, kind_keyboard, status_connected, enumerate_blocking,
                                                         nullptr, blocking_poller_race, &tok));
        });
        {
            std::unique_lock<std::mutex> lock(poller_race_mutex);
            CHECK(poller_race_cv.wait_for(lock, std::chrono::seconds(2), [] { return poller_race_entered; }));
        }
        std::thread releaser([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            std::lock_guard<std::mutex> lock(poller_race_mutex);
            poller_race_release = true;
            poller_race_cv.notify_all();
        });
        const bool ok = gi->vtbl->UnregisterCallback(gi, tok, timeout_us);
        bool released = false;
        {
            std::lock_guard<std::mutex> lock(poller_race_mutex);
            released = poller_race_release;
        }
        releaser.join();
        cb_thread.join();
        CHECK(ok && released && reg_e.load() == s_ok);
    }
    CHECK(!poller_attached && poller_attach_count == poller_detach_count);

    // Live-poller teardown detaches cleanly even while a callback remains registered.
    const unsigned before_live = poller_attach_count.load();
    poller_callback_saw_attach.store(false);
    uint64_t live_shutdown_token = 0;
    CHECK(gi->vtbl->RegisterDeviceCallback(gi, nullptr, kind_keyboard, status_connected, enumerate_async,
                                           nullptr, on_poller_device, &live_shutdown_token) == s_ok);
    {
        std::unique_lock<std::mutex> lock(poller_mutex);
        CHECK(poller_cv.wait_for(lock, std::chrono::seconds(2), [] { return poller_callback_saw_attach.load(); }));
    }
    h.shutdown_poller();
    CHECK(poller_attach_count == before_live + 1 && poller_detach_count == before_live + 1 && !poller_attached);
    CHECK(gi->vtbl->UnregisterCallback(gi, live_shutdown_token, 1000000));

    std::printf("gameinput core: %u checks passed\n", checks);
    return 0;
}
