// SPDX-License-Identifier: GPL-3.0-or-later
// GameInput v0 for Play guests: IGameInput, IGameInputDevice and
// IGameInputReading over the launcher's real input.
//
// The ABI is the Windows SDK's um/GameInput.h (IGameInput
// 11BE2A7E-4254-445A-9C09-FFC40F006918), which gameinput.dll!GameInputCreate
// returns and the GameInput redistributable still serves through
// GameInputInitialize(IID_IGameInput v0). Later contracts (GameInput::v1..v4
// in the redistributable's headers) have different IIDs, vtables and
// structures; they are not implemented, so every request for one answers
// E_NOINTERFACE and the caller's own version fallback decides what happens.
//
// Sources, never invented:
//   - gamepads: the XInput slots the launcher's WGI poller publishes
//     (xinput/route.h). A slot with no controller is no device. XInput is
//     snapshot-polled, so transitions that begin and end between polls are not observable.
//   - keyboard and mouse: the hardware totals the uwph-u32c record keeps for
//     the launcher's CoreWindow feed (totals.h). Each device appears after its
//     first event.
// Anything without a source (raw reports, force-feedback effects, haptics,
// dispatchers, aggregate devices, system-button and layout callbacks,
// temporal readings) fails with E_NOTIMPL or reports nothing, as the
// interface allows.
//
// No Windows headers, so the native unit test (core-test.cpp) builds it as-is.
#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <memory>
#include <new>
#include <thread>
#include <vector>
#include "totals.h"

#if defined(_WIN32)
#define GI_CALL __stdcall
#else
#define GI_CALL
#endif

namespace gameinput_core {

using HR = int32_t;
constexpr HR s_ok = 0;
constexpr HR e_notimpl = HR(0x80004001u), e_nointerface = HR(0x80004002u), e_pointer = HR(0x80004003u);
constexpr HR e_invalidarg = HR(0x80070057u), e_outofmemory = HR(0x8007000Eu);
constexpr HR e_device_not_found = HR(0x838A0002u), e_reading_not_found = HR(0x838A0003u);
constexpr HR e_reference_reading_too_old = HR(0x838A0004u);

struct Guid { uint32_t data1; uint16_t data2, data3; uint8_t data4[8]; };
inline bool same(const Guid& a, const Guid& b) { return !memcmp(&a, &b, sizeof a); }
constexpr Guid iid_unknown{0x00000000, 0x0000, 0x0000, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}};
// IGameInput per contract: um/GameInput.h (v0), then the redistributable's
// include/v1..v4/GameInput.h.
constexpr Guid iid_game_input[5] = {
    {0x11BE2A7E, 0x4254, 0x445A, {0x9C, 0x09, 0xFF, 0xC4, 0x0F, 0x00, 0x69, 0x18}},
    {0x40FFB7E4, 0x6150, 0x407A, {0xB4, 0x39, 0x13, 0x2B, 0xAD, 0xC0, 0x8D, 0x2D}},
    {0xBBAA66D2, 0x837A, 0x40F7, {0xA3, 0x03, 0x91, 0x7D, 0x50, 0x09, 0x55, 0xF4}},
    {0x20EFC1C7, 0x5D9A, 0x43BA, {0xB2, 0x6F, 0xB8, 0x07, 0xFA, 0x48, 0x60, 0x9C}},
    {0xF2DAAE4C, 0x4D21, 0x4250, {0x89, 0x53, 0x4F, 0x79, 0x1E, 0x62, 0x79, 0xAB}},
};
constexpr Guid iid_reading_v0{0x2156947A, 0xE1FA, 0x4DE0, {0xA3, 0x0B, 0xD8, 0x12, 0x93, 0x1D, 0xBD, 0x8D}};
constexpr Guid iid_device_v0{0x31DD86FB, 0x4C1B, 0x408A, {0x86, 0x8F, 0x43, 0x9B, 0x3C, 0xD4, 0x71, 0x25}};

// GameInputKind
enum : uint32_t { kind_keyboard = 0x10, kind_mouse = 0x20, kind_gamepad = 0x40000 };
// GameInputDeviceStatus
enum : uint32_t { status_none = 0, status_connected = 1, status_input = 2, status_output = 4 };
// GameInputEnumerationKind
enum : uint32_t { enumerate_none = 0, enumerate_async = 1, enumerate_blocking = 2 };
// GameInputGamepadButtons
enum : uint32_t {
    pad_menu = 0x1, pad_view = 0x2, pad_a = 0x4, pad_b = 0x8, pad_x = 0x10, pad_y = 0x20,
    pad_up = 0x40, pad_down = 0x80, pad_left = 0x100, pad_right = 0x200,
    pad_lb = 0x400, pad_rb = 0x800, pad_ls = 0x1000, pad_rs = 0x2000,
};

struct KeyState { uint32_t scanCode; uint32_t codePoint; uint8_t virtualKey; bool isDeadKey; };
struct MouseState { uint32_t buttons; int64_t positionX, positionY, wheelX, wheelY; };
struct GamepadState {
    uint32_t buttons;
    float leftTrigger, rightTrigger, leftThumbstickX, leftThumbstickY, rightThumbstickX, rightThumbstickY;
};
struct BatteryState { float chargeRate, maxChargeRate, remainingCapacity, fullChargeCapacity; int32_t status; };
struct RumbleParams { float lowFrequency, highFrequency, leftTrigger, rightTrigger; };
struct Usage { uint16_t page, id; };
struct Version { uint16_t major, minor, build, revision; };
struct DeviceId { uint8_t value[32]; };
struct KeyboardInfo {
    int32_t kind; uint32_t layout, keyCount, functionKeyCount, maxSimultaneousKeys, platformType, platformSubtype;
    const void* nativeLanguage;
};
struct MouseInfo { uint32_t supportedButtons, sampleRate, sensorDpi; bool hasWheelX, hasWheelY; };
struct GamepadInfo { int32_t labels[14]; };
struct DeviceInfo {
    uint32_t infoSize;
    uint16_t vendorId, productId, revisionNumber;
    uint8_t interfaceNumber, collectionNumber;
    Usage usage;
    Version hardwareVersion, firmwareVersion;
    DeviceId deviceId, deviceRootId;
    int32_t deviceFamily;
    uint32_t capabilities, supportedInput, supportedRumbleMotors;
    uint32_t inputReportCount, outputReportCount, featureReportCount;
    uint32_t controllerAxisCount, controllerButtonCount, controllerSwitchCount;
    uint32_t touchPointCount, touchSensorCount, forceFeedbackMotorCount, hapticFeedbackMotorCount;
    uint32_t deviceStringCount, deviceDescriptorSize;
    const void *inputReportInfo, *outputReportInfo, *featureReportInfo;
    const void *controllerAxisInfo, *controllerButtonInfo, *controllerSwitchInfo;
    const KeyboardInfo* keyboardInfo;
    const MouseInfo* mouseInfo;
    const void *touchSensorInfo, *motionInfo, *arcadeStickInfo, *flightStickInfo;
    const GamepadInfo* gamepadInfo;
    const void *racingWheelInfo, *uiNavigationInfo, *forceFeedbackMotorInfo, *hapticFeedbackMotorInfo;
    const void *displayName, *deviceStrings, *deviceDescriptorData;
    uint32_t supportedSystemButtons;
};

// What the launcher hands this layer. Each hook may be null (no source).
struct PadSample {
    bool connected = false, rumble = false;
    uint64_t connection_id = 0;
    uint16_t buttons = 0;           // XINPUT_GAMEPAD wButtons
    uint8_t leftTrigger = 0, rightTrigger = 0;
    int16_t thumbLX = 0, thumbLY = 0, thumbRX = 0, thumbRY = 0;
};
struct Source {
    bool (*pad)(unsigned slot, PadSample* out) = nullptr;
    bool (*totals)(uwph_input::Totals* out) = nullptr;
    uint64_t (*now_us)() = nullptr;
    uint32_t (*rumble)(unsigned slot, uint64_t connection_id, uint16_t low, uint16_t high) = nullptr;
};

