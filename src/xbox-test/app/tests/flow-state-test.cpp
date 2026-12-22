// SPDX-License-Identifier: GPL-3.0-or-later
// Native unit tests for cmd_parse.h, account_flow.h, overlay_menu.h,
// action_state.h, screen_input.h, list_nav::ease_scroll and Steam offline
// library/launch/cloud/playtime state transitions
#include "../account_flow.h"
#include "../action_state.h"
#include "../app_models.h"
#include "../cmd_parse.h"
#include "../detail_view.h"
#include "../game_library.h"
#include "../launch_helpers.h"
#include "../launch_status.h"
#include "../list_nav.h"
#include "../overlay_menu.h"
#include "../playtime.h"
#include "../screen_input.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace {

struct MockGame {
    uint32_t appid = 0;
    std::string name;
    uint32_t playtime = 0;
    uint64_t lastPlayed = 0;
    int store = 0;
};

void test_cmd_parse() {
    assert(!cmd_parse::accept_cmd_screen(1, 1, true));
    assert(cmd_parse::accept_cmd_screen(1, 1, false));
    assert(cmd_parse::accept_cmd_screen(3, 1, true));

    assert(cmd_parse::redact_for_log("press") == "press");
    assert(cmd_parse::redact_for_log("authcode epic secret-token-123") == "authcode epic <redacted>");
    assert(cmd_parse::redact_for_log("authcode gog") == "authcode gog <redacted>");

    assert(cmd_parse::valid_gpadseq_name("walk_left"));
    assert(!cmd_parse::valid_gpadseq_name(""));
    assert(!cmd_parse::valid_gpadseq_name("../escape"));
    assert(!cmd_parse::valid_gpadseq_name("a/b"));
    assert(!cmd_parse::valid_gpadseq_name("a\\b"));
    assert(!cmd_parse::valid_gpadseq_name("combo.txt"));

    auto openCmd = cmd_parse::parse_command("open 480");
    assert(openCmd.kind == cmd_parse::Kind::open && openCmd.appid == 480u);
    auto sleepCmd = cmd_parse::parse_command("sleep 9999");
    assert(sleepCmd.kind == cmd_parse::Kind::sleep && sleepCmd.sleepSec == 600.0);
    auto authCmd = cmd_parse::parse_command("authcode epic abc");
    assert(authCmd.kind == cmd_parse::Kind::authcode && authCmd.arg == "epic abc");
    assert(cmd_parse::parse_command("gdead").kind == cmd_parse::Kind::gdead);
    assert(cmd_parse::parse_command("galive").kind == cmd_parse::Kind::galive);
    assert(cmd_parse::parse_command("gmenu").arg == "toggle");
    assert(cmd_parse::parse_command("gquit").arg == "quit");
    assert(cmd_parse::parse_command("gforce").arg == "force");
    assert(cmd_parse::parse_command("gfps").arg == "fps");
    auto tabCmd = cmd_parse::parse_command("gtab 2");
    assert(tabCmd.kind == cmd_parse::Kind::gtab && tabCmd.tab == 2);
    assert(cmd_parse::parse_command("stacks").kind == cmd_parse::Kind::stacks);
    assert(cmd_parse::parse_command("key 65 250").arg == "65 250");
    assert(cmd_parse::parse_command("gpad").kind == cmd_parse::Kind::gpad);
    assert(cmd_parse::parse_command("gpad").arg.empty());
    assert(cmd_parse::parse_command("gpad A 100").arg == " A 100");
    assert(cmd_parse::parse_command("gpadseq").kind == cmd_parse::Kind::gpadseq);
    assert(cmd_parse::parse_command("gpadseq").arg.empty());
    assert(cmd_parse::parse_command("gpadseq demo").arg == "demo");
    assert(cmd_parse::parse_command("type").kind == cmd_parse::Kind::type);
    assert(cmd_parse::parse_command("type").arg.empty());
    assert(cmd_parse::parse_command("type halo").arg == "halo");
    assert(cmd_parse::parse_command("sort").kind == cmd_parse::Kind::sort);
    assert(cmd_parse::parse_command("filters").kind == cmd_parse::Kind::filters);
    assert(cmd_parse::parse_command("search").kind == cmd_parse::Kind::search);
    assert(cmd_parse::parse_command("profile").kind == cmd_parse::Kind::profile);
    assert(cmd_parse::parse_command("menu").kind == cmd_parse::Kind::menu);
    assert(cmd_parse::parse_command("pick 1").arg == "pick 1");
    assert(cmd_parse::parse_command("view").kind == cmd_parse::Kind::view_noop);
    assert(cmd_parse::parse_command("nonsense").kind == cmd_parse::Kind::unknown);
    assert(cmd_parse::parse_command("press").button == cmd_parse::Button::a);
    assert(cmd_parse::parse_command("back").button == cmd_parse::Button::b);
    assert(cmd_parse::parse_command("l3").button == cmd_parse::Button::l3);

    cmd_parse::ButtonMasks masks{1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024};
    assert(cmd_parse::button_to_mask(cmd_parse::Button::a, masks) == 1);
    assert(cmd_parse::button_to_mask(cmd_parse::Button::rb, masks) == 512);
    assert(cmd_parse::button_to_mask(cmd_parse::Button::l3, masks) == 1024);
    assert(cmd_parse::button_to_mask(cmd_parse::Button::none, masks) == 0);

    assert(cmd_parse::parse_autotest_downs("down\ndown\r\nlegacy\ndown") == 3u);
    assert(cmd_parse::parse_autotest_downs("down\ndown\ndown\n", 2) == 2u);
    assert(cmd_parse::parse_autotest_downs("") == 0u);
}

