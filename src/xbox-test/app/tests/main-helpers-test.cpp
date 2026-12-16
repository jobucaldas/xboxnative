// SPDX-License-Identifier: GPL-3.0-or-later
// Native unit tests for the pure helpers extracted from main.cpp:
// steam_cm_frame.h, ui_pad_repeat.h, and app_helpers.h
#include "../app_helpers.h"
#include "../steam_cm_frame.h"
#include "../ui_pad_repeat.h"

#include <cassert>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

// Mirror main.cpp's global 2-argument cm_flatten wrapper overload next to the template
static void cm_flatten(const std::string& frame, std::vector<std::string>& out) {
    ::cm_flatten(frame, out, [](const std::string& in, std::string& raw, size_t) {
        raw = in;
        return true;
    });
}

namespace {

// Encodes a raw string as unpadded base64url
std::string b64url_encode(const std::string& in) {
    static const char* kTbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        uint32_t v = (static_cast<uint8_t>(in[i]) << 16) |
                     (static_cast<uint8_t>(in[i + 1]) << 8) |
                     static_cast<uint8_t>(in[i + 2]);
        out += kTbl[v >> 18];
        out += kTbl[(v >> 12) & 63];
        out += kTbl[(v >> 6) & 63];
        out += kTbl[v & 63];
    }
    if (i + 1 == in.size()) {
        uint32_t v = static_cast<uint8_t>(in[i]) << 16;
        out += kTbl[v >> 18];
        out += kTbl[(v >> 12) & 63];
    } else if (i + 2 == in.size()) {
        uint32_t v = (static_cast<uint8_t>(in[i]) << 16) |
                     (static_cast<uint8_t>(in[i + 1]) << 8);
        out += kTbl[v >> 18];
        out += kTbl[(v >> 12) & 63];
        out += kTbl[(v >> 6) & 63];
    }
    return out;
}

std::string make_multi_payload(const std::vector<std::string>& frames) {
    std::string raw;
    for (const auto& f : frames) {
        put_u32le(raw, static_cast<uint32_t>(f.size()));
        raw += f;
    }
    return raw;
}

std::string make_multi_frame(const std::string& payload, uint64_t unzippedSize) {
    std::string body;
    if (unzippedSize) pb_u(body, 1, unzippedSize);
    pb_s(body, 2, payload);
    return cm_build_frame(EMSG_Multi, "hdr", body);
}

void test_u32le_and_cm_roundtrip() {
    std::string buf;
    put_u32le(buf, 0u);
    put_u32le(buf, 0x12345678u);
    put_u32le(buf, 0xFFFFFFFFu);
    assert(buf.size() == 12);
    assert(get_u32le(buf, 0) == 0u);
    assert(get_u32le(buf, 4) == 0x12345678u);
    assert(get_u32le(buf, 8) == 0xFFFFFFFFu);
    // Out-of-bounds offset safely returns 0 without UB
    assert(get_u32le(buf, 9) == 0u);
    assert(get_u32le(buf, 100) == 0u);

    const std::string frame = cm_build_frame(EMSG_ClientLogon, "hdr-bytes", "body-payload");
    assert(frame.size() == 8 + 9 + 12);
    assert(get_u32le(frame, 0) == (EMSG_ClientLogon | PB_PROTOMASK));
    assert(get_u32le(frame, 4) == 9u);

    CmHeader h;
    assert(cm_parse_frame(frame, h));
    assert(h.isProto);
    assert(h.emsg == EMSG_ClientLogon);
    assert(h.headerBytes == "hdr-bytes");
    assert(h.bodyBytes == "body-payload");

    // Empty header and body roundtrip
    const std::string emptyFrame = cm_build_frame(EMSG_ClientLogOnResponse, "", "");
    CmHeader eh;
    assert(cm_parse_frame(emptyFrame, eh));
    assert(eh.isProto && eh.emsg == EMSG_ClientLogOnResponse);
    assert(eh.headerBytes.empty() && eh.bodyBytes.empty());
}