inline GamepadState gamepad_state(const PadSample& s) {
    struct Map { uint16_t xinput; uint32_t gi; };
    static const Map map[] = {
        {0x0010, pad_menu}, {0x0020, pad_view}, {0x1000, pad_a}, {0x2000, pad_b}, {0x4000, pad_x}, {0x8000, pad_y},
        {0x0001, pad_up}, {0x0002, pad_down}, {0x0004, pad_left}, {0x0008, pad_right},
        {0x0100, pad_lb}, {0x0200, pad_rb}, {0x0040, pad_ls}, {0x0080, pad_rs},
    };
    auto axis = [](int16_t v) { return v < -32767 ? -1.f : float(v) / 32767.f; };
    GamepadState g{};
    for (const Map& m : map) if (s.buttons & m.xinput) g.buttons |= m.gi;
    g.leftTrigger = float(s.leftTrigger) / 255.f; g.rightTrigger = float(s.rightTrigger) / 255.f;
    g.leftThumbstickX = axis(s.thumbLX); g.leftThumbstickY = axis(s.thumbLY);
    g.rightThumbstickX = axis(s.thumbRX); g.rightThumbstickY = axis(s.thumbRY);
    return g;
}

constexpr unsigned pad_slots = 4, keyboard_index = 4, mouse_index = 5, device_count = 6;
constexpr unsigned max_keys = 32, history = 64;

struct Device;
struct Entry {
    uint64_t id = 0, seq = 0, timestamp = 0, event_id = 0;
    unsigned device = 0;
    Device* instance = nullptr;
    uint32_t kind = 0;
    GamepadState pad{};
    MouseState mouse{};
    uint32_t keyCount = 0;
    KeyState keys[max_keys]{};
};
// Field by field: the structures carry padding.
inline bool same_state(const Entry& a, const Entry& b) {
    const GamepadState &p = a.pad, &q = b.pad;
    const MouseState &m = a.mouse, &n = b.mouse;
    if (a.kind != b.kind || p.buttons != q.buttons || p.leftTrigger != q.leftTrigger || p.rightTrigger != q.rightTrigger ||
        p.leftThumbstickX != q.leftThumbstickX || p.leftThumbstickY != q.leftThumbstickY ||
        p.rightThumbstickX != q.rightThumbstickX || p.rightThumbstickY != q.rightThumbstickY ||
        m.buttons != n.buttons || m.positionX != n.positionX || m.positionY != n.positionY ||
        m.wheelX != n.wheelX || m.wheelY != n.wheelY || a.keyCount != b.keyCount) return false;
    for (uint32_t i = 0; i < a.keyCount; ++i)
        if (a.keys[i].scanCode != b.keys[i].scanCode || a.keys[i].virtualKey != b.keys[i].virtualKey) return false;
    return true;
}
inline void apply_transition(Entry& e, const uwph_input::Transition& event) {
    if (event.kind == uwph_input::transition_key) {
        const uint32_t scan = event.scanCode | (event.extended ? 0xE000u : 0u);
        uint32_t at = 0;
        while (at < e.keyCount && e.keys[at].scanCode < scan) ++at;
        if (at < e.keyCount && e.keys[at].scanCode == scan) {
            if (event.virtualKey) e.keys[at].virtualKey = event.virtualKey;
            else {
                for (uint32_t i = at + 1; i < e.keyCount; ++i) e.keys[i - 1] = e.keys[i];
                --e.keyCount;
            }
        } else if (event.virtualKey && e.keyCount < max_keys) {
            for (uint32_t i = e.keyCount; i > at; --i) e.keys[i] = e.keys[i - 1];
            e.keys[at] = {scan, 0, event.virtualKey, false};
            ++e.keyCount;
        }
    } else if (event.kind == uwph_input::transition_mouse) {
        e.mouse.positionX += event.dx; e.mouse.positionY += event.dy;
        static const uint16_t downs[] = {uwph_input::mouse_left_down, uwph_input::mouse_right_down,
            uwph_input::mouse_middle_down, uwph_input::mouse_x1_down, uwph_input::mouse_x2_down};
        static const uint16_t ups[] = {uwph_input::mouse_left_up, uwph_input::mouse_right_up,
            uwph_input::mouse_middle_up, uwph_input::mouse_x1_up, uwph_input::mouse_x2_up};
        for (unsigned i = 0; i < 5; ++i) {
            if (event.buttonFlags & downs[i]) e.mouse.buttons |= 1u << i;
            if (event.buttonFlags & ups[i]) e.mouse.buttons &= ~(1u << i);
        }
        if (event.buttonFlags & uwph_input::mouse_wheel) e.mouse.wheelY += int16_t(event.buttonData);
        if (event.buttonFlags & uwph_input::mouse_hwheel) e.mouse.wheelX += int16_t(event.buttonData);
    }
}
inline void reverse_transition(Entry& e, const uwph_input::Transition& event) {
    if (event.kind == uwph_input::transition_key) {
        uwph_input::Transition previous = event;
        previous.virtualKey = event.previousVirtualKey;
        apply_transition(e, previous);
        return;
    }
    if (event.kind != uwph_input::transition_mouse) return;
    e.mouse.positionX -= event.dx; e.mouse.positionY -= event.dy;
    if (event.buttonFlags & uwph_input::mouse_wheel) e.mouse.wheelY -= int16_t(event.buttonData);
    if (event.buttonFlags & uwph_input::mouse_hwheel) e.mouse.wheelX -= int16_t(event.buttonData);
    static const uint16_t downs[] = {uwph_input::mouse_left_down, uwph_input::mouse_right_down,
        uwph_input::mouse_middle_down, uwph_input::mouse_x1_down, uwph_input::mouse_x2_down};
    static const uint16_t ups[] = {uwph_input::mouse_left_up, uwph_input::mouse_right_up,
        uwph_input::mouse_middle_up, uwph_input::mouse_x1_up, uwph_input::mouse_x2_up};
    for (unsigned i = 0; i < 5; ++i) {
        if (event.buttonFlags & ups[i]) e.mouse.buttons |= 1u << i;
        if (event.buttonFlags & downs[i]) e.mouse.buttons &= ~(1u << i);
    }
}

using ReadingCallback = void (GI_CALL*)(uint64_t token, void* context, void* reading, bool overrun);
using DeviceCallback = void (GI_CALL*)(uint64_t token, void* context, void* device, uint64_t timestamp,
                                        uint32_t current, uint32_t previous);

struct Device;
struct Reading;
struct Factory;
struct CallbackFrame { uint64_t token; CallbackFrame* previous; };
inline thread_local CallbackFrame* running_callback = nullptr;
struct ExitCleanupFrame { void (*cleanup)(void*) = nullptr; void* context = nullptr; ExitCleanupFrame* previous = nullptr; bool active = false; };
inline thread_local ExitCleanupFrame* exit_cleanup_stack = nullptr;
inline void push_exit_cleanup(ExitCleanupFrame& frame, void (*cleanup)(void*), void* context) {
    frame.cleanup = cleanup; frame.context = context; frame.previous = exit_cleanup_stack; frame.active = true;
    exit_cleanup_stack = &frame;
}
inline void pop_exit_cleanup(ExitCleanupFrame& frame) {
    if (!frame.active) return;
    if (exit_cleanup_stack == &frame) exit_cleanup_stack = frame.previous;
    else for (ExitCleanupFrame* p = exit_cleanup_stack; p; p = p->previous) if (p->previous == &frame) { p->previous = frame.previous; break; }
    frame.active = false; frame.cleanup(frame.context);
}
inline void drain_exit_cleanups() {
    while (exit_cleanup_stack) {
        ExitCleanupFrame* frame = exit_cleanup_stack;
        exit_cleanup_stack = frame->previous;
        if (frame->active) { frame->active = false; frame->cleanup(frame->context); }
    }
}
inline uint32_t current_thread_active(uint64_t token) {
    uint32_t active = 0;
    for (CallbackFrame* frame = running_callback; frame; frame = frame->previous)
        if (frame->token == token) ++active;
    return active;
}