void test_account_flow() {
    assert(account_flow::is_session_stale(true, 1000, 100));
    assert(account_flow::is_session_stale(false, 500, 250));
    assert(!account_flow::is_session_stale(false, 600, 250));
    assert(!account_flow::is_session_stale(false, 0, 1000));

    assert(account_flow::restore_retry_ticks(84) == 600);
    assert(account_flow::restore_retry_ticks(3) == 200);
    assert(account_flow::kMaxRestoreAttempts == 3);

    assert(account_flow::qr_interval_valid(1.0f));
    assert(account_flow::qr_interval_valid(30.0f));
    assert(!account_flow::qr_interval_valid(0.5f));
    assert(!account_flow::qr_interval_valid(31.0f));
    assert(!account_flow::qr_expired(270.0, 0.0));
    assert(account_flow::qr_expired(270.1, 0.0));

    assert(account_flow::steam_show_library_allowed(3, 1, false));
    assert(account_flow::steam_show_library_allowed(1, 1, true));
    assert(!account_flow::steam_show_library_allowed(1, 1, false));

    assert(account_flow::trim_code_input("  \" 'abc' \" \r\n") == "abc");
    auto badStore = account_flow::parse_authcode_arg("steam 123");
    assert(badStore.status == account_flow::AuthcodeStatus::bad_store);
    auto emptyCode = account_flow::parse_authcode_arg("gog   \"\"  ");
    assert(emptyCode.status == account_flow::AuthcodeStatus::empty_code);
    auto okCode = account_flow::parse_authcode_arg("amazon `xyz`");
    assert(okCode.status == account_flow::AuthcodeStatus::ok && okCode.storeId == "amazon" && okCode.code == "xyz");

    assert(account_flow::resolve_account_click(account_flow::AccountTarget::cancel, true, true, true) == account_flow::AccountOutcome::cancel);
    assert(account_flow::resolve_account_click(account_flow::AccountTarget::info, true, true, true) == account_flow::AccountOutcome::info_only);
    assert(account_flow::resolve_account_click(account_flow::AccountTarget::steam, true, false, false) == account_flow::AccountOutcome::steam_sign_out);
    assert(account_flow::resolve_account_click(account_flow::AccountTarget::steam, false, false, false) == account_flow::AccountOutcome::steam_sign_in);
    assert(account_flow::resolve_account_click(account_flow::AccountTarget::other_store, false, true, false) == account_flow::AccountOutcome::store_sign_out);
    assert(account_flow::resolve_account_click(account_flow::AccountTarget::other_store, false, false, true) == account_flow::AccountOutcome::store_sign_in);
    assert(account_flow::resolve_account_click(account_flow::AccountTarget::other_store, false, false, false) == account_flow::AccountOutcome::store_connecting);

    assert(account_flow::login_key_action(true, true, false, true, true) == account_flow::LoginKeyAction::back);
    assert(account_flow::login_key_action(true, true, false, false, true) == account_flow::LoginKeyAction::epic_toggle_pair);
    assert(account_flow::login_key_action(true, false, false, false, true) == account_flow::LoginKeyAction::refresh);
    assert(account_flow::login_key_action(false, false, true, false, false) == account_flow::LoginKeyAction::refresh);
    assert(account_flow::login_key_action(false, false, false, false, false) == account_flow::LoginKeyAction::none);

    auto tog = account_flow::step_confirm_sheet(true, false, false, false);
    assert(tog.kind == account_flow::ConfirmKind::toggle && tog.nextYes);
    assert(account_flow::step_confirm_sheet(false, true, false, false).kind == account_flow::ConfirmKind::cancel);
    assert(account_flow::step_confirm_sheet(false, true, false, true).kind == account_flow::ConfirmKind::confirm);
    assert(account_flow::step_confirm_sheet(false, false, true, true).kind == account_flow::ConfirmKind::cancel);

    assert(account_flow::move_marker_text(480, "", "spacewar", 1024) == "app 480 installdir spacewar\nbytes 1024\n");
    assert(account_flow::move_marker_text(480, "D:\\Games", "spacewar", 1024) == "app 480 root D:\\Games installdir spacewar\nbytes 1024\n");
}