void test_cm_parse_errors() {
    CmHeader h;
    // Truncated header (< 8 bytes)
    assert(!cm_parse_frame("", h));
    assert(!cm_parse_frame("1234567", h));

    // Non-protobuf frame (missing PB_PROTOMASK bit)
    std::string nonProto;
    put_u32le(nonProto, EMSG_ClientLogon);
    put_u32le(nonProto, 0u);
    assert(!cm_parse_frame(nonProto, h));
    assert(!h.isProto && h.emsg == EMSG_ClientLogon);

    // Declared header length exceeds frame bytes
    std::string badLen;
    put_u32le(badLen, EMSG_ClientLogon | PB_PROTOMASK);
    put_u32le(badLen, 10u);
    badLen += "abc";
    assert(!cm_parse_frame(badLen, h));

    // Extreme header length must not overflow size addition
    std::string hugeLen;
    put_u32le(hugeLen, EMSG_ClientLogon | PB_PROTOMASK);
    put_u32le(hugeLen, 0xFFFFFFFFu);
    hugeLen += "body";
    assert(!cm_parse_frame(hugeLen, h));
}

void test_cm_flatten_multi() {
    auto noGunzip = [](const std::string&, std::string&, size_t) { return false; };

    // Non-Multi frame passes through untouched
    {
        const std::string f = cm_build_frame(766, "h", "b");
        std::vector<std::string> out;
        cm_flatten(f, out, noGunzip);
        assert(out.size() == 1 && out[0] == f);
    }

    // Unparseable frame is preserved as a single item (filtered by caller)
    {
        std::vector<std::string> out;
        cm_flatten("short", out, noGunzip);
        assert(out.size() == 1 && out[0] == "short");
    }

    // Uncompressed Multi packet containing two child frames
    {
        const std::string a = cm_build_frame(100, "ha", "ba");
        const std::string b = cm_build_frame(200, "", "bb");
        const std::string multi = make_multi_frame(make_multi_payload({a, b}), 0);
        std::vector<std::string> out;
        cm_flatten(multi, out, noGunzip);
        assert(out.size() == 2 && out[0] == a && out[1] == b);
    }

    // Compressed Multi packet with fake gunzip (prefix XOR 0x5A) and nested Multi
    {
        auto fakeZip = [](const std::string& raw) {
            std::string z = raw;
            for (char& c : z) c = static_cast<char>(c ^ 0x5A);
            return z;
        };
        auto fakeGunzip = [](const std::string& in, std::string& out, size_t hint) {
            if (hint == 0) return false;
            out = in;
            for (char& c : out) c = static_cast<char>(c ^ 0x5A);
            return out.size() == hint;
        };

        const std::string f1 = cm_build_frame(101, "h1", "p1");
        const std::string f2 = cm_build_frame(102, "h2", "p2");
        const std::string f3 = cm_build_frame(103, "h3", "p3");

        const std::string innerRaw = make_multi_payload({f2, f3});
        const std::string innerMulti = make_multi_frame(fakeZip(innerRaw), innerRaw.size());

        const std::string outerRaw = make_multi_payload({f1, innerMulti});
        const std::string outerMulti = make_multi_frame(fakeZip(outerRaw), outerRaw.size());

        std::vector<std::string> out;
        cm_flatten(outerMulti, out, fakeGunzip);
        assert(out.size() == 3 && out[0] == f1 && out[1] == f2 && out[2] == f3);

        // Gunzip failure drops the Multi cleanly
        std::vector<std::string> failedOut;
        cm_flatten(outerMulti, failedOut, noGunzip);
        assert(failedOut.empty());
    }

    // Multi missing payload field (2) returns empty without crash
    {
        std::string emptyBody;
        pb_u(emptyBody, 1, 16);
        const std::string missingBodyMulti = cm_build_frame(EMSG_Multi, "", emptyBody);
        std::vector<std::string> out;
        cm_flatten(missingBodyMulti, out, noGunzip);
        assert(out.empty());
    }

    // Depth limit > 4: depths 0..4 expand; depth 5 stops and emits the depth-5 Multi frame
    {
        const std::string leaf = cm_build_frame(999, "lh", "lb");
        std::string nested = leaf;
        // Wrap 6 times so outer is depth 0 and innermost Multi sits at depth 5
        for (int i = 0; i < 6; ++i) {
            nested = make_multi_frame(make_multi_payload({nested}), 0);
        }
        std::vector<std::string> out;
        cm_flatten(nested, out, noGunzip);
        assert(out.size() == 1);
        CmHeader h;
        assert(cm_parse_frame(out[0], h));
        assert(h.emsg == EMSG_Multi);   // stopped at depth > 4 instead of expanding to leaf 999
    }

    // Malformed length bounds inside Multi payload (truncated, huge length, trailing < 4 bytes)
    {
        const std::string good = cm_build_frame(501, "", "ok");
        std::string raw = make_multi_payload({good});
        put_u32le(raw, 0xFFFFFFFFu);   // huge length exceeding remaining bytes
        raw += "tail";
        const std::string bad1 = make_multi_frame(raw, 0);
        std::vector<std::string> out1;
        cm_flatten(bad1, out1, noGunzip);
        assert(out1.size() == 1 && out1[0] == good);

        // Trailing < 4 bytes after a valid entry
        std::string raw2 = make_multi_payload({good});
        raw2 += "xy";
        const std::string bad2 = make_multi_frame(raw2, 0);
        std::vector<std::string> out2;
        cm_flatten(bad2, out2, noGunzip);
        assert(out2.size() == 1 && out2[0] == good);

        // Zero-length entry makes progress without infinite loop
        std::string raw3;
        put_u32le(raw3, 0u);
        raw3 += make_multi_payload({good});
        const std::string bad3 = make_multi_frame(raw3, 0);
        std::vector<std::string> out3;
        cm_flatten(bad3, out3, noGunzip);
        assert(out3.size() == 2 && out3[0].empty() && out3[1] == good);
    }

    // Overload compatibility with main.cpp's 2-arg cm_flatten wrapper
    {
        const std::string f = cm_build_frame(777, "", "ok");
        const std::string multi = make_multi_frame(make_multi_payload({f}), 0);
        std::vector<std::string> out;
        cm_flatten(multi, out);
        assert(out.size() == 1 && out[0] == f);
    }
}