struct FactoryVtbl {
    HR (GI_CALL* QueryInterface)(Factory*, const Guid*, void**);
    uint32_t (GI_CALL* AddRef)(Factory*);
    uint32_t (GI_CALL* Release)(Factory*);
    uint64_t (GI_CALL* GetCurrentTimestamp)(Factory*);
    HR (GI_CALL* GetCurrentReading)(Factory*, uint32_t, Device*, Reading**);
    HR (GI_CALL* GetNextReading)(Factory*, Reading*, uint32_t, Device*, Reading**);
    HR (GI_CALL* GetPreviousReading)(Factory*, Reading*, uint32_t, Device*, Reading**);
    HR (GI_CALL* GetTemporalReading)(Factory*, uint64_t, Device*, Reading**);
    HR (GI_CALL* RegisterReadingCallback)(Factory*, Device*, uint32_t, float, void*, ReadingCallback, uint64_t*);
    HR (GI_CALL* RegisterDeviceCallback)(Factory*, Device*, uint32_t, uint32_t, uint32_t, void*, DeviceCallback, uint64_t*);
    HR (GI_CALL* RegisterSystemButtonCallback)(Factory*, Device*, uint32_t, void*, void*, uint64_t*);
    HR (GI_CALL* RegisterKeyboardLayoutCallback)(Factory*, Device*, void*, void*, uint64_t*);
    void (GI_CALL* StopCallback)(Factory*, uint64_t);
    bool (GI_CALL* UnregisterCallback)(Factory*, uint64_t, uint64_t);
    HR (GI_CALL* CreateDispatcher)(Factory*, void**);
    HR (GI_CALL* CreateAggregateDevice)(Factory*, uint32_t, Device**);
    HR (GI_CALL* FindDeviceFromId)(Factory*, const DeviceId*, Device**);
    HR (GI_CALL* FindDeviceFromObject)(Factory*, void*, Device**);
    HR (GI_CALL* FindDeviceFromPlatformHandle)(Factory*, void*, Device**);
    HR (GI_CALL* FindDeviceFromPlatformString)(Factory*, const wchar_t*, Device**);
    HR (GI_CALL* EnableOemDeviceSupport)(Factory*, uint16_t, uint16_t, uint8_t, uint8_t);
    void (GI_CALL* SetFocusPolicy)(Factory*, uint32_t);
};
struct ReadingVtbl {
    HR (GI_CALL* QueryInterface)(Reading*, const Guid*, void**);
    uint32_t (GI_CALL* AddRef)(Reading*);
    uint32_t (GI_CALL* Release)(Reading*);
    uint32_t (GI_CALL* GetInputKind)(Reading*);
    uint64_t (GI_CALL* GetSequenceNumber)(Reading*, uint32_t);
    uint64_t (GI_CALL* GetTimestamp)(Reading*);
    void (GI_CALL* GetDevice)(Reading*, Device**);
    bool (GI_CALL* GetRawReport)(Reading*, void**);
    uint32_t (GI_CALL* GetControllerAxisCount)(Reading*);
    uint32_t (GI_CALL* GetControllerAxisState)(Reading*, uint32_t, float*);
    uint32_t (GI_CALL* GetControllerButtonCount)(Reading*);
    uint32_t (GI_CALL* GetControllerButtonState)(Reading*, uint32_t, bool*);
    uint32_t (GI_CALL* GetControllerSwitchCount)(Reading*);
    uint32_t (GI_CALL* GetControllerSwitchState)(Reading*, uint32_t, void*);
    uint32_t (GI_CALL* GetKeyCount)(Reading*);
    uint32_t (GI_CALL* GetKeyState)(Reading*, uint32_t, KeyState*);
    bool (GI_CALL* GetMouseState)(Reading*, MouseState*);
    uint32_t (GI_CALL* GetTouchCount)(Reading*);
    uint32_t (GI_CALL* GetTouchState)(Reading*, uint32_t, void*);
    bool (GI_CALL* GetMotionState)(Reading*, void*);
    bool (GI_CALL* GetArcadeStickState)(Reading*, void*);
    bool (GI_CALL* GetFlightStickState)(Reading*, void*);
    bool (GI_CALL* GetGamepadState)(Reading*, GamepadState*);
    bool (GI_CALL* GetRacingWheelState)(Reading*, void*);
    bool (GI_CALL* GetUiNavigationState)(Reading*, void*);
};
struct DeviceVtbl {
    HR (GI_CALL* QueryInterface)(Device*, const Guid*, void**);
    uint32_t (GI_CALL* AddRef)(Device*);
    uint32_t (GI_CALL* Release)(Device*);
    const DeviceInfo* (GI_CALL* GetDeviceInfo)(Device*);
    uint32_t (GI_CALL* GetDeviceStatus)(Device*);
    void (GI_CALL* GetBatteryState)(Device*, BatteryState*);
    HR (GI_CALL* CreateForceFeedbackEffect)(Device*, uint32_t, const void*, void**);
    bool (GI_CALL* IsForceFeedbackMotorPoweredOn)(Device*, uint32_t);
    void (GI_CALL* SetForceFeedbackMotorGain)(Device*, uint32_t, float);
    HR (GI_CALL* SetHapticMotorState)(Device*, uint32_t, const void*);
    void (GI_CALL* SetRumbleState)(Device*, const RumbleParams*);
    void (GI_CALL* SetInputSynchronizationState)(Device*, bool);
    void (GI_CALL* SendInputSynchronizationHint)(Device*);
    void (GI_CALL* PowerOff)(Device*);
    HR (GI_CALL* CreateRawDeviceReport)(Device*, uint32_t, uint32_t, void**);
    HR (GI_CALL* GetRawDeviceFeature)(Device*, uint32_t, void**);
    HR (GI_CALL* SetRawDeviceFeature)(Device*, void*);
    HR (GI_CALL* SendRawDeviceOutput)(Device*, void*);
    HR (GI_CALL* SendRawDeviceOutputWithResponse)(Device*, void*, void**);
    HR (GI_CALL* ExecuteRawDeviceIoControl)(Device*, uint32_t, size_t, const void*, size_t, void*, size_t*);
    bool (GI_CALL* AcquireExclusiveRawDeviceAccess)(Device*, uint64_t);
    void (GI_CALL* ReleaseExclusiveRawDeviceAccess)(Device*);
};

// Devices live as long as the process (GameInput keeps a device object for a
// disconnected controller too); the count is reported, never freed.
struct Device {
    const DeviceVtbl* vtbl;
    std::atomic<uint32_t> refs{1};
    unsigned index = 0;
    bool connected = false;
    bool rumble_available = false;
    uint32_t generation = 0;
    uint64_t connection_id = 0;
    DeviceInfo info{};
    KeyboardInfo keyboard{};
    MouseInfo mouse{};
    GamepadInfo gamepad{};
};
inline uint32_t release_device(Device* self) {
    uint32_t count = self->refs.load();
    while (count > 1 && !self->refs.compare_exchange_weak(count, count - 1)) {}
    return count > 1 ? count - 1 : 1;   // the hub's own reference stays
}
struct Reading {
    const ReadingVtbl* vtbl;
    std::atomic<uint32_t> refs{1};
    Entry entry;
    Device* device;
};
struct Factory {
    const FactoryVtbl* vtbl;
    std::atomic<uint32_t> refs{1};
};

struct CallbackState {
    bool removing = false, stopped = false;
    uint32_t active = 0;
    std::condition_variable idle;
};
struct Callback {
    uint64_t token = 0, after_event = 0;
    bool reading = false;
    Device* device = nullptr;
    uint32_t kind = 0, statusFilter = 0;
    void* context = nullptr;
    ReadingCallback onReading = nullptr;
    DeviceCallback onDevice = nullptr;
    bool enumerate = false;   // async enumeration still owed
    std::shared_ptr<CallbackState> state = std::make_shared<CallbackState>();
};
struct ReadingInvocation {
    const Callback* callback; void* reading;
    static void call(void* context) {
        auto& invocation = *static_cast<ReadingInvocation*>(context);
        invocation.callback->onReading(invocation.callback->token, invocation.callback->context, invocation.reading, false);
    }
};
struct DeviceInvocation {
    const Callback* callback; Device* device; uint64_t timestamp; uint32_t current, previous;
    static void call(void* context) {
        auto& invocation = *static_cast<DeviceInvocation*>(context);
        invocation.callback->onDevice(invocation.callback->token, invocation.callback->context, invocation.device,
                                      invocation.timestamp, invocation.current, invocation.previous);
    }
};
struct StatusEvent { uint64_t id; Device* instance; uint64_t timestamp; uint32_t current, previous; };
struct SourceSnapshot {
    PadSample pads[pad_slots]{};
    bool pad_live[pad_slots]{};
    uwph_input::Totals totals{};
    bool have_totals = false, rumble_source = false;
    uint64_t timestamp = 0;
};
using PollerLoop = void (*)(void*);
using GuestCall = void (*)(void*);
struct ThreadHooks {
    void (*run)(PollerLoop, void*) = nullptr;
    void (*invoke)(GuestCall, void*) = nullptr;
};
inline thread_local bool in_gameinput_poller = false;

Reading* make_reading(const Entry& e);

