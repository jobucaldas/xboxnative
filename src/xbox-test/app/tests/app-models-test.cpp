// SPDX-License-Identifier: GPL-3.0-or-later
// Host-compilable unit tests for app_models.h and launch_helpers.h
#include "../app_models.h"
#include "../launch_helpers.h"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace {

struct MockGame {
    uint32_t appid = 0;
    std::string name;
    uint32_t playtime = 0;
    uint32_t lastPlayed = 0;
    int store = 0;
};

std::vector<uint8_t> make_pe_image(uint16_t machine, bool addBindSection, uint16_t optSize = 0x10) {
    const uint32_t peOff = 0x40;
    const size_t secTable = peOff + 24 + optSize;
    std::vector<uint8_t> buf(secTable + 80, 0);
    buf[0] = 'M';
    buf[1] = 'Z';
    buf[0x3c] = static_cast<uint8_t>(peOff);
    std::memcpy(buf.data() + peOff, "PE\0\0", 4);
    buf[peOff + 4] = static_cast<uint8_t>(machine & 0xff);
    buf[peOff + 5] = static_cast<uint8_t>(machine >> 8);
    buf[peOff + 6] = 2;  // 2 sections
    buf[peOff + 20] = static_cast<uint8_t>(optSize & 0xff);
    buf[peOff + 21] = static_cast<uint8_t>(optSize >> 8);
    std::memcpy(buf.data() + secTable, ".text\0\0\0", 8);
    if (addBindSection) {
        std::memcpy(buf.data() + secTable + 40, ".bind\0\0\0", 8);
    } else {
        std::memcpy(buf.data() + secTable + 40, ".rdata\0\0", 8);
    }
    return buf;
}

void test_launch_helpers_pe_and_json() {
    const uint8_t raw[6] = {0x34, 0x12, 0x78, 0x56, 0x34, 0x12};
    assert(launch_helpers::read_u16le(raw) == 0x1234);
    assert(launch_helpers::read_u32le(raw + 2) == 0x12345678u);

    assert(launch_helpers::json_escape("a\"b\\c\n\td") == "a\\\"b\\\\c  d");

    assert(launch_helpers::pe_machine_from_header(nullptr, 0) == 0);
    const auto pe32 = make_pe_image(0x014c, false);
    const auto pe64 = make_pe_image(0x8664, true);
    assert(launch_helpers::pe_machine_from_header(pe32.data(), pe32.size()) == 0x014c);
    assert(launch_helpers::pe_machine_from_header(pe64.data(), pe64.size()) == 0x8664);
    assert(!launch_helpers::pe_has_bind_section(pe32.data(), pe32.size()));
    assert(launch_helpers::pe_has_bind_section(pe64.data(), pe64.size()));

    // Truncated PE buffer and overflowing e_lfanew must return safely
    auto badPe = make_pe_image(0x8664, true);
    badPe[0x3c] = 0xff;
    badPe[0x3d] = 0xff;
    assert(launch_helpers::pe_machine_from_header(badPe.data(), badPe.size()) == 0);
    assert(!launch_helpers::pe_has_bind_section(badPe.data(), badPe.size()));
    assert(!launch_helpers::pe_has_bind_section(pe64.data(), 0x45));

    const std::string rjson = launch_helpers::launch_result_json(
        480, "a\"1", "2026-01-01T00:00:00Z", "running", false, false, 3, 5, false, false, 0, "ev", "x\ny");
    assert(rjson.find("\"attemptId\":\"a\\\"1\"") != std::string::npos);
    assert(rjson.find("\"stage\":\"loader\"") != std::string::npos);
    assert(rjson.find("\"exitCode\":null") != std::string::npos);
    assert(rjson.find("\"result\":\"x y\"") != std::string::npos);

    const std::string term = launch_helpers::launch_result_json(
        480, "a2", "2026-01-01T00:00:01Z", "completed", true, true, 5, 5, true, true, 0, "done", "ok");
    assert(term.find("\"stage\":\"guest-execution\"") != std::string::npos);
    assert(term.find("\"terminal\":true,\"ok\":true") != std::string::npos);
    assert(term.find("\"exitCode\":0") != std::string::npos);

    const std::string req = launch_helpers::launch_request_json(
        480, "att", "Space\"war", "dir\\one", "t", "C:\\g.exe", "-w", "C:\\", "A");
    assert(req.find("\"name\":\"Space\\\"war\"") != std::string::npos);
    assert(req.find("\"installDir\":\"dir\\\\one\"") != std::string::npos);

    const std::string hist = launch_helpers::launch_history_line(
        "2026-01-01T00:00:01Z", 480, "a2", "failed", false, true, 4, 5, "err\r\nline");
    assert(hist.find("result=err  line\n") != std::string::npos);

    const auto tee = launch_helpers::split_tee_lines("hello\nworldtoolong\n", 5);
    assert(tee.size() == 2 && tee[0] == "hello" && tee[1] == "world");
    assert(launch_helpers::split_tee_lines("").empty());
}

