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
static uint64_t clock_us = 1000;
static unsigned rumbled_slot = 99; static uint16_t rumbled_low, rumbled_high;
static bool fake_pad(unsigned slot, PadSample* out) { if (slot >= 4 || !pads[slot].connected) return false; *out = pads[slot]; return true; }
static bool fake_totals(uwph_input::Totals* out) { if (!have_totals) return false; *out = totals; return true; }
static uint64_t fake_now() { return clock_us; }
static uint32_t fake_rumble(unsigned slot, uint16_t low, uint16_t high) { rumbled_slot = slot; rumbled_low = low; rumbled_high = high; return 0; }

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
static void GI_CALL on_reading_a(uint64_t, void*, void*, bool) { ++reading_a; }
static void GI_CALL on_reading_b(uint64_t, void*, void*, bool) { ++reading_b; }
static std::mutex blocking_mutex;
static std::condition_variable blocking_cv;
static bool blocking_entered, blocking_release;
static std::atomic<uint64_t> blocking_token{0};
static std::atomic<uint64_t> cross_thread_token{0}, cross_thread_timeout{0};
static std::atomic<bool> cross_thread_result{true};
static Factory* callback_factory = nullptr;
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
    {
        std::lock_guard<std::mutex> lock(h.mutex);
        h.source.pad = fake_pad; h.source.totals = fake_totals; h.source.now_us = fake_now; h.source.rumble = fake_rumble;
    }
    CHECK(gi->vtbl->GetCurrentReading(gi, kind_gamepad, nullptr, &r) == e_reading_not_found && !r);
    CHECK(h.devices[0].vtbl->GetDeviceStatus(&h.devices[0]) == status_none);

    // Blocking enumeration reports only devices that exist.
    pads[1] = {}; pads[1].connected = true; pads[1].rumble = true;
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
    CHECK(rumbled_slot == 1 && rumbled_low == 32767 && rumbled_high == 65535);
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
    { std::lock_guard<std::mutex> lock(h.mutex); h.sample_locked(); }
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
    pads[2].connected = false;
    h.pump();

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

    // Keyboard and mouse: absent until the hardware feed delivered input.
    have_totals = true;
    CHECK(gi->vtbl->GetCurrentReading(gi, kind_keyboard, nullptr, &r) == e_reading_not_found);
    CHECK(gi->vtbl->GetCurrentReading(gi, kind_mouse, nullptr, &r) == e_reading_not_found);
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

    // Unimplemented parts fail honestly.
    uint64_t token = 1;
    CHECK(gi->vtbl->GetTemporalReading(gi, 0, nullptr, &r) == e_notimpl && !r);
    CHECK(gi->vtbl->RegisterSystemButtonCallback(gi, nullptr, 0, nullptr, nullptr, &token) == e_notimpl && !token);
    CHECK(gi->vtbl->CreateDispatcher(gi, &out) == e_notimpl && !out);
    CHECK(gi->vtbl->CreateAggregateDevice(gi, kind_gamepad, &d) == e_notimpl && !d);
    CHECK(gi->vtbl->EnableOemDeviceSupport(gi, 1, 2, 0, 0) == e_notimpl);

    std::printf("gameinput core: %u checks passed\n", checks);
    return 0;
}