struct Hub {
    std::mutex sample_mutex;
    std::mutex mutex;
    Source source;
    std::atomic<bool> source_ready{false};
    Factory object;
    Device devices[device_count];
    Device* current_devices[device_count] = {};
    std::vector<std::unique_ptr<Device>> generations;
    Entry latest[device_count];
    bool have[device_count] = {};
    uint64_t seq[device_count] = {};
    std::deque<Entry> ring;
    uint64_t next_id = 1, next_event = 1, transition_sequence = 0;
    uint32_t keyboard_events = 0, mouse_events = 0;
    std::vector<Callback> callbacks;
    uint64_t next_token = 1;
    std::vector<Entry> new_entries;
    std::vector<StatusEvent> new_status;
    uint32_t focus_policy = 0, active_dispatches = 0, active_enumerations = 0;
    // Callbacks run on the poller thread (or pump() in tests), never under mutex.
    std::recursive_timed_mutex dispatching;
    std::mutex poller_control;
    bool threaded = true, poller_started = false, poller_shutdown = false, poller_permanent_shutdown = false, poller_exiting = false;
    ThreadHooks thread_hooks{};
    std::thread poller;
    std::condition_variable_any wake;

    Hub();
    void set_source(const Source& value) {
        std::lock_guard<std::mutex> lock(mutex);
        if (source_ready.load(std::memory_order_relaxed)) return;
        source = value;
        source_ready.store(true, std::memory_order_release);
    }
    uint64_t now() const {
        if (!source_ready.load(std::memory_order_acquire)) return 0;
        return source.now_us ? source.now_us() : 0;
    }
    uint32_t status(const Device* device) const {
        if (!device || !device->connected) return status_none;
        return status_connected | status_input | (device->rumble_available ? uint32_t(status_output) : 0u);
    }
    uint32_t status(unsigned d) const { return status(current_devices[d]); }
    bool matches(const Entry& e, uint32_t kind, const Device* device) const {
        return (!kind || (e.kind & kind)) && (!device || device == e.instance);
    }
    bool listens(const Callback& c) const { return !c.state->stopped && !c.state->removing; }
    bool matches(const StatusEvent& e, const Callback& c) const {
        return !c.reading && listens(c) && e.id > c.after_event && (!c.device || c.device == e.instance) &&
            (!c.kind || (e.instance->info.supportedInput & c.kind)) && ((e.current ^ e.previous) & c.statusFilter);
    }
    void prune_queues_locked() {
        for (size_t i = 0; i < new_entries.size();) {
            bool wanted = false;
            for (const Callback& c : callbacks)
                if (c.reading && listens(c) && new_entries[i].event_id > c.after_event &&
                    matches(new_entries[i], c.kind, c.device)) { wanted = true; break; }
            if (wanted) ++i; else new_entries.erase(new_entries.begin() + i);
        }
        for (size_t i = 0; i < new_status.size();) {
            bool wanted = false;
            for (const Callback& c : callbacks) if (matches(new_status[i], c)) { wanted = true; break; }
            if (wanted) ++i; else new_status.erase(new_status.begin() + i);
        }
    }
    bool begin_callback(const Callback& c) {
        std::lock_guard<std::mutex> lock(mutex);
        for (Callback& registered : callbacks)
            if (registered.token == c.token && !registered.state->removing && !registered.state->stopped) {
                ++registered.state->active;
                return true;
            }
        return false;
    }
    void end_callback(const Callback& c) {
        std::lock_guard<std::mutex> lock(mutex);
        const uint32_t remaining = --c.state->active;
        if (remaining == 0 || c.state->removing) c.state->idle.notify_all();
        if (remaining == 0 && poller_shutdown) wake.notify_all();
    }
    void invoke_guest_call(GuestCall call, void* context) {
        if (thread_hooks.invoke) thread_hooks.invoke(call, context); else call(context);
    }
    struct CallbackGuard {
        Hub& hub; const Callback& callback; CallbackFrame frame; ExitCleanupFrame exit_frame;
        static void cleanup(void* context) {
            auto& self = *static_cast<CallbackGuard*>(context);
            if (running_callback == &self.frame) running_callback = self.frame.previous;
            self.hub.end_callback(self.callback);
        }
        CallbackGuard(Hub& h, const Callback& c) : hub(h), callback(c), frame{c.token, running_callback} {
            running_callback = &frame;
            push_exit_cleanup(exit_frame, &CallbackGuard::cleanup, this);
        }
        ~CallbackGuard() { pop_exit_cleanup(exit_frame); }
    };
    void append_locked(Entry e, uint64_t now) {
        if (!e.instance) e.instance = current_devices[e.device];
        e.id = next_id++; e.seq = ++seq[e.device]; e.timestamp = now; e.event_id = next_event++;
        latest[e.device] = e; have[e.device] = true;
        ring.push_back(e);
        if (ring.size() > history) ring.pop_front();
        for (const Callback& c : callbacks)
            if (c.reading && listens(c) && matches(e, c.kind, c.device)) { new_entries.push_back(e); break; }
    }
    void connect_locked(Device* device, bool connected, uint64_t now) {
        if (device->connected == connected) return;
        const uint32_t before = status(device);
        device->connected = connected;
        const StatusEvent event{next_event, device, now, status(device), before};
        for (const Callback& c : callbacks) if (matches(event, c)) {
            new_status.push_back(event);
            ++next_event;
            break;
        }
    }
    void initialize_device(Device& x, unsigned d, uint32_t motors, uint32_t generation, uint64_t connection_id, bool rumble_source) {
        static const char* const names[device_count] = {"pad0", "pad1", "pad2", "pad3", "keyboard", "mouse"};
        x.index = d; x.connected = false;
        x.generation = generation; x.connection_id = connection_id;
        x.rumble_available = motors != 0 && rumble_source;
        DeviceInfo& i = x.info;
        i = {};
        i.infoSize = sizeof(DeviceInfo);
        i.deviceFamily = -1;
        i.usage.page = 0x01;
        const char prefix[] = "uwph.gameinput.";
        const size_t prefix_size = sizeof prefix - 1, name_size = strlen(names[d]);
        memcpy(i.deviceId.value, prefix, prefix_size);
        memcpy(i.deviceId.value + prefix_size, names[d], name_size);
        i.deviceRootId = i.deviceId;
        if (generation) memcpy(i.deviceId.value + prefix_size + name_size, &generation, sizeof generation);
        if (d < pad_slots) {
            i.usage.id = 0x05; i.supportedInput = kind_gamepad; i.supportedRumbleMotors = motors;
            static const int32_t labels[14] = {4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 15, 18, 17, 20};
            memcpy(x.gamepad.labels, labels, sizeof labels);
            i.gamepadInfo = &x.gamepad;
        } else if (d == keyboard_index) {
            i.usage.id = 0x06; i.supportedInput = kind_keyboard;
            x.keyboard.kind = -1; x.keyboard.maxSimultaneousKeys = max_keys;
            i.keyboardInfo = &x.keyboard;
        } else {
            i.usage.id = 0x02; i.supportedInput = kind_mouse;
            x.mouse = {uwph_input::button_left | uwph_input::button_right | uwph_input::button_middle |
                       uwph_input::button_4 | uwph_input::button_5, 0, 0, true, true};
            i.mouseInfo = &x.mouse;
        }
    }
    void cycle_pad_locked(unsigned slot, uint32_t motors, uint64_t connection_id, uint64_t now, bool rumble_source) {
        Device* old = current_devices[slot];
        connect_locked(old, false, now);
        auto replacement = std::make_unique<Device>();
        replacement->vtbl = devices[slot].vtbl;
        initialize_device(*replacement, slot, motors, old->generation + 1, connection_id, rumble_source);
        Device* fresh = replacement.get();
        generations.push_back(std::move(replacement));
        current_devices[slot] = fresh;
        have[slot] = false;
        connect_locked(fresh, true, now);
    }
    // Read every source once and record what changed.
    void sample_locked(const SourceSnapshot& snapshot) {
        const uint64_t t = snapshot.timestamp;
        for (unsigned slot = 0; slot < pad_slots; ++slot) {
            const PadSample& s = snapshot.pads[slot];
            const bool live = snapshot.pad_live[slot];
            Device* instance = current_devices[slot];
            if (!live) { if (instance) connect_locked(instance, false, t); continue; }
            const uint32_t motors = s.rumble ? 0x3u : 0u;
            if (!instance) {
                auto initial = std::make_unique<Device>();
                initial->vtbl = devices[slot].vtbl;
                initialize_device(*initial, slot, motors, 0, s.connection_id, snapshot.rumble_source);
                instance = initial.get();
                generations.push_back(std::move(initial));
                current_devices[slot] = instance;
            } else if (instance->info.supportedRumbleMotors != motors || instance->connection_id != s.connection_id) {
                cycle_pad_locked(slot, motors, s.connection_id, t, snapshot.rumble_source);
                instance = current_devices[slot];
            }
            connect_locked(instance, true, t);
            Entry e; e.device = slot; e.instance = instance; e.kind = kind_gamepad; e.pad = gamepad_state(s);
            if (!have[slot] || !same_state(latest[slot], e) || latest[slot].instance != instance) append_locked(e, t);
        }
        const uwph_input::Totals& totals = snapshot.totals;
        if (!snapshot.have_totals) return;
        const uint64_t oldest = totals.input_sequence > uwph_input::transition_capacity
            ? totals.input_sequence - uwph_input::transition_capacity + 1 : 1;
        const bool overrun = transition_sequence + 1 < oldest;
        if (overrun) {
            if (totals.keyboard_events != keyboard_events) {
                Entry e; e.device = keyboard_index; e.instance = current_devices[keyboard_index]; e.kind = kind_keyboard;
                for (unsigned i = 0; i < 512 && e.keyCount < max_keys; ++i)
                    if (totals.keys[i]) e.keys[e.keyCount++] = {i >= 0x100 ? 0xE000u | (i & 0xff) : i, 0, totals.keys[i], false};
                bool retained = false;
                for (uint64_t sequence = totals.input_sequence; sequence >= oldest; --sequence) {
                    const auto& event = totals.transitions[(sequence - 1) % uwph_input::transition_capacity];
                    if (event.sequence == sequence && event.kind == uwph_input::transition_key) {
                        reverse_transition(e, event); retained = true;
                    }
                }
                if (retained) { latest[keyboard_index] = e; have[keyboard_index] = true; }
            }
            if (totals.mouse_events != mouse_events) {
                Entry e; e.device = mouse_index; e.instance = current_devices[mouse_index]; e.kind = kind_mouse;
                e.mouse = {totals.buttons, totals.x, totals.y, totals.wheel_x, totals.wheel_y};
                bool retained = false;
                for (uint64_t sequence = totals.input_sequence; sequence >= oldest; --sequence) {
                    const auto& event = totals.transitions[(sequence - 1) % uwph_input::transition_capacity];
                    if (event.sequence == sequence && event.kind == uwph_input::transition_mouse) {
                        reverse_transition(e, event); retained = true;
                    }
                }
                if (retained) { latest[mouse_index] = e; have[mouse_index] = true; }
            }
            transition_sequence = oldest - 1;
        }
        for (uint64_t sequence = transition_sequence + 1; sequence <= totals.input_sequence; ++sequence) {
            const uwph_input::Transition& event = totals.transitions[(sequence - 1) % uwph_input::transition_capacity];
            if (event.sequence != sequence) continue;
            const unsigned d = event.kind == uwph_input::transition_key ? keyboard_index : mouse_index;
            connect_locked(current_devices[d], true, t);
            Entry e = have[d] ? latest[d] : Entry{};
            e.device = d; e.instance = current_devices[d]; e.kind = d == keyboard_index ? kind_keyboard : kind_mouse;
            apply_transition(e, event);
            append_locked(e, t);
        }
        transition_sequence = totals.input_sequence;
        if (overrun && totals.keyboard_events) {
            connect_locked(current_devices[keyboard_index], true, t);
            Entry e; e.device = keyboard_index; e.instance = current_devices[keyboard_index]; e.kind = kind_keyboard;
            for (unsigned i = 0; i < 512 && e.keyCount < max_keys; ++i)
                if (totals.keys[i]) e.keys[e.keyCount++] = {i >= 0x100 ? 0xE000u | (i & 0xff) : i, 0, totals.keys[i], false};
            if (!have[keyboard_index] || !same_state(latest[keyboard_index], e)) append_locked(e, t);
        }
        if (overrun && totals.mouse_events) {
            connect_locked(current_devices[mouse_index], true, t);
            Entry e; e.device = mouse_index; e.instance = current_devices[mouse_index]; e.kind = kind_mouse;
            e.mouse = {totals.buttons, totals.x, totals.y, totals.wheel_x, totals.wheel_y};
            if (!have[mouse_index] || !same_state(latest[mouse_index], e)) append_locked(e, t);
        }
        keyboard_events = totals.keyboard_events;
        mouse_events = totals.mouse_events;
    }
    void purge_retired_devices() {
        std::unique_lock<std::recursive_timed_mutex> dispatch_lock(dispatching, std::try_to_lock);
        if (!dispatch_lock.owns_lock()) return;
        std::lock_guard<std::mutex> lock(mutex);
        if (active_dispatches || active_enumerations) return;
        for (size_t i = 0; i < generations.size();) {
            Device* candidate = generations[i].get();
            bool referenced = candidate->refs.load() != 1;
            for (Device* current : current_devices) if (current == candidate) referenced = true;
            for (unsigned d = 0; d < device_count; ++d) if (have[d] && latest[d].instance == candidate) referenced = true;
            for (const Entry& entry : ring) if (entry.instance == candidate) referenced = true;
            for (const Entry& entry : new_entries) if (entry.instance == candidate) referenced = true;
            for (const StatusEvent& event : new_status) if (event.instance == candidate) referenced = true;
            for (const Callback& callback : callbacks) if (callback.device == candidate) referenced = true;
            if (referenced) ++i; else generations.erase(generations.begin() + i);
        }
    }
    void sample() {
        {
            // Serialize capture and commit: a slower old source read must never replay after a newer one.
            std::lock_guard<std::mutex> serialized(sample_mutex);
            Source current{};
            if (source_ready.load(std::memory_order_acquire)) current = source;
            SourceSnapshot snapshot;
            snapshot.timestamp = current.now_us ? current.now_us() : 0;
            snapshot.rumble_source = current.rumble != nullptr;
            for (unsigned slot = 0; slot < pad_slots; ++slot)
                snapshot.pad_live[slot] = current.pad && current.pad(slot, &snapshot.pads[slot]) && snapshot.pads[slot].connected;
            snapshot.have_totals = current.totals && current.totals(&snapshot.totals);
            std::lock_guard<std::mutex> lock(mutex);
            if (snapshot.have_totals && snapshot.totals.input_sequence < transition_sequence) snapshot.have_totals = false;
            sample_locked(snapshot);
        }
        purge_retired_devices();
    }
    struct DispatchGuard {
        std::unique_lock<std::recursive_timed_mutex> lock;
        Hub& hub;
        ExitCleanupFrame exit_frame;
        static void cleanup(void* context) {
            auto& self = *static_cast<DispatchGuard*>(context);
            {
                std::lock_guard<std::mutex> lock(self.hub.mutex);
                if (self.hub.active_dispatches) --self.hub.active_dispatches;
            }
            if (self.lock.owns_lock()) self.lock.unlock();
        }
        explicit DispatchGuard(Hub& h) : lock(h.dispatching), hub(h) {
            {
                std::lock_guard<std::mutex> guard(hub.mutex);
                ++hub.active_dispatches;
            }
            push_exit_cleanup(exit_frame, &DispatchGuard::cleanup, this);
        }
        ~DispatchGuard() { pop_exit_cleanup(exit_frame); }
    };
    // Deliver what sample_locked recorded to the registered callbacks.
    void dispatch() {
        DispatchGuard busy(*this);
        std::vector<Entry> entries;
        std::vector<StatusEvent> status_events;
        std::vector<Callback> list;
        std::vector<StatusEvent> owed;
        struct OwedGuard {
            std::vector<StatusEvent>& events;
            ExitCleanupFrame exit_frame;
            static void cleanup(void* context) {
                auto& self = *static_cast<OwedGuard*>(context);
                for (const StatusEvent& s : self.events) if (s.instance) release_device(s.instance);
            }
            explicit OwedGuard(std::vector<StatusEvent>& e) : events(e) {
                push_exit_cleanup(exit_frame, &OwedGuard::cleanup, this);
            }
            ~OwedGuard() { pop_exit_cleanup(exit_frame); }
        } owed_guard(owed);
        {
            std::lock_guard<std::mutex> lock(mutex);
            entries.swap(new_entries); status_events.swap(new_status); list = callbacks;
            bool need_owed = false;
            for (Callback& c : callbacks) if (c.enumerate) {
                need_owed = true;
                c.enumerate = false;
                c.after_event = next_event - 1;
            }
            if (need_owed) {
                const uint64_t snapshot_time = now();
                for (unsigned d = 0; d < device_count; ++d)
                    if (current_devices[d] && current_devices[d]->connected) {
                        current_devices[d]->refs.fetch_add(1);
                        owed.push_back({0, current_devices[d], snapshot_time, status(current_devices[d]), status_none});
                    }
            }
        }
        for (const Callback& c : list) {
            if (c.reading) {
                for (const Entry& e : entries) if (e.event_id > c.after_event && matches(e, c.kind, c.device)) {
                    Reading* r = make_reading(e);
                    if (!r) continue;
                    if (begin_callback(c)) {
                        CallbackGuard guard(*this, c);
                        ReadingInvocation invocation{&c, r};
                        invoke_guest_call(&ReadingInvocation::call, &invocation);
                    }
                    r->vtbl->Release(r);
                }
                continue;
            }
            auto send = [&](const StatusEvent& s) {
                Device* d = s.instance;
                if (s.id && s.id <= c.after_event) return;
                if (c.device && c.device != d) return;
                if (c.kind && !(d->info.supportedInput & c.kind)) return;
                if (!((s.current ^ s.previous) & c.statusFilter)) return;   // the statuses the caller asked about
                if (begin_callback(c)) {
                    CallbackGuard guard(*this, c);
                    DeviceInvocation invocation{&c, d, s.timestamp, s.current, s.previous};
                    invoke_guest_call(&DeviceInvocation::call, &invocation);
                }
            };
            if (c.enumerate) {
                for (const StatusEvent& s : owed) send(s);
            } else {
                for (const StatusEvent& s : status_events) send(s);
            }
        }
    }
    void pump() {
        sample();
        dispatch();
    }
    bool has_dispatchable_locked() const {
        for (const Callback& c : callbacks) if (listens(c)) return true;
        return false;
    }
    void request_poller_stop_locked() {
        if (poller_started && !has_dispatchable_locked()) {
            poller_shutdown = true;
            wake.notify_all();
        }
    }
    static void poller_loop(void* context) {
        Hub& h = *static_cast<Hub*>(context);
        for (;;) {
            {
                std::unique_lock<std::mutex> lock(h.mutex);
                h.wake.wait(lock, [&h] {
                    return h.poller_permanent_shutdown || h.poller_exiting || h.has_dispatchable_locked() || h.poller_shutdown;
                });
                if (h.poller_permanent_shutdown || (h.poller_shutdown && !h.has_dispatchable_locked())) {
                    h.poller_exiting = true; h.poller_started = false; h.wake.notify_all(); return;
                }
                if (h.poller_exiting) return;
                if (h.poller_shutdown && h.has_dispatchable_locked()) {
                    h.poller_shutdown = false;
                    h.wake.notify_all();
                }
            }
            h.pump();
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }
    }
    void set_thread_hooks(ThreadHooks hooks) {
        std::lock_guard<std::mutex> lock(mutex);
        if (!poller_started) { thread_hooks = hooks; poller_permanent_shutdown = false; }
    }
    void ensure_poller_started() {
        if (!threaded) return;
        if (in_gameinput_poller) {
            std::lock_guard<std::mutex> lock(mutex);
            if (!poller_exiting && poller_shutdown && !poller_permanent_shutdown && has_dispatchable_locked()) {
                poller_shutdown = false; poller_started = true; wake.notify_all();
            }
            return;
        }
        std::lock_guard<std::mutex> control(poller_control);
        std::thread old;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (poller.joinable()) {
                if (poller.get_id() == std::this_thread::get_id()) {
                    if (!poller_exiting && poller_shutdown && !poller_permanent_shutdown && has_dispatchable_locked()) {
                        poller_shutdown = false; poller_started = true; wake.notify_all();
                    }
                    return;
                }
                if (poller_started && !poller_exiting) {
                    if (poller_shutdown && !poller_permanent_shutdown && has_dispatchable_locked()) {
                        poller_shutdown = false; wake.notify_all();
                    }
                    return;
                }
                if (!poller_exiting) return;
                old = std::move(poller);
            }
        }
        if (old.joinable()) old.join();
        ThreadHooks hooks;
        {
            std::lock_guard<std::mutex> lock(mutex);
            poller_started = false; poller_shutdown = false; poller_exiting = false;
            if (!threaded || poller_permanent_shutdown || !has_dispatchable_locked()) return;
            poller_started = true; hooks = thread_hooks;
        }
        poller = std::thread([this, hooks] {
            { std::lock_guard<std::mutex> lock(mutex); }
            in_gameinput_poller = true;
            if (hooks.run) hooks.run(&Hub::poller_loop, this);
            else Hub::poller_loop(this);
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (poller_started) { poller_started = false; poller_shutdown = true; poller_exiting = true; wake.notify_all(); }
            }
            in_gameinput_poller = false;
        });
    }
    void join_stopped_poller() {
        if (in_gameinput_poller) return;
        std::lock_guard<std::mutex> control(poller_control);
        if (poller.joinable() && poller.get_id() == std::this_thread::get_id()) return;
        std::thread old;
        {
            std::unique_lock<std::mutex> lock(mutex);
            if (poller_shutdown && poller.joinable())
                wake.wait(lock, [this] { return poller_exiting || !poller_started || !poller_shutdown; });
            if (poller_exiting && poller.joinable()) old = std::move(poller);
        }
        const bool joined = old.joinable();
        if (joined) old.join();
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (joined && !poller.joinable()) {
                poller_started = false;
                poller_exiting = false;
                if (!poller_permanent_shutdown) poller_shutdown = false;
            }
        }
    }
    bool is_poller_thread() const { return in_gameinput_poller; }
    void shutdown_poller() {
        if (in_gameinput_poller) {
            drain_exit_cleanups();
            std::lock_guard<std::mutex> lock(mutex);
            poller_permanent_shutdown = true; poller_shutdown = true; poller_started = false; poller_exiting = true; wake.notify_all();
            return;
        }
        std::lock_guard<std::mutex> control(poller_control);
        std::thread old;
        {
            std::unique_lock<std::mutex> lock(mutex);
            poller_permanent_shutdown = true; poller_shutdown = true; wake.notify_all();
            if (poller.joinable() && poller.get_id() == std::this_thread::get_id()) return;
            if (poller.joinable()) {
                wake.wait(lock, [this] { return poller_exiting || !poller_started; });
                if (poller.joinable()) old = std::move(poller);
            }
        }
        if (old.joinable()) old.join();
        std::lock_guard<std::mutex> lock(mutex);
        poller_started = false; poller_exiting = false; poller_shutdown = true;
    }
};