void test_overlay_menu() {
    assert(overlay_menu::reclamp_settings_sel(false, 2, 1) == 0);
    assert(overlay_menu::reclamp_settings_sel(true, 2, 1) == 1);
    assert(overlay_menu::reclamp_settings_sel(false, 0, 2) == 2);

    overlay_menu::MenuState closed;
    assert(overlay_menu::plan_menu_command("toggle", closed, false, false, false).action == overlay_menu::MenuAction::unavailable);
    auto deadOpen = overlay_menu::plan_menu_command("toggle", closed, false, true, false);
    assert(deadOpen.action == overlay_menu::MenuAction::toggle_open && deadOpen.next.open && deadOpen.next.sel == 2);
    auto busyToggle = overlay_menu::plan_menu_command("toggle", closed, true, false, true);
    assert(busyToggle.action == overlay_menu::MenuAction::none);
    auto aliveOpen = overlay_menu::plan_menu_command("toggle", closed, true, false, false);
    assert(aliveOpen.action == overlay_menu::MenuAction::toggle_open && aliveOpen.next.sel == 0);
    auto aliveClose = overlay_menu::plan_menu_command("toggle", aliveOpen.next, true, false, false);
    assert(aliveClose.action == overlay_menu::MenuAction::toggle_close && !aliveClose.next.open);

    auto synQuit = overlay_menu::plan_menu_command("quit", closed, true, false, false);
    assert(synQuit.action == overlay_menu::MenuAction::quit_game && synQuit.openForSynthetic);
    auto synForce = overlay_menu::plan_menu_command("force", closed, true, false, false);
    assert(synForce.action == overlay_menu::MenuAction::force_quit && synForce.openForSynthetic);

    overlay_menu::MenuState settings{true, 2, 1, true, false};
    auto fpsOff = overlay_menu::plan_menu_command("fps", settings, true, false, false);
    assert(fpsOff.action == overlay_menu::MenuAction::toggle_fps && !fpsOff.next.fpsOn && fpsOff.next.sel == 0);
    auto graphOn = overlay_menu::plan_menu_command("select", settings, true, false, false);
    assert(graphOn.action == overlay_menu::MenuAction::toggle_graph && graphOn.next.graphOn);
    settings.fpsOn = false;
    assert(overlay_menu::plan_menu_command("select", settings, true, false, false).action == overlay_menu::MenuAction::none);

    overlay_menu::MenuState home{true, 0, 0, false, false};
    assert(overlay_menu::plan_menu_command("select", home, true, false, false).action == overlay_menu::MenuAction::resume);
    home.sel = 1;
    assert(overlay_menu::plan_menu_command("select", home, true, false, false).action == overlay_menu::MenuAction::quit_game);
    home.sel = 2;
    assert(overlay_menu::plan_menu_command("select", home, true, false, false).action == overlay_menu::MenuAction::force_quit);
    home.tab = 1;
    assert(overlay_menu::plan_menu_command("select", home, true, false, false).action == overlay_menu::MenuAction::none);

    overlay_menu::PadMaskEntry entries[] = {{0x0001, 0x10}, {0x1000, 0x20}};
    assert(overlay_menu::xinput_to_mask(0x1001, entries, 2) == 0x30u);
    assert(overlay_menu::xinput_to_mask(0x0002, entries, 2) == 0u);

    auto p1 = overlay_menu::prepare_dead_home_row(true, 2, 1, 3, 2);
    assert(p1.resetTab && p1.row == 2);
    auto p2 = overlay_menu::prepare_dead_home_row(true, 0, 99, 3, 2);
    assert(!p2.resetTab && p2.row == 0);
    auto p3 = overlay_menu::prepare_dead_home_row(false, 2, -1, 3, 2);
    assert(!p3.resetTab && p3.row == 0);

    std::vector<uint32_t> dst(4 * 4, 0xFF000000u);
    std::vector<uint32_t> src(2 * 2, 0x00FFFFFFu);
    src[0] = 0x80112233u;
    src[3] = 0xFF445566u;
    overlay_menu::composite_argb_rect(dst.data(), 4, 4, src.data(), 2, 2, 3, 3,
        [](uint32_t, uint32_t s, unsigned a) { return s | (a << 24); });
    assert(dst[3 * 4 + 3] == 0x80112233u);
    assert(dst[0] == 0xFF000000u);
    overlay_menu::composite_argb_rect(dst.data(), 4, 4, src.data(), 2, 2, -1, 0,
        [](uint32_t, uint32_t s, unsigned a) { return s | (a << 24); });
    assert(dst[0] == 0xFF000000u);
    assert(dst[1 * 4 + 0] == 0xFF445566u);
    assert(dst[1 * 4 + 1] == 0xFF000000u);

    overlay_menu::FrameSummaryArgs fsa;
    fsa.n = 60;
    fsa.avg = 16.6;
    fsa.resizes = 1;
    fsa.resizeW = 1920;
    fsa.resizeH = 1080;
    auto summary = overlay_menu::format_frame_summary(fsa);
    assert(summary.find("frames: n=60") == 0);
    assert(summary.find("resizes=1 (last 1920x1080") != std::string::npos);
}