void test_launch_helpers_cloud_and_diagnostics() {
    std::string rawHash(20, '\0');
    for (int i = 0; i < 20; ++i) rawHash[static_cast<size_t>(i)] = static_cast<char>(i * 7 + 1);
    std::map<std::string, std::string> known;
    known["save1.dat"] = rawHash;
    known["bad\nkey"] = rawHash;
    known["short"] = "abc";
    const std::string formatted = launch_helpers::cloud_known_format(known);
    assert(formatted.find("bad\nkey") == std::string::npos);
    assert(formatted.find("short") == std::string::npos);
    const auto parsed = launch_helpers::cloud_known_parse(formatted + "badline\n");
    assert(parsed.size() == 1);
    assert(parsed.at("save1.dat") == rawHash);

    launch_helpers::CloudSummary down, up;
    down.ran = false;
    down.why = "offline";
    assert(launch_helpers::cloud_status_describe(false, down, up, "12:00", "", false).tone == 2);
    assert(launch_helpers::cloud_status_describe(false, down, up, "12:00", "", false).text.find("offline") != std::string::npos);

    down = {};
    down.ran = true;
    down.conflict = 1;
    const auto cview = launch_helpers::cloud_status_describe(false, down, up, "12:00", "", false);
    assert(cview.tone == 2 && cview.text.find("1 save differs") != std::string::npos);
    assert(cview.text.find("LB: use cloud") != std::string::npos);

    down = {};
    down.ran = true;
    down.downloaded = 2;
    up.ran = true;
    up.uploaded = 1;
    const auto synced = launch_helpers::cloud_status_describe(true, down, up, "14:05", "", false);
    assert(synced.tone == 1 && synced.text == "Cloud: synced 14:05 (2 down, 1 up)");

    up.ran = false;
    assert(launch_helpers::cloud_status_describe(true, down, up, "14:05", "", false).text.find("upload skipped") != std::string::npos);

    down.newer = 2;
    assert(launch_helpers::cloud_status_describe(false, down, up, "", "", false).text == "Cloud: 2 files are newer in the cloud");
    down.newer = 0;
    assert(launch_helpers::cloud_status_describe(false, down, up, "", "11 Nov", true).text == "Cloud: synced 11 Nov");
    assert(launch_helpers::cloud_status_describe(false, down, up, "", "", false).text == "Cloud: up to date");

    const auto qf = launch_helpers::launch_finish_plan("ok", false, nullptr, true, true);
    assert(qf.status == "quit" && qf.result == "guest exited after quit request: ok");
    const auto nf = launch_helpers::launch_finish_plan("done", true, nullptr, true, false);
    assert(nf.status == "completed" && nf.result == "done");

    assert(launch_helpers::watchdog_timeout_text(false, "").find("600 s") != std::string::npos);
    assert(launch_helpers::watchdog_timeout_text(true, "").find("preparing guest loader") != std::string::npos);
    assert(launch_helpers::watchdog_timeout_text(true, "present").find("last event: present") != std::string::npos);

    assert(launch_helpers::missing_target_text(true, false, "", false, false, "", "") == "install directory unknown");
    assert(launch_helpers::missing_target_text(false, true, "D:", true, false, "", "").find("D:") != std::string::npos);
    assert(launch_helpers::missing_target_text(false, false, "", false, true, "C:\\Game", "").find("C:\\Game") != std::string::npos);
    assert(launch_helpers::missing_target_text(false, false, "", false, false, "", "") == "no runnable executable found");

    assert(launch_helpers::launch_fault_text(true, "", "fail", "ev") == "fail");
    assert(launch_helpers::launch_fault_text(false, "", "", "").find("loader not entered") != std::string::npos);
}