inline Hub& hub() { static Hub* h = new Hub; return *h; }   // never destroyed: see start_poller_locked

// ---- IGameInputReading -----------------------------------------------------
namespace reading {
inline HR GI_CALL query(Reading* self, const Guid* iid, void** out) {
    if (!out) return e_pointer;
    *out = nullptr;
    if (!iid) return e_invalidarg;
    if (!same(*iid, iid_unknown) && !same(*iid, iid_reading_v0)) return e_nointerface;
    self->refs.fetch_add(1); *out = self; return s_ok;
}
inline uint32_t GI_CALL add_ref(Reading* self) { return self->refs.fetch_add(1) + 1; }
inline uint32_t GI_CALL release(Reading* self) {
    const uint32_t left = self->refs.fetch_sub(1) - 1;
    if (!left) {
        self->device->refs.fetch_sub(1);
        delete self;
    }
    return left;
}
inline uint32_t GI_CALL input_kind(Reading* self) { return self->entry.kind; }
inline uint64_t GI_CALL sequence(Reading* self, uint32_t kind) { return (self->entry.kind & kind) ? self->entry.seq : 0; }
inline uint64_t GI_CALL timestamp(Reading* self) { return self->entry.timestamp; }
inline void GI_CALL device(Reading* self, Device** out) {
    if (!out) return;
    self->device->refs.fetch_add(1); *out = self->device;
}
inline bool GI_CALL raw_report(Reading*, void** out) { if (out) *out = nullptr; return false; }
inline uint32_t GI_CALL zero_count(Reading*) { return 0; }
inline uint32_t GI_CALL zero_axes(Reading*, uint32_t, float*) { return 0; }
inline uint32_t GI_CALL zero_buttons(Reading*, uint32_t, bool*) { return 0; }
inline uint32_t GI_CALL zero_array(Reading*, uint32_t, void*) { return 0; }
inline bool GI_CALL no_state(Reading*, void*) { return false; }
inline uint32_t GI_CALL key_count(Reading* self) { return self->entry.kind & kind_keyboard ? self->entry.keyCount : 0; }
inline uint32_t GI_CALL key_state(Reading* self, uint32_t count, KeyState* out) {
    const uint32_t n = key_count(self) < count ? key_count(self) : count;
    if (out && n) memcpy(out, self->entry.keys, sizeof(KeyState) * n);
    return out ? n : 0;
}
inline bool GI_CALL mouse_state(Reading* self, MouseState* out) {
    if (!out || !(self->entry.kind & kind_mouse)) return false;
    *out = self->entry.mouse; return true;
}
inline bool GI_CALL gamepad_state(Reading* self, GamepadState* out) {
    if (!out || !(self->entry.kind & kind_gamepad)) return false;
    *out = self->entry.pad; return true;
}
inline const ReadingVtbl table = {
    query, add_ref, release, input_kind, sequence, timestamp, device, raw_report,
    zero_count, zero_axes, zero_count, zero_buttons, zero_count, zero_array,
    key_count, key_state, mouse_state, zero_count, zero_array,
    no_state, no_state, no_state, gamepad_state, no_state, no_state,
};
} // namespace reading