void test_action_state() {
    action_state::QueueState qs;
    assert(qs.enqueue(480));
    assert(!qs.enqueue(480));
    assert(qs.is_queued(480));
    assert(qs.is_busy());
    assert(!qs.try_begin_delete());

    uint32_t next = 0;
    assert(qs.pop_next(next) && next == 480 && qs.fsDownloading);
    assert(!qs.cancel_queued(480, 480, 1));
    assert(!qs.take_queued_cancel(480));
    assert(!qs.cancel_queued(480, 480, 0));
    assert(qs.take_queued_cancel(480));
    assert(!qs.take_queued_cancel(480));
    qs.end_download();
    assert(!qs.is_busy());

    assert(qs.try_begin_delete());
    assert(qs.enqueue(620));
    assert(!qs.pop_next(next));
    qs.end_delete();
    assert(qs.cancel_queued(620, 0, 0));
    assert(!qs.is_queued(620));

    assert(action_state::classify_detail_action(true, false, true, true, false, false, 5.0) == action_state::DetailActionKind::ignore_launch);
    assert(action_state::classify_detail_action(false, true, true, true, false, false, 5.0) == action_state::DetailActionKind::ignore_delete);
    assert(action_state::classify_detail_action(false, false, false, true, true, false, 0.2) == action_state::DetailActionKind::ignore_guard);
    assert(action_state::classify_detail_action(false, false, false, true, true, false, 2.0) == action_state::DetailActionKind::cancel_running);
    assert(action_state::classify_detail_action(false, false, true, false, false, true, 2.0) == action_state::DetailActionKind::cancel_queued);
    assert(action_state::classify_detail_action(false, false, true, false, false, false, 2.0) == action_state::DetailActionKind::reinstall);
    assert(action_state::classify_detail_action(false, false, true, true, false, false, 2.0) == action_state::DetailActionKind::play);
    assert(action_state::classify_detail_action(false, false, false, true, false, false, 2.0) == action_state::DetailActionKind::install);

    assert(action_state::preflight_install(true, false) == action_state::InstallRefusal::demo);
    assert(action_state::preflight_install(false, true) == action_state::InstallRefusal::deleting);
    assert(action_state::preflight_install(false, false) == action_state::InstallRefusal::ok);
    assert(action_state::preflight_root(true, 100ull << 20) == action_state::InstallRefusal::root_unavailable);
    assert(action_state::preflight_root(false, 10ull << 20) == action_state::InstallRefusal::low_space);
    assert(action_state::preflight_root(false, action_state::kMinInstallFreeBytes) == action_state::InstallRefusal::ok);
    assert(std::string(action_state::install_refusal_note(action_state::InstallRefusal::demo)).find("Demo") == 0);
    assert(std::string(action_state::detail_delete_refusal(true, false, true, false)).find("reopen") != std::string::npos);
    assert(std::string(action_state::detail_delete_refusal(false, false, true, false)).empty());
    assert(std::string(action_state::detail_cloud_refusal(true, false, true, false)).find("cloud") != std::string::npos);
    assert(std::string(action_state::detail_cloud_refusal(true, false, true, true)).empty());

    assert(action_state::cloud_sheet_choice(0, false) == action_state::CloudSheetChoice::sync);
    assert(action_state::cloud_sheet_choice(1, false) == action_state::CloudSheetChoice::none);
    assert(action_state::cloud_sheet_choice(1, true) == action_state::CloudSheetChoice::use_cloud);
    assert(action_state::cloud_sheet_choice(2, true) == action_state::CloudSheetChoice::keep_local);
}