void test_app_models_library_and_empty_states() {
    assert(app_models::known_app_name(480) == "Spacewar");
    assert(app_models::known_app_name(3405340) == "Megabonk");
    assert(app_models::known_app_name(1007) == "Steamworks SDK Redist");
    assert(app_models::known_app_name(42).empty());
    assert(app_models::display_title(480, "") == "App 480");
    assert(app_models::display_title(480, "Spacewar") == "Spacewar");
    assert(app_models::clipped_title(480, "Spacewar", 5) == "Sp\xE2\x80\xA6");

    assert(app_models::sort_button_label(app_models::kSortAlphabetical) == "Sort by Alphabetical");
    assert(app_models::sort_button_label(app_models::kSortMostPlayed) == "Sort by Most played");
    assert(app_models::sort_button_label(app_models::kSortRecentlyPlayed) == "Sort by Recently played");

    auto g1 = std::make_shared<MockGame>(MockGame{1, "zeta", 10, 100, 0});
    auto g2 = std::make_shared<MockGame>(MockGame{2, "Alpha", 50, 20, 1});
    auto g3 = std::make_shared<MockGame>(MockGame{3, "beta", 20, 200, 0});
    std::vector<std::shared_ptr<MockGame>> list{g1, g2, g3};

    app_models::sort_games(list, app_models::kSortAlphabetical);
    assert(list[0]->appid == 2 && list[1]->appid == 3 && list[2]->appid == 1);
    app_models::sort_games(list, app_models::kSortMostPlayed);
    assert(list[0]->appid == 2 && list[1]->appid == 3 && list[2]->appid == 1);
    app_models::sort_games(list, app_models::kSortRecentlyPlayed);
    assert(list[0]->appid == 3 && list[1]->appid == 1 && list[2]->appid == 2);

    const std::set<uint32_t> installed{1, 3};
    const std::set<uint32_t> favs{3};
    const auto f1 = app_models::filter_games(
        list, true, installed, 0, true, [](uint32_t id) { return id == 1 || id == 3; },
        true, favs, "BE");
    assert(f1.size() == 1 && f1[0]->appid == 3);

    const auto f2 = app_models::filter_games(
        list, false, installed, 1, false, [](uint32_t) { return true; },
        false, favs, "");
    assert(f2.size() == 1 && f2[0]->appid == 2);

    assert(app_models::store_failure_text("epic: HTTP 401") == "Session expired");
    assert(app_models::store_failure_text("timeout") == "Offline");
    assert(app_models::store_status_text(true, 0, "", "") == "Signed in");
    assert(app_models::store_status_text(false, 1, "", "") == "Connecting...");
    assert(app_models::store_status_text(false, 3, "", "Offline") == "Offline");

    assert(app_models::store_sidebar_count(true, true, 4, 0, 12) == 12);
    assert(app_models::store_sidebar_count(true, false, 1, 0, 0) == -2);
    assert(app_models::store_sidebar_count(false, false, 0, 1, 0) == -2);
    assert(app_models::store_sidebar_count(false, true, 0, 2, -5) == 0);

    assert(app_models::library_loading(true, false, 0, 5, 4, 1));
    assert(!app_models::library_loading(false, true, 0, 5, 1, 0));
    assert(app_models::library_count_label(true, false, 0, 10, 10, 10, false, false, 0, false).empty());
    assert(app_models::library_count_label(false, true, 3, 10, 10, 10, false, false, 0, false) == "3 installed of 10 games");
    assert(app_models::library_count_label(false, false, 15, 10, 15, 10, false, false, 0, false) == "15 games");
    assert(app_models::library_count_label(false, false, 2, 10, 5, 10, false, false, 0, true) == "2 of 10 games");
    assert(app_models::library_count_label(false, false, 2, 10, 15, 10, true, false, 5, true) == "2 of 5 games");

    const auto empEpicOff = app_models::library_empty_state(
        0, false, false, true, false, "Epic", false, 0, false, 3, "Offline");
    assert(empEpicOff.title == "Epic is offline" && empEpicOff.action == app_models::EmptyAction::retry);
    assert(empEpicOff.actionLabel == "RETRY");

    const auto empSteamSign = app_models::library_empty_state(
        0, false, false, true, true, "Steam", false, 4, false, 0, "");
    assert(empSteamSign.title == "No Steam account");
    assert(empSteamSign.action == app_models::EmptyAction::sign_in);
    assert(empSteamSign.detail == "Press A to sign in");
}