inline Reading* make_reading(const Entry& e) {
    Reading* r = new (std::nothrow) Reading{&reading::table, {1}, e, e.instance};
    if (r) r->device->refs.fetch_add(1);
    return r;
}

// ---- IGameInputDevice -------------------------------------------------------
namespace device {
inline HR GI_CALL query(Device* self, const Guid* iid, void** out) {
    if (!out) return e_pointer;
    *out = nullptr;
    if (!iid) return e_invalidarg;
    if (!same(*iid, iid_unknown) && !same(*iid, iid_device_v0)) return e_nointerface;
    self->refs.fetch_add(1); *out = self; return s_ok;
}
inline uint32_t GI_CALL add_ref(Device* self) { return self->refs.fetch_add(1) + 1; }
inline uint32_t GI_CALL release(Device* self) { return release_device(self); }
inline const DeviceInfo* GI_CALL info(Device* self) { return &self->info; }
inline uint32_t GI_CALL status(Device* self) {
    std::lock_guard<std::mutex> lock(hub().mutex);
    return hub().status(self);
}
inline void GI_CALL battery(Device*, BatteryState* out) {
    // No battery source: GameInputBatteryUnknown with no figures.
    if (out) *out = {0, 0, 0, 0, -1};
}
inline HR GI_CALL no_effect(Device*, uint32_t, const void*, void** out) { if (out) *out = nullptr; return e_notimpl; }
inline bool GI_CALL motor_on(Device*, uint32_t) { return false; }
inline void GI_CALL motor_gain(Device*, uint32_t, float) {}
inline HR GI_CALL haptic(Device*, uint32_t, const void*) { return e_notimpl; }
inline void GI_CALL rumble(Device* self, const RumbleParams* params) {
    Hub& h = hub();
    if (self->index >= pad_slots) return;
    auto motor = [](float v) { return uint16_t(v <= 0.f ? 0 : v >= 1.f ? 65535 : uint16_t(v * 65535.f)); };
    std::lock_guard<std::mutex> lock(h.mutex);
    if (h.current_devices[self->index] != self || self->connection_id != h.current_devices[self->index]->connection_id ||
        !self->connected || !self->rumble_available || !h.source.rumble) return;
    h.source.rumble(self->index, self->connection_id,
        params ? motor(params->lowFrequency) : 0, params ? motor(params->highFrequency) : 0);
}
inline void GI_CALL sync_state(Device*, bool) {}
inline void GI_CALL nothing(Device*) {}
inline HR GI_CALL raw_create(Device*, uint32_t, uint32_t, void** out) { if (out) *out = nullptr; return e_notimpl; }
inline HR GI_CALL raw_get(Device*, uint32_t, void** out) { if (out) *out = nullptr; return e_notimpl; }
inline HR GI_CALL raw_send(Device*, void*) { return e_notimpl; }
inline HR GI_CALL raw_send_response(Device*, void*, void** out) { if (out) *out = nullptr; return e_notimpl; }
inline HR GI_CALL raw_ioctl(Device*, uint32_t, size_t, const void*, size_t, void*, size_t* written) {
    if (written) *written = 0;
    return e_notimpl;
}
inline bool GI_CALL raw_acquire(Device*, uint64_t) { return false; }
inline const DeviceVtbl table = {
    query, add_ref, release, info, status, battery, no_effect, motor_on, motor_gain, haptic, rumble,
    sync_state, nothing, nothing, raw_create, raw_get, raw_send, raw_send, raw_send_response, raw_ioctl,
    raw_acquire, nothing,
};
} // namespace device

