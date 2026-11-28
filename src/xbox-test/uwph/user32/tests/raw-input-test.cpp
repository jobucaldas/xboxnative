// SPDX-License-Identifier: GPL-3.0-or-later
// Host-compiler check of RawInput registration, target resolution, packet ring,
// GetRawInputData/GetRawInputBuffer and Win64 ABI layouts, no Windows headers.
#include "../raw_input.h"
#include <cstdio>
#include <cstring>
#include <vector>

using namespace u32c_raw_input;

static int checks;
static int failures;
static void check(bool ok, const char* what) {
    ++checks;
    if (!ok) { std::fprintf(stderr, "FAIL %s\n", what); ++failures; }
}

int main() {
    State state;
    const std::uintptr_t wMain = 0x1000;
    const std::uintptr_t wChild = 0x1001;
    const std::uintptr_t wOther = 0x2000;
    bool wMainAlive = true;
    auto isWin = [&](std::uintptr_t h) {
        return (h == wMain && wMainAlive) || h == wChild || h == wOther;
    };
    auto getRoot = [&](std::uintptr_t h) -> std::uintptr_t {
        return h == wChild ? wMain : h;
    };

    // Registration validation
    std::uint32_t err = 0;
    RawInputDevice badSize{usage_page_generic, usage_keyboard, 0, wMain};
    check(!state.register_devices(&badSize, 1, sizeof(RawInputDevice) - 1, isWin, err) && err == err_invalid_parameter,
          "bad cbSize rejected");
    check(!state.register_devices(nullptr, 1, sizeof(RawInputDevice), isWin, err) && err == err_invalid_parameter,
          "null array rejected");

    RawInputDevice badRemove{usage_page_generic, usage_keyboard, ridev_remove, wMain};
    check(!state.register_devices(&badRemove, 1, sizeof(RawInputDevice), isWin, err) && err == err_invalid_parameter,
          "RIDEV_REMOVE with non-null hwndTarget rejected");

    RawInputDevice badSink{usage_page_generic, usage_keyboard, ridev_inputsink, 0};
    check(!state.register_devices(&badSink, 1, sizeof(RawInputDevice), isWin, err) && err == err_invalid_parameter,
          "RIDEV_INPUTSINK without hwndTarget rejected");

    RawInputDevice badPageOnly{usage_page_generic, usage_keyboard, ridev_pageonly, wMain};
    check(!state.register_devices(&badPageOnly, 1, sizeof(RawInputDevice), isWin, err) && err == err_invalid_parameter,
          "RIDEV_PAGEONLY with non-zero usage rejected");

    RawInputDevice badHwnd{usage_page_generic, usage_keyboard, 0, 0x9999};
    check(!state.register_devices(&badHwnd, 1, sizeof(RawInputDevice), isWin, err) && err == err_invalid_window_handle,
          "invalid hwndTarget rejected");

    // Register RIDEV_PAGEONLY + RIDEV_EXCLUDE keyboard + mouse RIDEV_NOLEGACY
    RawInputDevice regs[3] = {
        {usage_page_generic, 0, ridev_pageonly, wMain},
        {usage_page_generic, usage_keyboard, ridev_exclude, 0},
        {usage_page_generic, usage_mouse, ridev_nolegacy, wMain},
    };
    check(state.register_devices(regs, 3, sizeof(RawInputDevice), isWin, err), "register pageonly + exclude + mouse");

    std::uint32_t count = 0;
    check(state.get_registered_devices(nullptr, &count, sizeof(RawInputDevice), err) == 0 && count == 3,
          "get_registered_devices count query");
    RawInputDevice outRegs[3]{};
    count = 2;
    check(state.get_registered_devices(outRegs, &count, sizeof(RawInputDevice), err) == ~0u &&
          err == err_insufficient_buffer && count == 3, "get_registered_devices insufficient buffer");
    check(state.get_registered_devices(outRegs, &count, sizeof(RawInputDevice), err) == 3 && count == 3,
          "get_registered_devices copy");

    // RIDEV_EXCLUDE overrides RIDEV_PAGEONLY and never sets noLegacy
    auto rKbdExcl = state.resolve_target(usage_keyboard, wMain, 0, wMain, isWin, getRoot);
    check(!rKbdExcl.deliver && !rKbdExcl.noLegacy, "RIDEV_EXCLUDE blocks keyboard even with PAGEONLY");

    // Mouse RIDEV_NOLEGACY foreground vs background
    auto rMouseFg = state.resolve_target(usage_mouse, 0, 0, wMain, isWin, getRoot);
    check(rMouseFg.deliver && rMouseFg.noLegacy && rMouseFg.target == wMain && rMouseFg.rimCode == rim_input,
          "mouse foreground delivers RIM_INPUT + noLegacy");
    auto rMouseBg = state.resolve_target(usage_mouse, 0, 0, wOther, isWin, getRoot);
    check(!rMouseBg.deliver && !rMouseBg.noLegacy, "mouse background without INPUTSINK does not deliver");

    // Keyboard with INPUTSINK + NOLEGACY on child window
    RawInputDevice kbdSink{usage_page_generic, usage_keyboard, ridev_inputsink | ridev_nolegacy, wChild};
    check(state.register_devices(&kbdSink, 1, sizeof(RawInputDevice), isWin, err), "register kbd inputsink+nolegacy");
    auto rKbdRootFg = state.resolve_target(usage_keyboard, 0, 0, wMain, isWin, getRoot);
    check(rKbdRootFg.deliver && rKbdRootFg.noLegacy && rKbdRootFg.target == wChild && rKbdRootFg.rimCode == rim_input,
          "child of foreground root delivers RIM_INPUT");
    auto rKbdSinkBg = state.resolve_target(usage_keyboard, 0, 0, wOther, isWin, getRoot);
    check(rKbdSinkBg.deliver && rKbdSinkBg.noLegacy && rKbdSinkBg.target == wChild && rKbdSinkBg.rimCode == rim_inputsink,
          "background INPUTSINK delivers RIM_INPUTSINK");

    // RIDEV_PAGEONLY alone does not set noLegacy; unflagged keyboard falls back to focus->fg->fallback
    RawInputDevice clearAll[3] = {
        {usage_page_generic, 0, ridev_remove, 0},
        {usage_page_generic, usage_keyboard, ridev_remove, 0},
        {usage_page_generic, usage_mouse, ridev_remove, 0},
    };
    check(state.register_devices(clearAll, 3, sizeof(RawInputDevice), isWin, err), "remove all registrations");
    RawInputDevice kbdDefault{usage_page_generic, usage_keyboard, 0, 0};
    check(state.register_devices(&kbdDefault, 1, sizeof(RawInputDevice), isWin, err), "register default kbd");
    auto rDefault = state.resolve_target(usage_keyboard, wMain, wChild, wMain, isWin, getRoot);
    check(rDefault.deliver && !rDefault.noLegacy && rDefault.target == wChild && rDefault.rimCode == rim_input,
          "null hwndTarget picks focus over fg");

    // Push packets, GetRawInputData (RID_HEADER / RID_INPUT / errors), GetRawInputBuffer
    RawInput kp{};
    kp.header = {rim_type_keyboard, raw_keyboard_packet_size, 0x1111, rim_input};
    kp.data.keyboard = {0x1e, ri_key_make, 0, 'A', wm_keydown, 0};
    const std::uintptr_t h1 = state.push_packet(10, wChild, kp);

    RawInput mp{};
    mp.header = {rim_type_mouse, raw_mouse_packet_size, 0x2222, rim_input};
    mp.data.mouse.usFlags = mouse_move_relative;
    mp.data.mouse.usButtonFlags = ri_mouse_left_down | ri_mouse_wheel;
    mp.data.mouse.usButtonData = static_cast<std::uint16_t>(-120);
    mp.data.mouse.lLastX = 12;
    mp.data.mouse.lLastY = -7;
    const std::uintptr_t h2 = state.push_packet(10, wMain, mp);
    const std::uintptr_t hOtherThread = state.push_packet(20, wOther, mp);
    check(h1 != 0 && h2 == h1 + 1 && hOtherThread == h2 + 1, "monotonic non-zero handles");

    // Size query + RID_HEADER (keeps packet inBuffer) + RID_INPUT (removes from buffer)
    std::uint32_t sz = 0;
    check(state.get_data(h1, rid_header, nullptr, &sz, sizeof(RawInputHeader), err) == 0 &&
          sz == sizeof(RawInputHeader), "get_data RID_HEADER size query");
    RawInputHeader hdr{};
    check(state.get_data(h1, rid_header, &hdr, &sz, sizeof(RawInputHeader), err) == sizeof(RawInputHeader) &&
          hdr.dwType == rim_type_keyboard && hdr.dwSize == raw_keyboard_packet_size,
          "get_data RID_HEADER read");

    sz = 0;
    check(state.get_data(h1, rid_input, nullptr, &sz, sizeof(RawInputHeader), err) == 0 &&
          sz == raw_keyboard_packet_size, "get_data RID_INPUT size query");
    sz = raw_keyboard_packet_size - 1;
    RawInput outPkt{};
    check(state.get_data(h1, rid_input, &outPkt, &sz, sizeof(RawInputHeader), err) == ~0u &&
          err == err_insufficient_buffer && sz == raw_keyboard_packet_size,
          "get_data insufficient buffer");
    check(state.get_data(h1, rid_input, &outPkt, &sz, sizeof(RawInputHeader), err) == raw_keyboard_packet_size &&
          outPkt.data.keyboard.VKey == 'A' && outPkt.data.keyboard.MakeCode == 0x1e,
          "get_data RID_INPUT read");

    // Validation errors for get_data
    check(state.get_data(h1, rid_input, &outPkt, &sz, sizeof(RawInputHeader) - 1, err) == ~0u &&
          err == err_invalid_parameter, "get_data bad headerSize");
    check(state.get_data(0xdeadbeef, rid_input, &outPkt, &sz, sizeof(RawInputHeader), err) == ~0u &&
          err == err_invalid_handle, "get_data invalid handle");

    // GetRawInputBuffer only returns remaining inBuffer packets for matching thread (h2, NOT h1 or hOtherThread)
    std::vector<std::uintptr_t> consumed;
    sz = 0;
    check(state.get_buffer(10, nullptr, &sz, sizeof(RawInputHeader), err, consumed) == 0 &&
          sz == raw_mouse_packet_size && consumed.empty(), "get_buffer size query picks remaining thread packet");
    std::uint8_t buf[128]{};
    sz = raw_mouse_packet_size - 1;
    check(state.get_buffer(10, buf, &sz, sizeof(RawInputHeader), err, consumed) == ~0u &&
          err == err_insufficient_buffer && sz == raw_mouse_packet_size,
          "get_buffer insufficient buffer");
    sz = sizeof(buf);
    check(state.get_buffer(10, buf, &sz, sizeof(RawInputHeader), err, consumed) == 1 &&
          consumed.size() == 1 && consumed[0] == h2, "get_buffer consumes h2");
    RawInput readBack{};
    std::memcpy(&readBack, buf, raw_mouse_packet_size);
    check(readBack.header.dwType == rim_type_mouse && readBack.data.mouse.lLastX == 12 &&
          readBack.data.mouse.lLastY == -7 &&
          static_cast<std::int16_t>(readBack.data.mouse.usButtonData) == -120,
          "get_buffer mouse payload intact");

    // Second get_buffer on thread 10 returns 0; thread 20 still has hOtherThread
    consumed.clear();
    sz = sizeof(buf);
    check(state.get_buffer(10, buf, &sz, sizeof(RawInputHeader), err, consumed) == 0 && consumed.empty(),
          "get_buffer empty after drain");
    sz = sizeof(buf);
    check(state.get_buffer(20, buf, &sz, sizeof(RawInputHeader), err, consumed) == 1 &&
          consumed.size() == 1 && consumed[0] == hOtherThread, "thread 20 packet untouched");

    // Multiple buffered packets aligned to 8 bytes + partial capacity stops cleanly
    const std::uintptr_t b1 = state.push_packet(30, wMain, kp);
    const std::uintptr_t b2 = state.push_packet(30, wMain, mp);
    const std::uintptr_t b3 = state.push_packet(30, wMain, kp);
    consumed.clear();
    sz = raw_keyboard_packet_size + 16; // fits b1 (40B) + padding, not b2 (48B)
    check(state.get_buffer(30, buf, &sz, sizeof(RawInputHeader), err, consumed) == 1 &&
          consumed.size() == 1 && consumed[0] == b1, "get_buffer stops before overflow");
    consumed.clear();
    sz = sizeof(buf);
    check(state.get_buffer(30, buf, &sz, sizeof(RawInputHeader), err, consumed) == 2 &&
          consumed.size() == 2 && consumed[0] == b2 && consumed[1] == b3, "get_buffer drains remaining two");

    // Ring eviction evicts oldest handle
    std::vector<std::uintptr_t> handles;
    for (std::size_t i = 0; i < State::ring_capacity + 5; ++i) {
        handles.push_back(state.push_packet(40, wMain, kp));
    }
    sz = sizeof(outPkt);
    check(state.get_data(handles[0], rid_input, &outPkt, &sz, sizeof(RawInputHeader), err) == ~0u &&
          err == err_invalid_handle, "evicted handle returns invalid handle");
    check(state.get_data(handles.back(), rid_input, &outPkt, &sz, sizeof(RawInputHeader), err) == raw_keyboard_packet_size,
          "newest handle still readable after wrap");

    // on_destroy_window clears target registration and buffered packets for that hwnd
    RawInputDevice boundRegs[2] = {
        {usage_page_generic, usage_keyboard, 0, wMain},
        {usage_page_generic, usage_mouse, 0, 0},
    };
    check(state.register_devices(boundRegs, 2, sizeof(RawInputDevice), isWin, err), "register bound + unbound");
    state.push_packet(50, wMain, kp);
    wMainAlive = false;
    state.on_destroy_window(wMain);
    count = 0;
    check(state.get_registered_devices(nullptr, &count, sizeof(RawInputDevice), err) == 0 && count == 2,
          "on_destroy_window keeps registrations listed, as on Windows");
    consumed.clear();
    sz = sizeof(buf);
    check(state.get_buffer(50, buf, &sz, sizeof(RawInputHeader), err, consumed) == 0,
          "on_destroy_window clears buffered packets for destroyed hwnd");

    // retire: a removed WM_INPUT leaves GetRawInputBuffer but stays readable by GetRawInputData
    const auto rh = state.push_packet(60, 0, kp);
    state.retire(rh);
    consumed.clear();
    sz = sizeof(buf);
    check(state.get_buffer(60, buf, &sz, sizeof(RawInputHeader), err, consumed) == 0 && consumed.empty(),
          "retired packet is not returned by get_buffer");
    sz = sizeof(outPkt);
    check(state.get_data(rh, rid_input, &outPkt, &sz, sizeof(RawInputHeader), err) == raw_keyboard_packet_size,
          "retired packet stays readable by get_data");

    // RIDEV_NOLEGACY only for generic desktop keyboard and mouse
    RawInputDevice badLegacy{usage_page_generic, 4, ridev_nolegacy, 0};
    check(!state.register_devices(&badLegacy, 1, sizeof(RawInputDevice), isWin, err) && err == err_invalid_parameter,
          "RIDEV_NOLEGACY rejected for other usages");
    badLegacy = {usage_page_generic, 0, ridev_nolegacy, 0};
    check(!state.register_devices(&badLegacy, 1, sizeof(RawInputDevice), isWin, err) && err == err_invalid_parameter,
          "RIDEV_NOLEGACY rejected for the page-only registration");

    // Synthetic keyboard/mouse device_info
    RidDeviceInfo di{};
    sz = 0;
    check(State::device_info(true, ridi_device_info, nullptr, &sz, err) == 0 && sz == sizeof(RidDeviceInfo),
          "keyboard RIDI_DEVICEINFO size query");
    check(State::device_info(true, ridi_device_info, &di, &sz, err) == sizeof(RidDeviceInfo) &&
          di.dwType == rim_type_keyboard && di.keyboard.dwNumberOfFunctionKeys == 12,
          "keyboard RIDI_DEVICEINFO payload");
    check(State::device_info(false, ridi_device_info, &di, &sz, err) == sizeof(RidDeviceInfo) &&
          di.dwType == rim_type_mouse && di.mouse.dwNumberOfButtons == 5 && di.mouse.fHasHorizontalWheel == 1,
          "mouse RIDI_DEVICEINFO payload");
    char16_t nameBuf[128]{};
    sz = 0;
    check(State::device_info(true, ridi_device_name, nullptr, &sz, err) == 0 && sz > 0,
          "keyboard RIDI_DEVICENAME size query");
    check(State::device_info(true, ridi_device_name, nameBuf, &sz, err) == sz && nameBuf[0] == u'\\',
          "keyboard RIDI_DEVICENAME payload");
    sz = 99;
    check(State::device_info(false, ridi_preparsed_data, nullptr, &sz, err) == 0 && sz == 0,
          "RIDI_PREPARSEDDATA returns 0 bytes");

    if (failures) return 1;
    std::printf("PASS: RawInput host state/ring/ABI (%d checks)\n", checks);
    return 0;
}