void test_app_models_storage_and_views() {
    storage_roots::Choice internal;
    internal.name = "Internal";
    internal.root = "";
    internal.space.ok = true;
    internal.space.total = 1000ULL * 1024ULL * 1024ULL;
    internal.space.freeTotal = 250ULL * 1024ULL * 1024ULL;

    storage_roots::Choice usb;
    usb.name = "Expansion (D:)";
    usb.root = "D:\\Games";
    usb.space.ok = false;
    usb.space.freeTotal = 128ULL * 1024ULL * 1024ULL;

    const std::vector<storage_roots::Choice> roots{internal, usb};
    const auto dv0 = app_models::build_storage_drive_view(internal, true, false);
    assert(dv0.usedPct == 75 && dv0.installTarget && !dv0.focused);
    assert(dv0.detail.find("75% used of") == 0);
    const auto dv1 = app_models::build_storage_drive_view(usb, false, true);
    assert(dv1.usedPct == -1 && !dv1.installTarget && dv1.focused);
    assert(dv1.detail.find("free ") == 0);

    assert(app_models::options_sheet_subtitle(false, 0, "", roots) == "Not installed");
    assert(app_models::options_sheet_subtitle(true, 1024ULL * 1024ULL, "D:\\Games", roots).find("Expansion (D:)") != std::string::npos);
    assert(app_models::storage_sheet_subtitle(1024ULL * 1024ULL, 1, roots).find("Expansion (D:)") != std::string::npos);

    const std::vector<app_models::MoveTarget> moves{{1, "Expansion (D:)", "Not enough space"}};
    const auto stSheet = app_models::build_storage_action_sheet(moves);
    assert(stSheet.labels.size() == 3 && stSheet.labels[0] == "Move to Expansion (D:)");
    assert(stSheet.reasons[0] == "Not enough space" && stSheet.dstIndices[0] == 1);
    assert(stSheet.defaultSel == 2 && stSheet.kinds[2] == app_models::kOptCancel);

    const auto optInst = app_models::build_game_options_sheet(true, true, moves);
    assert(optInst.labels.size() == 5 && optInst.labels[0] == "Remove from favorites");
    assert(optInst.kinds[2] == app_models::kOptCloud && optInst.kinds[3] == app_models::kOptDelete);
    assert(optInst.defaultSel == 4 && optInst.kinds[4] == app_models::kOptCancel);

    const auto optUninst = app_models::build_game_options_sheet(false, false, {});
    assert(optUninst.labels.size() == 3 && optUninst.labels[0] == "Add to favorites");
    assert(optUninst.kinds[1] == app_models::kOptLocation && optUninst.defaultSel == 2);

    const auto delShared = app_models::build_delete_sheet_text(480, "Spacewar", game_library::DeleteKind::shared, 0);
    assert(delShared.title == "Delete Spacewar?" && delShared.body.find("shared") != std::string::npos);
    const auto delBytes = app_models::build_delete_sheet_text(480, "", game_library::DeleteKind::folder, 2048ULL * 1024ULL);
    assert(delBytes.title == "Delete App 480?" && delBytes.body.find("Frees ") == 0);

    const auto stFail = app_models::build_startup_view("Network down", "ignore", false, "hint", "");
    assert(stFail.failed && stFail.status == "Network down" && stFail.persona == "Not signed in");
    const auto stBusy = app_models::build_startup_view("", "Syncing", false, "Restoring", "Player1");
    assert(!stBusy.failed && stBusy.status == "Restoring" && stBusy.persona == "Player1");

    const auto sgOther = app_models::build_signin_view(true, "GOG", "Code ready", "ABCD", "Use phone", 0.0, 10.0, false, "", 0.0);
    assert(sgOther.title == "Sign in to GOG" && sgOther.timer == "Waiting for your phone");
    const auto sgSteam = app_models::build_signin_view(false, "Steam", "", "", "", 0.0, 10.0, true, "idle", 0.0);
    assert(sgSteam.status.find("Scanned") == 0);

    assert(app_models::build_logout_sheet(true, "", false).title == "Log out of Steam?");
    const auto loAmz = app_models::build_logout_sheet(false, "Amazon", true);
    assert(loAmz.title == "Log out of Amazon?" && !loAmz.note.empty());

    const auto rows = app_models::build_accounts_rows({"XboxOne"}, true, "Gamer");
    assert(rows.size() == 2 && rows[0].source == "Xbox" && rows[1].isSteam && rows[1].name == "Gamer");

    const auto id1 = app_models::build_sidebar_identity("ConsoleUser", "SteamUser");
    assert(id1.persona == "ConsoleUser" && id1.source == "Xbox");
    const auto id2 = app_models::build_sidebar_identity("", "SteamUser");
    assert(id2.persona == "SteamUser" && id2.source == "Steam");
    assert(app_models::build_sidebar_identity("", "").persona.empty());

    assert(app_models::download_progress(0, 0) == 0.0f);
    assert(app_models::download_progress(500, 100) == 1.0f);
    assert(app_models::format_mb_per_sec(5.0 * 1048576.0) == "5.0 MB/s");
    assert(app_models::format_queue_active_status(1, 0.5, 2.0 * 1048576.0, "").find("50%") != std::string::npos);
    assert(app_models::format_queue_active_status(3, 0.0, 0.0, "Error") == "Error");
    assert(app_models::format_launch_banner_status(3, 4.0).find("Starting the game") == 0);
    assert(app_models::build_guest_crash_message("real client prerequisite item 36", true).find("genuine Steam client") != std::string::npos);

    assert(app_models::detail_subtitle(480, true, "Valve", "Action", "D3D11", true) == "Valve  \xC2\xB7  Action  \xC2\xB7  D3D11");
    assert(app_models::detail_playtime(0) == "Not played yet");
    assert(app_models::detail_install_status(false, false, 0.0, false, true, false, true).broken);
    assert(app_models::detail_size_text(false, 0, false, 0, 0, true, 1, true, 2, 0, "4.2 GB") == "4.2 GB");
    assert(app_models::detail_location(true, "D:\\Games", roots) == "Expansion (D:)");
    assert(app_models::detail_cloud_text(true, 0, "") == "Checking...");
    assert(app_models::detail_cloud_sheet(2, "LB: use cloud").conflict);
    assert(app_models::detail_note_text("line1\nline2", false, false, false, 0, 0.0, false, false, 0, false, 0, false, 0, "") == "line1 line2");
    assert(app_models::detail_note_text("", true, true, false, 0, 0.0, false, false, 0, false, 0, false, 0, "").find("reinstall") != std::string::npos);
    const auto sd = app_models::build_store_detail_text("Epic", "Remedy");
    assert(sd.subtitle == "Epic  \xC2\xB7  Remedy" && sd.about.find("Owned on Epic") == 0);
}

}  // namespace

int main() {
    test_launch_helpers_pe_and_json();
    test_launch_helpers_cloud_and_diagnostics();
    test_app_models_library_and_empty_states();
    test_app_models_storage_and_views();
    std::puts("APP-MODELS PASS: app_models and launch_helpers");
    return 0;
}