void test_ui_pad_repeat() {
    using ui_pad::has;
    const ui_pad::NavMasks masks{0x40u, 0x80u, 0x100u, 0x200u};
    constexpr uint32_t kBtnA = 0x4u;
    constexpr uint32_t kBtnB = 0x8u;

    // Button mask membership helper
    assert(has(masks.left | kBtnA, masks.left));
    assert(has(masks.left | kBtnA, kBtnA));
    assert(has(masks.all(), masks.right));
    assert(!has(masks.left, kBtnA));
    assert(!has(0u, masks.up));

    // Non-nav button edges never auto-repeat
    {
        ui_pad::Repeat pad;
        assert(pad.step(1.0, kBtnA, 0.0, 0.0, true, masks) == kBtnA);
        assert(pad.step(1.5, kBtnA, 0.0, 0.0, true, masks) == 0u);
        assert(pad.step(2.5, kBtnA, 0.0, 0.0, true, masks) == 0u);
        assert(pad.step(2.6, 0u, 0.0, 0.0, true, masks) == 0u);
        assert(pad.step(2.7, kBtnA, 0.0, 0.0, true, masks) == kBtnA);
    }

    // Initial delay (> 0.4s) and repeat cadence (> 0.12s), strict inequalities
    {
        ui_pad::Repeat pad;
        assert(pad.step(0.0, masks.down, 0.0, 0.0, true, masks) == masks.down);
        // At exact 0.4s delta, strict '>' does not fire
        assert(pad.step(0.4, masks.down, 0.0, 0.0, true, masks) == 0u);
        // Past 0.4s: first repeat fires
        assert(pad.step(0.41, masks.down, 0.0, 0.0, true, masks) == masks.down);
        // Within <= 0.12s since lastRep (0.41), does not fire
        assert(pad.step(0.52, masks.down, 0.0, 0.0, true, masks) == 0u);
        // Past 0.12s: second repeat fires
        assert(pad.step(0.54, masks.down, 0.0, 0.0, true, masks) == masks.down);
        // Unrelated non-nav button press/release does NOT reset hold timer
        assert(pad.step(0.55, masks.down | kBtnA, 0.0, 0.0, true, masks) == kBtnA);
        assert(pad.step(0.67, masks.down, 0.0, 0.0, true, masks) == masks.down);
    }
    {
        // Exact 0.12s delta from lastRep with heldSince past kRepeatDelaySec fails strict '>'
        ui_pad::Repeat pad;
        assert(pad.step(0.0, masks.up, 0.0, 0.0, true, masks) == masks.up);
        pad.heldSince = -1.0;
        pad.lastRep = 0.0;
        assert(pad.step(0.12, masks.up, 0.0, 0.0, true, masks) == 0u);
        assert(pad.step(0.125, masks.up, 0.0, 0.0, true, masks) == masks.up);
    }

    // Direction change resets hold timer; release clears held state
    {
        ui_pad::Repeat pad;
        assert(pad.step(1.0, masks.down, 0.0, 0.0, true, masks) == masks.down);
        assert(pad.step(1.45, masks.down, 0.0, 0.0, true, masks) == masks.down);
        // Switch direction: fires rising edge for Up, resets hold timer to 1.50
        assert(pad.step(1.50, masks.up, 0.0, 0.0, true, masks) == masks.up);
        assert(pad.heldSince == 1.50 && pad.lastRep == 1.50);
        // At 1.70 (only 0.20s since direction change), must NOT repeat yet
        assert(pad.step(1.70, masks.up, 0.0, 0.0, true, masks) == 0u);
        assert(pad.step(1.91, masks.up, 0.0, 0.0, true, masks) == masks.up);
        // Release resets held to 0; pressing Up again starts fresh
        assert(pad.step(2.0, 0u, 0.0, 0.0, true, masks) == 0u);
        assert(pad.held == 0u && pad.prev == 0u);
        assert(pad.step(2.05, masks.up, 0.0, 0.0, true, masks) == masks.up);
    }

    // Adding a second direction changes `nav` and resets hold timer too
    {
        ui_pad::Repeat pad;
        assert(pad.step(1.0, masks.down, 0.0, 0.0, true, masks) == masks.down);
        assert(pad.step(1.3, masks.down | masks.right, 0.0, 0.0, true, masks) == masks.right);
        assert(pad.held == (masks.down | masks.right) && pad.heldSince == 1.3);
        assert(pad.step(1.5, masks.down | masks.right, 0.0, 0.0, true, masks) == 0u);
        assert(pad.step(1.75, masks.down | masks.right, 0.0, 0.0, true, masks) == (masks.down | masks.right));
    }

    // Stick threshold (> 0.6 / < -0.6), stickEdge[4], and D-pad + stick ORing
    {
        ui_pad::Repeat pad;
        // Exact boundary 0.6 does not trigger
        assert(pad.step(1.0, 0u, 0.6, -0.6, true, masks) == 0u);
        assert(!pad.stickEdge[0] && !pad.stickEdge[1] && !pad.stickEdge[2] && !pad.stickEdge[3]);
        // NaN does not trigger
        const double nan = std::numeric_limits<double>::quiet_NaN();
        assert(pad.step(1.1, 0u, nan, nan, true, masks) == 0u);

        // Push stick right (> 0.6) and up (> 0.6)
        const uint32_t e1 = pad.step(2.0, 0u, 0.65, 0.7, true, masks);
        assert(e1 == (masks.right | masks.up));
        assert(pad.stickEdge[0] && !pad.stickEdge[1] && !pad.stickEdge[2] && pad.stickEdge[3]);

        // Stay deflected: stickEdge clears and no button edge until repeat
        assert(pad.step(2.1, 0u, 0.9, 0.9, true, masks) == 0u);
        assert(!pad.stickEdge[0] && !pad.stickEdge[3]);
        assert(pad.step(2.41, 0u, 0.9, 0.9, true, masks) == (masks.right | masks.up));

        // Disconnecting clears held/prev and ignores non-zero inputs
        assert(pad.step(3.0, kBtnB | masks.left, -0.9, -0.9, false, masks) == 0u);
        assert(pad.prev == 0u && pad.held == 0u && pad.prevStick == 0u);
        assert(!pad.stickEdge[1] && !pad.stickEdge[2]);

        // Reconnect with stick left (< -0.6) + DPadLeft held simultaneously: one edge, held continuously
        assert(pad.step(3.1, masks.left, -0.8, 0.0, true, masks) == masks.left);
        assert(pad.stickEdge[2]);
        assert(pad.step(3.3, 0u, -0.8, 0.0, true, masks) == 0u);
        assert(pad.step(3.55, 0u, -0.8, 0.0, true, masks) == masks.left);
    }
}

