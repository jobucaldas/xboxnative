// SPDX-License-Identifier: GPL-3.0-or-later
// Host C++ unit tests for pure UWP-safe user32 state headers (menu_state.h,
// resource_strings.h, window_placement.h) without Windows headers
#include "../menu_state.h"
#include "../resource_strings.h"
#include "../window_placement.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::fprintf(stderr, "FAIL (%s:%d): %s\n", __FILE__, __LINE__, #cond); \
        std::abort(); \
    } \
} while (0)

namespace {

static void put_u16(std::vector<std::uint8_t>& buf, std::size_t off, std::uint16_t v) {
    CHECK(off + 2 <= buf.size());
    std::memcpy(&buf[off], &v, 2);
}

static void put_u32(std::vector<std::uint8_t>& buf, std::size_t off, std::uint32_t v) {
    CHECK(off + 4 <= buf.size());
    std::memcpy(&buf[off], &v, 4);
}

struct StrBlockSpec {
    std::uint16_t blockId;
    std::uint16_t langId;
    std::u16string entries[16];
};

static std::vector<std::uint8_t> build_test_pe32plus_strings(const std::vector<StrBlockSpec>& blocks) {
    // Layout:
    // 0x000: DOS header (e_lfanew = 0x80)
    // 0x080: PE signature + COFF (20B) + PE32+ optional header (240B) => ends at 0x188
    // 0x200: Resource section
    const std::size_t root = 0x200;
    std::vector<std::uint8_t> pe(0x1000, 0);
    put_u16(pe, 0, 0x5a4du);
    put_u32(pe, 60, 0x80u);
    put_u32(pe, 0x80, 0x00004550u);
    put_u16(pe, 0x80 + 4 + 16, 240u); // SizeOfOptionalHeader
    const std::size_t opt = 0x80 + 24;
    put_u16(pe, opt, 0x020bu);       // PE32+ magic
    put_u32(pe, opt + 56, 0x1000u);  // SizeOfImage
    put_u32(pe, opt + 108, 16u);     // NumberOfRvaAndSizes
    put_u32(pe, opt + 112 + 2 * 8, static_cast<std::uint32_t>(root));

    // Root directory: 1 ID entry for RT_STRING (6)
    std::size_t cursor = root;
    put_u16(pe, cursor + 14, 1u);
    const std::size_t typeDirOff = 16u + 8u;
    put_u32(pe, cursor + 16, 6u);
    put_u32(pe, cursor + 20, 0x80000000u | static_cast<std::uint32_t>(typeDirOff));
    cursor = root + typeDirOff;

    // Type directory: N block entries
    put_u16(pe, cursor + 14, static_cast<std::uint16_t>(blocks.size()));
    const std::size_t blockEntriesStart = cursor + 16;
    cursor = blockEntriesStart + blocks.size() * 8;

    for (std::size_t i = 0; i < blocks.size(); ++i) {
        const auto& b = blocks[i];
        const std::size_t langDirRva = cursor;
        put_u32(pe, blockEntriesStart + i * 8, b.blockId);
        put_u32(pe, blockEntriesStart + i * 8 + 4, 0x80000000u | static_cast<std::uint32_t>(langDirRva - root));

        // Language directory with 1 entry -> 16-byte data entry -> string bundle data
        put_u16(pe, langDirRva + 14, 1u);
        const std::size_t dataEntryRva = langDirRva + 24;
        put_u32(pe, langDirRva + 16, b.langId);
        put_u32(pe, langDirRva + 20, static_cast<std::uint32_t>(dataEntryRva - root));

        const std::size_t dataRva = dataEntryRva + 16;
        std::size_t pos = dataRva;
        for (int s = 0; s < 16; ++s) {
            const auto& text = b.entries[s];
            const std::uint16_t len = static_cast<std::uint16_t>(text.size());
            if (pos + 2 + len * 2 > pe.size()) pe.resize(pos + 2 + len * 2 + 256, 0);
            put_u16(pe, pos, len);
            pos += 2;
            for (std::size_t c = 0; c < len; ++c) {
                put_u16(pe, pos + c * 2, static_cast<std::uint16_t>(text[c]));
            }
            pos += len * 2;
        }
        put_u32(pe, dataEntryRva, static_cast<std::uint32_t>(dataRva));
        put_u32(pe, dataEntryRva + 4, static_cast<std::uint32_t>(pos - dataRva));
        cursor = (pos + 3u) & ~std::size_t(3u);
    }

    put_u32(pe, opt + 56, static_cast<std::uint32_t>(pe.size()));
    return pe;
}

static unsigned test_menu_state() {
    unsigned n = 0;
    static_assert(sizeof(u32c_menu::MenuItemInfoW) == 80, "Win64 MENUITEMINFOW layout");
    static_assert(offsetof(u32c_menu::MenuItemInfoW, cbSize) == 0, "cbSize");
    static_assert(offsetof(u32c_menu::MenuItemInfoW, wID) == 16, "wID");
    static_assert(offsetof(u32c_menu::MenuItemInfoW, hSubMenu) == 24, "hSubMenu");
    static_assert(offsetof(u32c_menu::MenuItemInfoW, dwTypeData) == 56, "dwTypeData");
    static_assert(offsetof(u32c_menu::MenuItemInfoW, cch) == 64, "cch");
    static_assert(offsetof(u32c_menu::MenuItemInfoW, hbmpItem) == 72, "hbmpItem");

    u32c_menu::State state;
    std::uint32_t err = 0;

    // Invalid handles and parameter checks
    CHECK(!state.is_menu(0));
    CHECK(!state.is_menu(0x1234));
    CHECK(!state.destroy_menu(0x1234, err) && err == u32c_menu::err_invalid_menu_handle);
    ++n;

    // Popup menu lifecycle + item operations
    err = 0;
    const auto root = state.create_popup(err);
    CHECK(root != 0 && err == 0 && state.is_menu(root));
    const auto sub = state.create_popup(err);
    CHECK(sub != 0 && state.is_menu(sub));
    CHECK(state.insert_menu(sub, 0, u32c_menu::mf_byposition, 2001u, u"Sub Action", err));
    CHECK(state.insert_menu(root, 0, u32c_menu::mf_byposition, 1001u, u"First", err));
    CHECK(state.insert_menu(root, std::uint32_t(-1), u32c_menu::mf_byposition | u32c_menu::mf_separator, 0, u"", err));
    CHECK(state.insert_menu(root, std::uint32_t(-1), u32c_menu::mf_byposition | u32c_menu::mf_popup, sub, u"More", err));
    CHECK(state.insert_menu(root, 1001u, u32c_menu::mf_bycommand | u32c_menu::mf_checked, 1000u, u"Zero", err));
    CHECK(!state.insert_menu(root, std::uint32_t(-1), u32c_menu::mf_bycommand, 7777u, u"BadNegOne", err));
    CHECK(err == u32c_menu::err_menu_item_not_found);
    CHECK(!state.insert_menu(root, 0, u32c_menu::mf_byposition | u32c_menu::mf_popup, 0xdeadbeefu, u"BadSub", err));
    CHECK(err == u32c_menu::err_invalid_menu_handle);
    ++n;

    // CheckMenuItem and EnableMenuItem (including submenu command lookup)
    err = 0;
    CHECK(state.check_menu_item(root, 1000u, u32c_menu::mf_bycommand | u32c_menu::mf_checked, err) == u32c_menu::mf_checked);
    CHECK(state.check_menu_item(root, 2001u, u32c_menu::mf_bycommand | u32c_menu::mf_checked, err) == 0u);
    CHECK(state.check_menu_item(root, 2001u, u32c_menu::mf_bycommand, err) == u32c_menu::mf_checked);
    CHECK(state.enable_menu_item(root, 2001u, u32c_menu::mf_bycommand | u32c_menu::mf_grayed, err) == 0u);
    CHECK(state.enable_menu_item(root, 2001u, u32c_menu::mf_bycommand | u32c_menu::mf_disabled, err) == u32c_menu::mf_grayed);
    CHECK(state.enable_menu_item(root, 9999u, u32c_menu::mf_bycommand, err) == std::uint32_t(-1) &&
           err == u32c_menu::err_menu_item_not_found);
    ++n;

    // GetMenuItemInfoW / SetMenuItemInfoW queries, length probe, and truncation
    char16_t textBuf[4]{};
    auto writeText = [](std::uintptr_t dst, std::uint32_t cch, const std::u16string& s) -> std::uint32_t {
        auto* out = reinterpret_cast<char16_t*>(dst);
        const std::uint32_t copied = (std::min)(cch - 1, static_cast<std::uint32_t>(s.size()));
        if (copied) std::memcpy(out, s.data(), copied * sizeof(char16_t));
        out[copied] = 0;
        return copied;
    };
    auto readText = [](std::uintptr_t src) -> std::u16string {
        return src ? std::u16string(reinterpret_cast<const char16_t*>(src)) : std::u16string();
    };

    u32c_menu::MenuItemInfoW info{};
    info.cbSize = sizeof(info);
    info.fMask = u32c_menu::miim_string | u32c_menu::miim_state | u32c_menu::miim_id | u32c_menu::miim_data;
    CHECK(state.get_menu_item_info(root, 2001u, false, &info, err, writeText));
    CHECK(info.wID == 2001u && info.fState == u32c_menu::mf_disabled && info.cch == 10u);
    info.dwTypeData = reinterpret_cast<std::uintptr_t>(textBuf);
    info.cch = 4;
    CHECK(state.get_menu_item_info(root, 2001u, false, &info, err, writeText));
    CHECK(info.cch == 3u && std::u16string(textBuf) == u"Sub");
    info.fMask = u32c_menu::miim_data | u32c_menu::miim_string;
    info.dwItemData = 0x123456789abcdef0ull;
    info.dwTypeData = reinterpret_cast<std::uintptr_t>(u"Updated");
    CHECK(state.set_menu_item_info(root, 2001u, false, &info, err, readText));
    char16_t fullBuf[16]{};
    info.fMask = u32c_menu::miim_data | u32c_menu::miim_string;
    info.dwTypeData = reinterpret_cast<std::uintptr_t>(fullBuf);
    info.cch = 16;
    CHECK(state.get_menu_item_info(root, 2001u, false, &info, err, writeText));
    CHECK(info.dwItemData == 0x123456789abcdef0ull && std::u16string(fullBuf) == u"Updated");
    info.cbSize = 44u;
    CHECK(!state.get_menu_item_info(root, 2001u, false, &info, err, writeText) &&
           err == u32c_menu::err_invalid_parameter);

    // MIIM_TYPE | MIIM_STRING on separator and bitmap must not clobber dwTypeData or invoke string write
    CHECK(state.insert_menu(root, std::uint32_t(-1), u32c_menu::mf_byposition | u32c_menu::mf_bitmap, 3001u, u"", err));
    u32c_menu::MenuItemInfoW setBmp{};
    setBmp.cbSize = sizeof(setBmp);
    setBmp.fMask = u32c_menu::miim_bitmap;
    setBmp.hbmpItem = 0xdead0001u;
    CHECK(state.set_menu_item_info(root, 3001u, false, &setBmp, err, readText));
    bool writeInvoked = false;
    auto trapWrite = [&](std::uintptr_t dst, std::uint32_t cch, const std::u16string& s) -> std::uint32_t {
        writeInvoked = true;
        return writeText(dst, cch, s);
    };
    u32c_menu::MenuItemInfoW bmpInfo{};
    bmpInfo.cbSize = sizeof(bmpInfo);
    bmpInfo.fMask = u32c_menu::miim_type | u32c_menu::miim_string;
    bmpInfo.cch = 16;
    CHECK(state.get_menu_item_info(root, 3001u, false, &bmpInfo, err, trapWrite));
    CHECK(!writeInvoked && bmpInfo.dwTypeData == 0xdead0001u && bmpInfo.cch == 0u);

    // Separator at index 2 (Zero, First, separator, More, bitmap)
    u32c_menu::MenuItemInfoW sepInfo{};
    sepInfo.cbSize = sizeof(sepInfo);
    sepInfo.fMask = u32c_menu::miim_type | u32c_menu::miim_string;
    sepInfo.cch = 16;
    sepInfo.dwTypeData = 0x1234u;
    CHECK(state.get_menu_item_info(root, 2u, true, &sepInfo, err, trapWrite));
    CHECK(!writeInvoked && sepInfo.dwTypeData == 0u && sepInfo.cch == 0u &&
          (sepInfo.fType & u32c_menu::mf_separator) != 0);

    char16_t sepStr[4]{u'X', u'Y', 0, 0};
    sepInfo.fMask = u32c_menu::miim_string;
    sepInfo.dwTypeData = reinterpret_cast<std::uintptr_t>(sepStr);
    sepInfo.cch = 4;
    CHECK(state.get_menu_item_info(root, 2u, true, &sepInfo, err, writeText));
    CHECK(sepInfo.cch == 0u && sepStr[0] == 0);

    // Submenu item remains findable by updated wID as well as subMenu handle
    u32c_menu::MenuItemInfoW reId{};
    reId.cbSize = sizeof(reId);
    reId.fMask = u32c_menu::miim_id;
    reId.wID = 4444u;
    CHECK(state.set_menu_item_info(root, 3u, true, &reId, err, readText));
    CHECK(state.check_menu_item(root, 4444u, u32c_menu::mf_bycommand | u32c_menu::mf_checked, err) == 0u);
    CHECK(state.check_menu_item(root, sub, u32c_menu::mf_bycommand, err) == u32c_menu::mf_checked);
    ++n;

    // DeleteMenu removes submenu item and destroys its subMenu recursively
    CHECK(state.delete_menu(root, sub, u32c_menu::mf_bycommand, err));
    CHECK(!state.is_menu(sub));
    CHECK(state.destroy_menu(root, err) && !state.is_menu(root));
    CHECK(!state.destroy_menu(root, err) && err == u32c_menu::err_invalid_menu_handle);
    ++n;

    // GetSystemMenu behavior: child, missing WS_SYSMENU, create, modify, revert, window destroy
    CHECK(state.get_system_menu(10u, false, false, false, err) == 0u);
    CHECK(state.get_system_menu(10u, true, true, false, err) == 0u);
    const auto sys = state.get_system_menu(10u, true, false, false, err);
    CHECK(sys != 0u && state.is_menu(sys));
    CHECK(state.get_system_menu(10u, true, false, false, err) == sys);
    u32c_menu::MenuItemInfoW closeInfo{};
    closeInfo.cbSize = sizeof(closeInfo);
    closeInfo.fMask = u32c_menu::miim_state;
    CHECK(state.get_menu_item_info(sys, u32c_menu::sc_close, false, &closeInfo, err, writeText));
    CHECK(closeInfo.fState == u32c_menu::mfs_default);
    CHECK(state.enable_menu_item(sys, u32c_menu::sc_close, u32c_menu::mf_bycommand | u32c_menu::mf_grayed, err) == 0u);
    CHECK(state.get_system_menu(10u, true, false, true, err) == 0u && !state.is_menu(sys));
    const auto sys2 = state.get_system_menu(10u, true, false, false, err);
    CHECK(sys2 != 0u && sys2 != sys);
    CHECK(state.enable_menu_item(sys2, u32c_menu::sc_close, u32c_menu::mf_bycommand, err) == 0u);
    state.on_destroy_window(10u);
    CHECK(!state.is_menu(sys2));
    ++n;

    // Capacity cap (max_menus == 4096) and cleanup recovery
    std::vector<std::uintptr_t> flood;
    flood.reserve(u32c_menu::State::max_menus);
    for (std::size_t i = 0; i < u32c_menu::State::max_menus; ++i) {
        const auto h = state.create_popup(err);
        CHECK(h != 0u);
        flood.push_back(h);
    }
    CHECK(state.create_popup(err) == 0u && err == u32c_menu::err_not_enough_memory);
    CHECK(state.destroy_menu(flood.back(), err));
    flood.pop_back();
    const auto replacement = state.create_popup(err);
    CHECK(replacement != 0u);
    CHECK(state.destroy_menu(replacement, err));
    for (auto h : flood) CHECK(state.destroy_menu(h, err));
    CHECK(state.menus.empty());
    ++n;

    return n;
}

static unsigned test_resource_strings() {
    unsigned n = 0;
    StrBlockSpec b1{1u, 0x409u, {}};
    b1.entries[1] = u"first";
    b1.entries[2] = u"second string";
    StrBlockSpec b2{2u, 0x407u, {}}; // Fallback non-0x409 language
    b2.entries[1] = u"next block";   // id = (2-1)*16 + 1 = 17
    b2.entries[15] = u"gap before me"; // id = 31
    StrBlockSpec bMax{4096u, 0u, {}};  // Neutral lang, id = 0xffff in slot 15
    bMax.entries[15] = u"top id";

    const auto pe = build_test_pe32plus_strings({b1, b2, bMax});
    u32c_resources::StringView sv{};

    CHECK(u32c_resources::find_string_in(pe.data(), pe.size(), 1u, sv));
    CHECK(u32c_resources::to_u16string(sv) == u"first");
    CHECK(u32c_resources::find_string_in(pe.data(), pe.size(), 2u, sv));
    CHECK(u32c_resources::to_u16string(sv) == u"second string");
    CHECK(u32c_resources::find_string_in(pe.data(), pe.size(), 17u, sv));
    CHECK(u32c_resources::to_u16string(sv) == u"next block");
    CHECK(u32c_resources::find_string_in(pe.data(), pe.size(), 31u, sv));
    CHECK(u32c_resources::to_u16string(sv) == u"gap before me");
    CHECK(u32c_resources::find_string_in(pe.data(), pe.size(), 0xffffu, sv));
    CHECK(u32c_resources::to_u16string(sv) == u"top id");
    // Unpopulated slot in existing block returns empty string
    CHECK(u32c_resources::find_string_in(pe.data(), pe.size(), 18u, sv) && sv.length == 0u);
    // Missing block returns false
    CHECK(!u32c_resources::find_string_in(pe.data(), pe.size(), 300u, sv));
    CHECK(!u32c_resources::find_string_in(pe.data(), pe.size(), 0x10001u, sv));
    ++n;

    // Bounds and malformed PE rejection
    CHECK(!u32c_resources::find_string_in(nullptr, 1024, 1u, sv));
    CHECK(!u32c_resources::find_string_in(pe.data(), 32u, 1u, sv));
    CHECK(!u32c_resources::find_string_in(pe.data(), 0x80u, 1u, sv));

    auto badSig = pe;
    badSig[0] = 'X';
    CHECK(!u32c_resources::find_string_in(badSig.data(), badSig.size(), 1u, sv));

    auto badLfanew = pe;
    put_u32(badLfanew, 60, 0xffffff00u);
    CHECK(!u32c_resources::find_string_in(badLfanew.data(), badLfanew.size(), 1u, sv));

    auto badPe32 = pe;
    put_u16(badPe32, 0x80 + 24, 0x010bu); // PE32 instead of PE32+
    CHECK(!u32c_resources::find_string_in(badPe32.data(), badPe32.size(), 1u, sv));

    // Corrupt string entry length past bundle end
    auto badStrLen = pe;
    const std::size_t opt = 0x80 + 24;
    const std::size_t root = 0x200;
    CHECK(u32c_resources::find_string_in(badStrLen.data(), badStrLen.size(), 1u, sv));
    const std::size_t slot0Pos = static_cast<std::size_t>(sv.bytes - badStrLen.data()) - 4;
    put_u16(badStrLen, slot0Pos, 0x7fffu);
    CHECK(!u32c_resources::find_string_in(badStrLen.data(), badStrLen.size(), 1u, sv));

    // Corrupt SizeOfImage truncated before root
    auto badSize = pe;
    put_u32(badSize, opt + 56, static_cast<std::uint32_t>(root));
    CHECK(!u32c_resources::find_string_in(badSize.data(), badSize.size(), 1u, sv));

    // Reject too-small SizeOfOptionalHeader
    auto badOptSize = pe;
    put_u16(badOptSize, 0x80 + 20, 112u);
    CHECK(!u32c_resources::find_string_in(badOptSize.data(), badOptSize.size(), 1u, sv));

    // Handle LOAD_LIBRARY_AS_DATAFILE / LOAD_LIBRARY_AS_IMAGE_RESOURCE low-bit flags
    const auto baseAddr = reinterpret_cast<std::uintptr_t>(pe.data());
    CHECK((baseAddr & 3u) == 0u);
    CHECK(u32c_resources::find_module_string(reinterpret_cast<const void*>(baseAddr | 1u), 1u, sv));
    CHECK(u32c_resources::to_u16string(sv) == u"first");
    CHECK(u32c_resources::find_module_string(reinterpret_cast<const void*>(baseAddr | 2u), 17u, sv));
    CHECK(u32c_resources::to_u16string(sv) == u"next block");
    ++n;

    return n;
}

static unsigned test_window_placement() {
    unsigned n = 0;
    static_assert(sizeof(u32c_placement::Point) == 8, "POINT");
    static_assert(sizeof(u32c_placement::Rect) == 16, "RECT");
    static_assert(sizeof(u32c_placement::WindowPlacement) == 44, "WINDOWPLACEMENT");
    static_assert(offsetof(u32c_placement::WindowPlacement, showCmd) == 8, "showCmd");
    static_assert(offsetof(u32c_placement::WindowPlacement, rcNormalPosition) == 28, "rcNormalPosition");
    static_assert(sizeof(u32c_placement::WindowInfo) == 60, "WINDOWINFO");
    static_assert(offsetof(u32c_placement::WindowInfo, dwStyle) == 36, "dwStyle");
    static_assert(offsetof(u32c_placement::WindowInfo, dwWindowStatus) == 44, "dwWindowStatus");
    static_assert(offsetof(u32c_placement::WindowInfo, atomWindowType) == 56, "atomWindowType");
    static_assert(sizeof(u32c_placement::MsgBoxParamsA) == 80, "MSGBOXPARAMSA");
    static_assert(offsetof(u32c_placement::MsgBoxParamsA, dwStyle) == 40, "dwStyle");
    static_assert(offsetof(u32c_placement::MsgBoxParamsA, dwLanguageId) == 72, "dwLanguageId");

    // intersect_rect half-open geometry, touching edge, empty, aliasing
    u32c_placement::Rect r{};
    u32c_placement::Rect a{10, 20, 100, 80};
    u32c_placement::Rect b{50, 40, 150, 120};
    CHECK(u32c_placement::intersect_rect(r, a, b));
    CHECK(r.left == 50 && r.top == 40 && r.right == 100 && r.bottom == 80);

    u32c_placement::Rect aliased = a;
    CHECK(u32c_placement::intersect_rect(aliased, aliased, b));
    CHECK(aliased.left == 50 && aliased.top == 40 && aliased.right == 100 && aliased.bottom == 80);

    u32c_placement::Rect touch{100, 20, 200, 80};
    CHECK(!u32c_placement::intersect_rect(r, a, touch));
    CHECK(r.left == 0 && r.top == 0 && r.right == 0 && r.bottom == 0);

    u32c_placement::Rect inv{10, 20, 10, 80};
    CHECK(!u32c_placement::intersect_rect(r, inv, b));
    ++n;

    // PlacementState transitions (init sets normalRect unconditionally, even for extreme bounds)
    u32c_placement::PlacementState ps;
    ps.init(100, 120, 640, 480);
    u32c_placement::WindowPlacement wp{};
    wp.length = sizeof(wp);
    ps.fill(wp, u32c_placement::ws_visible);
    CHECK(wp.showCmd == u32c_placement::sw_shownormal);
    CHECK(wp.rcNormalPosition.left == 100 && wp.rcNormalPosition.right == 740);

    // Note rect ignored when maximized/minimized
    ps.note_rect(0, 0, 1920, 1080, u32c_placement::ws_visible | u32c_placement::ws_maximize);
    CHECK(ps.normalRect.right == 740);
    ++n;

    // apply SW_SHOWMAXIMIZED updates window bounds while preserving rcNormalPosition
    std::int32_t x = 100, y = 120, cx = 640, cy = 480;
    std::uint32_t style = u32c_placement::ws_visible;
    wp.showCmd = u32c_placement::sw_showmaximized;
    wp.flags = u32c_placement::wpf_setminposition | u32c_placement::wpf_restoretomaximized;
    wp.ptMinPosition = {12, 34};
    wp.rcNormalPosition = {20, 30, 820, 630};
    ps.apply(wp, 1920, 1080, x, y, cx, cy, style);
    CHECK(x == 0 && y == 0 && cx == 1920 && cy == 1080);
    CHECK((style & u32c_placement::ws_maximize) != 0 && (style & u32c_placement::ws_visible) != 0);
    CHECK(ps.minPos.x == 12 && ps.minPos.y == 34 && ps.normalRect.right == 820);

    // apply SW_FORCEMINIMIZE sets WS_MINIMIZE and clears WS_MAXIMIZE while keeping WS_VISIBLE
    wp.showCmd = u32c_placement::sw_forceminimize;
    ps.apply(wp, 1920, 1080, x, y, cx, cy, style);
    CHECK((style & u32c_placement::ws_minimize) != 0 &&
          (style & u32c_placement::ws_maximize) == 0 &&
          (style & u32c_placement::ws_visible) != 0);

    // apply SW_SHOWNORMAL restores rcNormalPosition and clears min/max
    wp.showCmd = u32c_placement::sw_shownormal;
    ps.apply(wp, 1920, 1080, x, y, cx, cy, style);
    CHECK(x == 20 && y == 30 && cx == 800 && cy == 600);
    CHECK((style & (u32c_placement::ws_minimize | u32c_placement::ws_maximize)) == 0);
    CHECK((style & u32c_placement::ws_visible) != 0);

    // apply SW_HIDE clears visible and clamps reversed rect dimensions to 0
    wp.showCmd = u32c_placement::sw_hide;
    wp.rcNormalPosition = {500, 400, 100, 200};
    ps.apply(wp, 1920, 1080, x, y, cx, cy, style);
    CHECK((style & u32c_placement::ws_visible) == 0 && cx == 0 && cy == 0);

    // Extreme signed 32-bit coordinates clamp safely with zero signed overflow UB
    u32c_placement::PlacementState extreme;
    extreme.init(2147483640, -2147483640, 200, -200);
    CHECK(extreme.normalRect.right == 2147483647 && extreme.normalRect.bottom == -2147483647 - 1);
    extreme.note_rect(-2147483640, 2147483640, -500, 500, u32c_placement::ws_visible);
    CHECK(extreme.normalRect.right == -2147483647 - 1 && extreme.normalRect.bottom == 2147483647);
    wp.showCmd = u32c_placement::sw_shownormal;
    wp.rcNormalPosition = {-2000000000, -2000000000, 2000000000, 2000000000};
    extreme.apply(wp, 1920, 1080, x, y, cx, cy, style);
    CHECK(x == -2000000000 && y == -2000000000 && cx == 2147483647 && cy == 2147483647);
    ++n;

    return n;
}

} // namespace

int main() {
    const unsigned m = test_menu_state();
    const unsigned r = test_resource_strings();
    const unsigned p = test_window_placement();
    std::printf("PASS: owned-routes host tests (%u menu groups, %u resource groups, %u placement/rect groups)\n",
                m, r, p);
    return 0;
}