void test_screen_input_and_scroll() {
    screen_input::Edges e;
    e.down = true;
    assert(screen_input::step_list_popup(e) == screen_input::ListPopupAct::move_down);
    assert(screen_input::step_search(e) == screen_input::SearchAct::down);
    assert(screen_input::step_picker(e) == screen_input::PickerAct::down);
    assert(screen_input::step_sidebar(e, false, false) == screen_input::SidebarAct::down);
    assert(screen_input::step_header(e, 1) == screen_input::HeaderAct::to_grid);

    e = {};
    e.left = true;
    assert(screen_input::step_header(e, 0) == screen_input::HeaderAct::to_sidebar);
    assert(screen_input::step_header(e, 2) == screen_input::HeaderAct::move_left);

    e = {};
    e.b = true;
    assert(screen_input::step_sidebar(e, true, false) == screen_input::SidebarAct::back);
    assert(screen_input::step_sidebar(e, false, false) == screen_input::SidebarAct::none);
    assert(screen_input::storage_move_sheet_cancels(e));

    e = {};
    e.x = true;
    assert(screen_input::step_sidebar(e, false, true) == screen_input::SidebarAct::clear_search);
    assert(screen_input::step_sidebar(e, false, false) == screen_input::SidebarAct::none);

    int storeFocus = 0;
    e = {};
    e.right = true;
    assert(screen_input::step_store_detail(e, storeFocus) == screen_input::StoreDetailAct::focus_right && storeFocus == 1);
    e = {};
    e.menu = true;
    assert(screen_input::step_store_detail(e, storeFocus) == screen_input::StoreDetailAct::unsupported);

    int cloudFocus = 0;
    e = {};
    e.down = true;
    assert(screen_input::step_cloud_sheet(e, cloudFocus, false) == screen_input::CloudSheetAct::move && cloudFocus == 1);
    e = {};
    e.a = true;
    assert(screen_input::step_cloud_sheet(e, cloudFocus, false) == screen_input::CloudSheetAct::noop_activate);
    assert(screen_input::step_cloud_sheet(e, cloudFocus, true) == screen_input::CloudSheetAct::use_cloud);

    e = {};
    e.right = true;
    e.lb = true;
    auto rs = screen_input::step_detail_ring(e, 0, 4, 0, true);
    assert(rs.focus == 1 && rs.focusMoved && rs.lbCloud);

    e = {};
    e.a = true;
    auto q0 = screen_input::step_queue_rows(e, 0, 4, true);
    assert(q0.act == screen_input::QueueAct::toggle_auto_update);
    auto q1 = screen_input::step_queue_rows(e, 1, 4, true);
    assert(q1.act == screen_input::QueueAct::cancel_active);
    auto q2 = screen_input::step_queue_rows(e, 2, 4, true);
    assert(q2.act == screen_input::QueueAct::cancel_queued && q2.queuedIndex == 0);
    auto q3 = screen_input::step_queue_rows(e, 1, 3, false);
    assert(q3.act == screen_input::QueueAct::cancel_queued && q3.queuedIndex == 0);

    auto sg = screen_input::step_storage_games(e, 5, 2);
    assert(sg.sel == 2 && sg.act == screen_input::StorageGameAct::open_action);
    auto sd = screen_input::step_storage_drives(e, 0, 2);
    assert(sd.act == screen_input::StorageDriveAct::open_drive);
    e = {};
    e.up = true;
    auto sdUp = screen_input::step_storage_drives(e, 0, 3);
    assert(sdUp.act == screen_input::StorageDriveAct::move_up && sdUp.sel == 2);

    assert(list_nav::ease_scroll(0.0, 2.0, 0.0) == 0.0);
    assert(std::fabs(list_nav::ease_scroll(1.999, 2.0, 0.016) - 2.0) < 1e-9);
    assert(list_nav::ease_scroll(0.0, 1.0, 1.0) == 1.0);
}