// ---- IGameInput -------------------------------------------------------------
namespace factory {
inline HR GI_CALL query(Factory* self, const Guid* iid, void** out) {
    if (!out) return e_pointer;
    *out = nullptr;
    if (!iid) return e_invalidarg;
    // v0 only. v1..v4 IGameInput are different contracts: E_NOINTERFACE.
    if (!same(*iid, iid_unknown) && !same(*iid, iid_game_input[0])) return e_nointerface;
    self->refs.fetch_add(1); *out = self; return s_ok;
}
inline uint32_t GI_CALL add_ref(Factory* self) { return self->refs.fetch_add(1) + 1; }
inline uint32_t GI_CALL release(Factory* self) {
    uint32_t count = self->refs.load();
    while (count > 1 && !self->refs.compare_exchange_weak(count, count - 1)) {}
    return count > 1 ? count - 1 : 1;   // process-wide singleton
}
inline uint64_t GI_CALL timestamp(Factory*) { return hub().now(); }
inline bool ours(const Device* d) {
    Hub& h = hub();
    std::lock_guard<std::mutex> lock(h.mutex);
    for (Device* x : h.current_devices) if (d == x) return true;
    for (const Device& x : h.devices) if (d == &x) return true;
    for (const auto& x : h.generations) if (d == x.get()) return true;
    return false;
}
inline HR GI_CALL current(Factory*, uint32_t kind, Device* device, Reading** out) {
    if (!out) return e_pointer;
    *out = nullptr;
    if (device && !ours(device)) return e_invalidarg;
    Hub& h = hub();
    h.sample();
    std::lock_guard<std::mutex> lock(h.mutex);
    const Entry* best = nullptr;
    for (unsigned d = 0; d < device_count; ++d)
        if (h.have[d] && h.current_devices[d] && h.current_devices[d]->connected && h.matches(h.latest[d], kind, device) &&
            (!best || h.latest[d].id > best->id)) best = &h.latest[d];
    if (!best) return e_reading_not_found;
    *out = make_reading(*best);
    return *out ? s_ok : e_outofmemory;
}
inline HR GI_CALL step(Reading* ref, uint32_t kind, Device* device, Reading** out, bool forward) {
    if (!out) return e_pointer;
    *out = nullptr;
    if (!ref || (device && !ours(device))) return e_invalidarg;
    Hub& h = hub();
    if (forward) h.sample();
    std::lock_guard<std::mutex> lock(h.mutex);
    // Readings after ref that the history already dropped cannot be replayed.
    if (forward && !h.ring.empty() && ref->entry.id + 1 < h.ring.front().id) return e_reference_reading_too_old;
    const Entry* hit = nullptr;
    if (forward) {
        for (const Entry& e : h.ring) if (e.id > ref->entry.id && h.matches(e, kind, device)) { hit = &e; break; }
    } else {
        for (auto it = h.ring.rbegin(); it != h.ring.rend(); ++it)
            if (it->id < ref->entry.id && h.matches(*it, kind, device)) { hit = &*it; break; }
    }
    if (!hit) return e_reading_not_found;
    *out = make_reading(*hit);
    return *out ? s_ok : e_outofmemory;
}
inline HR GI_CALL next(Factory*, Reading* ref, uint32_t kind, Device* device, Reading** out) { return step(ref, kind, device, out, true); }
inline HR GI_CALL previous(Factory*, Reading* ref, uint32_t kind, Device* device, Reading** out) { return step(ref, kind, device, out, false); }
inline HR GI_CALL temporal(Factory*, uint64_t, Device*, Reading** out) { if (out) *out = nullptr; return e_notimpl; }
inline HR add_callback(Callback c, uint64_t* token, std::vector<StatusEvent>* blocking_present = nullptr) {
    Hub& h = hub();
    h.sample();
    {
        std::lock_guard<std::mutex> lock(h.mutex);
        c.after_event = h.next_event - 1;
        c.token = h.next_token++;
        *token = c.token;
        if (blocking_present) {
            ++h.active_enumerations;
            const uint64_t snapshot_time = h.now();
            for (unsigned d = 0; d < device_count; ++d)
                if (h.current_devices[d] && h.current_devices[d]->connected) {
                    h.current_devices[d]->refs.fetch_add(1);
                    blocking_present->push_back({0, h.current_devices[d], snapshot_time, h.status(d), status_none});
                }
        }
        h.callbacks.push_back(c);
        if (h.poller_started && !h.poller_exiting && !h.poller_permanent_shutdown) h.poller_shutdown = false;
        h.wake.notify_all();
    }
    h.ensure_poller_started();
    return s_ok;
}
inline HR GI_CALL on_reading(Factory*, Device* device, uint32_t kind, float, void* context, ReadingCallback fn, uint64_t* token) {
    if (!token) return e_pointer;
    *token = 0;
    if (!fn || (device && !ours(device))) return e_invalidarg;
    Callback c; c.reading = true; c.device = device; c.kind = kind; c.context = context; c.onReading = fn;
    return add_callback(c, token);
}
inline HR GI_CALL on_device(Factory*, Device* device, uint32_t kind, uint32_t filter, uint32_t enumeration,
                            void* context, DeviceCallback fn, uint64_t* token) {
    if (!token) return e_pointer;
    *token = 0;
    if (!fn || (device && !ours(device)) || enumeration > enumerate_blocking) return e_invalidarg;
    Callback c; c.device = device; c.kind = kind; c.statusFilter = filter; c.context = context; c.onDevice = fn;
    c.enumerate = enumeration == enumerate_async;
    if (enumeration != enumerate_blocking) return add_callback(c, token);
    // Blocking enumeration: snapshot present devices atomically with after_event so updates are never doubled.
    Hub& h = hub();
    std::vector<StatusEvent> present;
    struct EnumGuard {
        Hub& hub;
        std::vector<StatusEvent>& present;
        ExitCleanupFrame exit_frame;
        static void cleanup(void* context) {
            auto& self = *static_cast<EnumGuard*>(context);
            for (const StatusEvent& s : self.present) if (s.instance) release_device(s.instance);
            std::lock_guard<std::mutex> lock(self.hub.mutex);
            if (self.hub.active_enumerations) --self.hub.active_enumerations;
        }
        EnumGuard(Hub& h, std::vector<StatusEvent>& p) : hub(h), present(p) {
            push_exit_cleanup(exit_frame, &EnumGuard::cleanup, this);
        }
        ~EnumGuard() { pop_exit_cleanup(exit_frame); }
    };
    HR hr = add_callback(c, token, &present);
    if (hr != s_ok) return hr;
    EnumGuard enum_guard(h, present);
    Callback callback;
    {
        std::lock_guard<std::mutex> lock(h.mutex);
        for (const Callback& entry : h.callbacks) if (entry.token == *token) { callback = entry; break; }
    }
    if (!callback.token) return s_ok;
    for (const StatusEvent& s : present) {
        Device* d = s.instance;
        if ((device && device != d) || (kind && !(d->info.supportedInput & kind)) || !(s.current & filter)) continue;
        if (h.begin_callback(callback)) {
            Hub::CallbackGuard guard(h, callback);
            DeviceInvocation invocation{&callback, d, s.timestamp, s.current, s.previous};
            h.invoke_guest_call(&DeviceInvocation::call, &invocation);
        }
    }
    return s_ok;
}
inline HR GI_CALL on_system_button(Factory*, Device*, uint32_t, void*, void*, uint64_t* token) { if (token) *token = 0; return e_notimpl; }
inline HR GI_CALL on_layout(Factory*, Device*, void*, void*, uint64_t* token) { if (token) *token = 0; return e_notimpl; }
inline void GI_CALL stop(Factory*, uint64_t token) {
    Hub& h = hub();
    std::lock_guard<std::mutex> lock(h.mutex);
    for (Callback& c : h.callbacks) if (c.token == token) {
        c.state->stopped = true;
        h.prune_queues_locked();
        h.request_poller_stop_locked();
        return;
    }
}
inline bool GI_CALL unregister(Factory*, uint64_t token, uint64_t timeout_us) {
    Hub& h = hub();
    {
        std::unique_lock<std::mutex> lock(h.mutex);
        auto it = h.callbacks.begin();
        for (; it != h.callbacks.end() && it->token != token; ++it) {}
        if (it == h.callbacks.end()) return false;
        const auto state = it->state;
        state->removing = true;
        h.prune_queues_locked();
        h.request_poller_stop_locked();
        const uint32_t local_active = current_thread_active(token);
        auto is_idle = [&] { return state->active <= local_active; };
        bool idle = true;
        if (timeout_us == ~uint64_t(0)) {
            state->idle.wait(lock, is_idle);
        } else {
            // Clamp huge finite waits so steady_clock/system_clock + duration never overflows signed nanoseconds.
            constexpr uint64_t max_wait_us = uint64_t(1) << 48;
            const uint64_t clamped_us = timeout_us < max_wait_us ? timeout_us : max_wait_us;
            idle = state->idle.wait_for(lock, std::chrono::microseconds(clamped_us), is_idle);
        }
        if (!idle) return false;
        for (auto current = h.callbacks.begin(); current != h.callbacks.end(); ++current)
            if (current->token == token) { h.callbacks.erase(current); h.request_poller_stop_locked(); break; }
    }
    h.join_stopped_poller();
    return true;
}
inline HR GI_CALL dispatcher(Factory*, void** out) { if (out) *out = nullptr; return e_notimpl; }
inline HR GI_CALL aggregate(Factory*, uint32_t, Device** out) { if (out) *out = nullptr; return e_notimpl; }
inline HR GI_CALL from_id(Factory*, const DeviceId* id, Device** out) {
    if (!out) return e_pointer;
    *out = nullptr;
    if (!id) return e_invalidarg;
    Hub& h = hub();
    h.sample();
    std::lock_guard<std::mutex> lock(h.mutex);
    for (Device* d : h.current_devices)
        if (d && d->connected && !memcmp(d->info.deviceId.value, id->value, sizeof id->value)) {
            d->refs.fetch_add(1); *out = d; return s_ok;
        }
    return e_device_not_found;
}
inline HR GI_CALL from_object(Factory*, void*, Device** out) { if (out) *out = nullptr; return e_notimpl; }
inline HR GI_CALL from_string(Factory*, const wchar_t*, Device** out) { if (out) *out = nullptr; return e_notimpl; }
inline HR GI_CALL oem(Factory*, uint16_t, uint16_t, uint8_t, uint8_t) { return e_notimpl; }
inline void GI_CALL focus(Factory*, uint32_t policy) {
    // Recorded only: pads already go quiet while the guest window is inactive
    // (xinput_core::set_active), and CoreWindow input reaches only the focused app.
    std::lock_guard<std::mutex> lock(hub().mutex);
    hub().focus_policy = policy;
}
inline const FactoryVtbl table = {
    query, add_ref, release, timestamp, current, next, previous, temporal, on_reading, on_device,
    on_system_button, on_layout, stop, unregister, dispatcher, aggregate, from_id, from_object,
    from_object, from_string, oem, focus,
};
} // namespace factory