void test_app_helpers() {
    // UTF-8 safe clipping
    assert(app_helpers::clip("Hades", 10) == "Hades");
    assert(app_helpers::clip("Hades", 5) == "Hades");
    assert(app_helpers::clip("Hello World", 8) == "Hello\xE2\x80\xA6");
    // 2-byte UTF-8 sequence (0xC3 0xA9) starting at byte 4: cut at 5 lands on 0xA9 -> backs up to 4
    const std::string utf = "Cafe\xC3\xA9XYZ";
    assert(app_helpers::clip(utf, 8) == "Cafe\xE2\x80\xA6");
    assert(app_helpers::clip("abcdef", 2) == "\xE2\x80\xA6");

    // Base64 / base64url decoding (standard '+', '/', padding '=', url '-','_', junk ignored)
    assert(app_helpers::unb64url("SGVsbG8=") == "Hello");
    assert(app_helpers::unb64url("+/8=") == std::string("\xFB\xFF", 2));
    assert(app_helpers::unb64url("-_8") == std::string("\xFB\xFF", 2));
    assert(app_helpers::unb64url("?SGVsbG8!") == "Hello");

    // JWT sub extraction
    const std::string sub = std::string("7656119") + "8000000001";
    const std::string payload = std::string(R"({"iss":"steam","sub":")") + sub + R"(","aud":["client"]})";
    const std::string jwt = b64url_encode(R"({"alg":"EdDSA"})") + "." + b64url_encode(payload) + ".sig";
    assert(app_helpers::jwt_sub(jwt) == sub);
    assert(app_helpers::jwt_sub("nodots").empty());
    assert(app_helpers::jwt_sub("only.one").empty());
    assert(app_helpers::jwt_sub("a." + b64url_encode(R"({"iss":"steam"})") + ".c").empty());
    assert(app_helpers::jwt_sub("a." + b64url_encode(R"({"sub":"unclosed)") + ".c").empty());

    // Cover/image fit dimensions
    uint32_t w = 0, h = 0;
    assert(app_helpers::fit_dimensions(600, 900, 260, 390, w, h) && w == 260 && h == 390);
    assert(app_helpers::fit_dimensions(1920, 1080, 260, 390, w, h) && w == 260 && h == 146);
    assert(app_helpers::fit_dimensions(1, 10000, 260, 390, w, h) && w == 1 && h == 390);
    assert(!app_helpers::fit_dimensions(0, 100, 260, 390, w, h));
    assert(!app_helpers::fit_dimensions(100, 0, 260, 390, w, h));
    assert(!app_helpers::fit_dimensions(100, 100, 0, 390, w, h));
    assert(!app_helpers::fit_dimensions(100, 100, 260, -1, w, h));

    // Refresh countdown formatting
    assert(app_helpers::format_refresh_countdown(270.0) == "The code refreshes in 4:30");
    assert(app_helpers::format_refresh_countdown(65.9) == "The code refreshes in 1:05");
    assert(app_helpers::format_refresh_countdown(-3.0) == "The code refreshes in 0:00");

    // Relative path sanitization for mkdirs.txt
    std::string out;
    assert(app_helpers::sanitize_rel_path("   \t \r", out) == app_helpers::RelPathStatus::empty);
    assert(app_helpers::sanitize_rel_path("  saves/slot1/data \r", out) == app_helpers::RelPathStatus::ok &&
           out == "saves\\slot1\\data");
    assert(app_helpers::sanitize_rel_path("/abs/path", out) == app_helpers::RelPathStatus::rejected);
    assert(app_helpers::sanitize_rel_path("C:\\windows", out) == app_helpers::RelPathStatus::rejected);
    assert(app_helpers::sanitize_rel_path("a/../b", out) == app_helpers::RelPathStatus::rejected);
    assert(app_helpers::sanitize_rel_path("bad*name", out) == app_helpers::RelPathStatus::rejected);
    assert(app_helpers::sanitize_rel_path("bad\x07name", out) == app_helpers::RelPathStatus::rejected);
    assert(app_helpers::sanitize_rel_path(std::string(241, 'a'), out) == app_helpers::RelPathStatus::rejected);
}

void test_app_helpers_config_and_qr() {
    std::string refresh, access;
    const std::string longRefresh(25, 'r');
    assert(app_helpers::parse_token_pair(longRefresh + "\naccess123\r\n", refresh, access));
    assert(refresh == longRefresh && access == "access123");
    assert(app_helpers::parse_token_pair(longRefresh, refresh, access));
    assert(refresh == longRefresh && access.empty());
    assert(!app_helpers::parse_token_pair("short\naccess", refresh, access));

    const auto ids = app_helpers::parse_autodownload_ids("480, 1007\n# 3405340\t999\r\n");
    assert(ids.size() == 4);
    assert(ids[0] == 480 && ids[1] == 1007 && ids[2] == 3405340 && ids[3] == 999);
    assert(app_helpers::parse_autodownload_ids("none here").empty());

    const std::string longShortCmd(41, 'x');
    const std::string longAuthCmd = "authcode " + std::string(200, 'a');
    const std::string tooLongAuthCmd = "authcode " + std::string(2040, 'a');
    const auto cmds = app_helpers::parse_cmd_lines(
        "  \r\n  press \n" + longShortCmd + "\n" + longAuthCmd + "\n" + tooLongAuthCmd + "\n  back\t\n");
    assert(cmds.size() == 3);
    assert(cmds[0] == "press" && cmds[1] == longAuthCmd && cmds[2] == "back");
    assert(app_helpers::parse_cmd_lines("a\nb\nc\n", 2).size() == 2);

    assert(app_helpers::fallback_scan_code('1') == 0x02);
    assert(app_helpers::fallback_scan_code('0') == 0x0B);
    assert(app_helpers::fallback_scan_code('Q') == 0x10);
    assert(app_helpers::fallback_scan_code('A') == 0x1E);
    assert(app_helpers::fallback_scan_code('Z') == 0x2C);
    assert(app_helpers::fallback_scan_code(0x1B) == 0x01);  // VK_ESCAPE
    assert(app_helpers::fallback_scan_code(0x26) == 0xE048);  // VK_UP
    assert(app_helpers::fallback_scan_code(0x79) == 0x44);  // VK_F10
    assert(app_helpers::fallback_scan_code(0xFE) == 0);

    assert(app_helpers::parse_deep_draw_shader_limit("") == 0);
    assert(app_helpers::parse_deep_draw_shader_limit("shaderdump=abc") == 0);
    assert(app_helpers::parse_deep_draw_shader_limit("trace shaderdump=12") == 12);
    assert(app_helpers::parse_deep_draw_shader_limit("shaderdump=999") == 32);

    assert(!app_helpers::parse_overlay_fps(""));
    assert(app_helpers::parse_overlay_fps("fps=1\n"));
    assert(app_helpers::parse_resize_elide_enabled(""));
    assert(app_helpers::parse_resize_elide_enabled("on"));
    assert(!app_helpers::parse_resize_elide_enabled("mode=off"));

    const auto sw = app_helpers::parse_swapchain_overrides("buffers=4 nomodeswitch sequential stretch");
    assert(sw.hasBuffers && sw.buffers == 4 && sw.noModeSwitch && sw.sequential && sw.stretch);
    const auto swEmpty = app_helpers::parse_swapchain_overrides("");
    assert(!swEmpty.hasBuffers && !swEmpty.noModeSwitch && !swEmpty.sequential && !swEmpty.stretch);

    struct TestQrRun { uint8_t y, x, w; };
    const int grid[3][4] = {
        {1, 1, 0, 1},
        {0, 0, 0, 0},
        {1, 1, 1, 1},
    };
    TestQrRun runs[4]{};
    const int count = app_helpers::encode_qr_runs(
        4, [&](int x, int y) { return y < 3 && grid[y][x] != 0; }, runs, 4);
    assert(count == 3);
    assert(runs[0].y == 0 && runs[0].x == 0 && runs[0].w == 2);
    assert(runs[1].y == 0 && runs[1].x == 3 && runs[1].w == 1);
    assert(runs[2].y == 2 && runs[2].x == 0 && runs[2].w == 4);
    assert(app_helpers::encode_qr_runs(4, [&](int x, int y) { return y < 3 && grid[y][x] != 0; }, runs, 2) == 2);
    assert(app_helpers::encode_qr_runs(256, [&](int, int) { return true; }, runs, 4) == 0);
}

}  // namespace

int main() {
    test_u32le_and_cm_roundtrip();
    test_cm_parse_errors();
    test_cm_flatten_multi();
    test_ui_pad_repeat();
    test_app_helpers();
    test_app_helpers_config_and_qr();
    std::puts("MAIN-HELPERS PASS: steam_cm_frame, ui_pad_repeat, and app_helpers");
    return 0;
}