void test_steam_offline_transitions() {
    // Playtime boundary formatting
    assert(playtime::format_minutes(0) == "0 min");
    assert(playtime::format_minutes(1) == "1 min");
    assert(playtime::format_minutes(59) == "59 min");
    assert(playtime::format_minutes(60) == "1 h");
    assert(playtime::format_minutes(61) == "1 h 1 min");
    assert(playtime::format_minutes(120) == "2 h");
    assert(playtime::format_minutes(491) == "8 h 11 min");
    assert(playtime::format_minutes(1440) == "24 h");
    assert(app_models::detail_playtime(0) == "Not played yet");
    assert(app_models::detail_playtime(491) == "8 h 11 min");

    // Library sorting stability and multi-store filtering
    auto g1 = std::make_shared<MockGame>(MockGame{10, "Halo", 100, 500, 0});
    auto g2 = std::make_shared<MockGame>(MockGame{20, "halo", 100, 500, 1});
    auto g3 = std::make_shared<MockGame>(MockGame{30, "Portal 2", 300, 100, 0});
    std::vector<std::shared_ptr<MockGame>> games{g1, g2, g3};
    app_models::sort_games(games, app_models::kSortAlphabetical);
    assert(games[0]->appid == 10 && games[1]->appid == 20 && games[2]->appid == 30);
    app_models::sort_games(games, app_models::kSortRecentlyPlayed);
    assert(games[0]->appid == 10 && games[1]->appid == 20 && games[2]->appid == 30);

    const std::set<uint32_t> inst{10, 30};
    const std::set<uint32_t> favs{10};
    auto onlyFavSteam = app_models::filter_games(
        games, true, inst, 0, true, [](uint32_t id) { return id == 10; },
        true, favs, "HA");
    assert(onlyFavSteam.size() == 1 && onlyFavSteam[0]->appid == 10);
    assert(game_library::search(games, "pOrTaL").size() == 1);
    assert(game_library::search(games, "").size() == 3);
    assert(game_library::share_key("", "game") == "game");
    assert(game_library::share_key("E:\\Games", "game") == "E:\\Games\\game");

    // Launch status and cloud conflict offline state transitions
    assert(launch_status::observe(false, false, 0, false) == launch_status::Outcome::starting);
    assert(launch_status::observe(false, false, 1, false) == launch_status::Outcome::running);
    assert(launch_status::observe(true, false, 1, false) == launch_status::Outcome::failed);
    assert(launch_status::observe(true, true, 1, true) == launch_status::Outcome::completed);
    assert(detail_view::launch_active(1) && detail_view::launch_active(3));
    assert(!detail_view::launch_active(0) && !detail_view::launch_active(2));

    launch_helpers::CloudSummary down, up;
    down.ran = true;
    down.conflict = 2;
    auto conflictView = launch_helpers::cloud_status_describe(false, down, up, "", "", false);
    assert(conflictView.tone == 2 && detail_view::cloud_conflict(conflictView.text));
    assert(action_state::cloud_sheet_choice(1, detail_view::cloud_conflict(conflictView.text)) == action_state::CloudSheetChoice::use_cloud);
    assert(action_state::cloud_sheet_choice(2, detail_view::cloud_conflict(conflictView.text)) == action_state::CloudSheetChoice::keep_local);
}

}  // namespace

int main() {
    test_cmd_parse();
    test_account_flow();
    test_overlay_menu();
    test_action_state();
    test_screen_input_and_scroll();
    test_steam_offline_transitions();
    std::puts("flow-state-test: ok");
    return 0;
}