inline Hub::Hub() : object{&factory::table, {1}} {
    for (unsigned d = 0; d < device_count; ++d) {
        devices[d].vtbl = &device::table;
        current_devices[d] = d < pad_slots ? nullptr : &devices[d];
        initialize_device(devices[d], d, 0, 0, 0, false);
    }
}

// ---- Exports ----------------------------------------------------------------
// gameinput.dll / GameInputRedist.dll!GameInputCreate (v0 contract).
inline HR GI_CALL create(void** out) {
    if (!out) return e_pointer;
    Factory* f = &hub().object;
    f->refs.fetch_add(1); *out = f;
    return s_ok;
}
// GameInputRedist.dll!GameInputInitialize: the requested IGameInput contract.
inline HR GI_CALL initialize(const Guid* iid, void** out) {
    if (!out) return e_pointer;
    *out = nullptr;
    Factory* f = &hub().object;
    return f->vtbl->QueryInterface(f, iid, out);
}

// Every name a guest reaches GameInput by: the inbox/GDK gameinput.dll and the
// redistributable's GameInputRedist.dll. Both serve both entry points; the
// contract a caller gets is decided by the IID, not by the file.
inline bool same_name(const char* a, const char* b) {
    for (; *a && *b; ++a, ++b) {
        const char x = *a >= 'A' && *a <= 'Z' ? char(*a + 32) : *a, y = *b >= 'A' && *b <= 'Z' ? char(*b + 32) : *b;
        if (x != y) return false;
    }
    return *a == *b;
}
inline bool handles(const char* dll) {
    return dll && (same_name(dll, "gameinput.dll") || same_name(dll, "gameinputredist.dll"));
}
inline uintptr_t resolve(const char* dll, const char* name) {
    if (!handles(dll) || !name) return 0;   // neither DLL exports by ordinal only
    if (!strcmp(name, "GameInputCreate")) return reinterpret_cast<uintptr_t>(&create);
    if (!strcmp(name, "GameInputInitialize")) return reinterpret_cast<uintptr_t>(&initialize);
    return 0;
}

} // namespace gameinput_core
