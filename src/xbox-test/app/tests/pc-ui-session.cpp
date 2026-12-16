// SPDX-License-Identifier: GPL-3.0-or-later
// Pure SDL-free offline unit and render test for pc_ui_session.h
// Exercises all launcher screens, overlays, scripted navigation, synthetic
// VDF/ACF parsing (never touching real Steam paths), pixel diversity, and PNG output

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <string>
#include <vector>

#include "pc_ui_session.h"

namespace {

int g_failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_failures;
}

uint64_t hash_frame(const std::vector<uint32_t>& fb) {
    uint64_t h = 14695981039346656037ull;
    for (uint32_t p : fb) {
        h ^= p;
        h *= 1099511628211ull;
    }
    return h;
}

bool has_non_page_pixels(const std::vector<uint32_t>& fb) {
    for (uint32_t p : fb) {
        if (p != ui::theme::page) return true;
    }
    return false;
}

uint32_t read_u32_be(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

bool write_text(const std::filesystem::path& p, const std::string& content) {
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(content.data(), static_cast<std::streamsize>(content.size()));
    return static_cast<bool>(f);
}

struct TempDirGuard {
    std::filesystem::path path;
    explicit TempDirGuard(std::filesystem::path p) : path(std::move(p)) {}
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

std::filesystem::path unique_temp_dir(const char* prefix) {
    static std::atomic<unsigned long long> seq{0};
    const auto ticks = static_cast<unsigned long long>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const unsigned long long n = ++seq;
    return std::filesystem::temp_directory_path() /
           (std::string(prefix) + "_" + std::to_string(ticks) + "_" + std::to_string(n));
}

bool region_uniform(const std::vector<uint32_t>& fb, int x0, int y0, int x1, int y1) {
    const uint32_t ref = fb[size_t(y0) * size_t(pc_ui::kWidth) + size_t(x0)];
    for (int y = y0; y < y1; ++y) {
        const uint32_t* row = fb.data() + size_t(y) * size_t(pc_ui::kWidth);
        for (int x = x0; x < x1; ++x) {
            if (row[x] != ref) return false;
        }
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string assets = argc > 1 ? argv[1] : "out/ui-assets";

    pc_ui::Session s;
    check(s.load_fonts(assets), "fonts load cleanly from ui-assets");
    check(s.font_ready(), "font ready after loading");

    std::vector<uint32_t> fb;
    std::set<uint64_t> hashes;
    auto render_and_check = [&](const char* label) -> uint64_t {
        const bool ok = s.render(fb);
        check(ok && fb.size() == size_t(pc_ui::kWidth) * size_t(pc_ui::kHeight), label);
        check(has_non_page_pixels(fb), label);
        const uint64_t h = hash_frame(fb);
        hashes.insert(h);
        return h;
    };

    // 1. Library views and sidebar navigation
    const uint64_t h_all = render_and_check("render library All games");
    const size_t all_n = s.visible_games().size();
    check(all_n >= 16, "demo All games has >= 16 games");
    bool all_no_cover = true;
    for (const auto& g : s.all_games()) {
        if (!g.no_cover || !g.cover_px.empty() || !g.hero_px.empty()) all_no_cover = false;
    }
    check(all_no_cover, "demo games without cover art use grey-gradient no_cover");
    check(s.view() == ui_nav::kViewFirst && s.focus() == ui_nav::Focus::grid, "starts on All games grid");

    check(s.dispatch("rb"), "rb switches to Installed view");
    check(s.view() == 3, "view is Installed (3)");
    const size_t inst_n = s.visible_games().size();
    check(inst_n > 0 && inst_n < all_n, "Installed view filters down from All games");
    const uint64_t h_inst = render_and_check("render library Installed");
    check(h_inst != h_all, "Installed frame differs from All games");

    check(s.dispatch("rb") && s.view() == 4, "rb switches to Steam view");
    render_and_check("render library Steam");
    check(s.dispatch("rb") && s.view() == 5, "rb switches to Epic view");
    check(!s.visible_games().empty(), "Epic view has demo games");
    render_and_check("render library Epic");
    check(s.dispatch("rb") && s.view() == 6, "rb switches to GOG view");
    render_and_check("render library GOG");
    check(s.dispatch("rb") && s.view() == 7, "rb switches to Amazon view");
    check(s.visible_games().empty(), "Amazon view starts signed out (empty CTA)");
    const uint64_t h_amazon_empty = render_and_check("render library Amazon signed-out CTA");

    // A on signed-out Amazon tab opens Store QR Sign-In
    check(s.dispatch("a") && s.screen() == pc_ui::Screen::SignIn, "A on signed-out Amazon opens QR Sign-In");
    check(s.signin_store() == store::StoreKind::Amazon, "Sign-In store is Amazon");
    const uint64_t h_qr_amazon = render_and_check("render Amazon QR sign-in");
    check(h_qr_amazon != h_amazon_empty, "QR Sign-In frame differs from library");
    const int gen0 = s.signin_gen();
    check(s.dispatch("a") && s.signin_gen() == gen0 + 1, "A on QR Sign-In refreshes code");
    check(s.dispatch("b") && s.screen() == pc_ui::Screen::Library, "B returns from QR Sign-In to Library");
    check(s.dispatch("rb") && s.view() == ui_nav::kViewFirst, "rb wraps from Amazon back to All games");

    // 2. Sidebar, Profile/Accounts, Logout confirm
    check(s.dispatch("b") && s.focus() == ui_nav::Focus::sidebar, "B at grid moves focus to sidebar rail");
    check(s.dispatch("b") && s.focus() == ui_nav::Focus::sidebar, "B on sidebar stays on sidebar");
    check(s.dispatch("up") && s.sidebar_index() == 1, "up moves sidebar from All games (2) to Search (1)");
    check(s.dispatch("up") && s.sidebar_index() == 0, "up moves sidebar to Profile (0)");
    check(s.dispatch("a") && s.accounts_open(), "A on Profile opens Accounts sheet");
    check(s.accounts_sel() == ui_nav::accounts_open_sel(2, ui_nav::kAccountStoreRows),
          "Accounts sheet opens on Cancel");
    render_and_check("render Accounts sheet");
    check(s.dispatch("down") && s.accounts_sel() == 0, "down wraps Accounts from Cancel to row 0");
    check(s.dispatch("down") && s.dispatch("down") && s.accounts_sel() == 2, "navigate to Steam action row");
    check(s.dispatch("a") && !s.accounts_open() && s.logout_confirm_open(),
          "A on Steam action opens Logout confirm sheet");
    check(!s.logout_yes(), "Logout confirm defaults focus to Cancel");
    render_and_check("render Logout confirm sheet");
    check(s.dispatch("left") && s.logout_yes(), "left moves focus to Log out");
    check(s.dispatch("a") && !s.logout_confirm_open() && !s.store_signed_in(store::StoreKind::Steam),
          "A confirms Steam logout");
    s.load_demo_catalog();

    // 3. Header Sort & Filters panels
    check(s.dispatch("up") && s.header_focus() == 0, "up from top grid row focuses header Sort");
    check(s.dispatch("a") && s.sort_open(), "A on Sort opens Sort dropdown");
    render_and_check("render Sort popup");
    check(s.dispatch("down") && s.dispatch("a") && !s.sort_open() && s.sort_mode() == ui_nav::kSortMostPlayed,
          "selecting Most played sorts library");
    check(s.visible_games()[0]->name == "Hades", "Most played puts Hades first");
    check(s.dispatch("up") && s.header_focus() == 0 && s.dispatch("right") && s.header_focus() == 1,
          "right moves header focus to Filters");
    check(s.dispatch("a") && s.filters_open(), "A on Filters opens Filters panel");
    render_and_check("render Filters panel");
    check(s.dispatch("a") && s.filter_playable(), "A toggles Playable filter");
    check(s.visible_games().size() == 2, "Playable filter keeps built-in playable titles");
    check(s.dispatch("a") && !s.filter_playable() && s.dispatch("b") && !s.filters_open(),
          "disable Playable filter and close Filters panel");
    check(s.dispatch("b") && s.focus() == ui_nav::Focus::sidebar, "B from header moves focus to sidebar");

    // 4. Search overlay + typing + backspace + Guide text guard
    check(s.dispatch("up") && s.sidebar_index() == ui_nav::kSidebarSearch, "move to sidebar Search row");
    check(s.dispatch("a") && s.search_open(), "A on Search opens Search overlay");
    check(s.dispatch("text:hade") && s.search_query() == "hade", "text:hade updates query");
    check(s.dispatch("g") && s.guide_open(), "g opens Guide over Search overlay");
    check(!s.dispatch("text:xyz") && s.search_query() == "hade", "text: is ignored while Guide is open");
    check(s.dispatch("g") && !s.guide_open(), "g closes Guide back to Search overlay");
    check(s.dispatch("text:s") && s.search_query() == "hades", "text:s appends query after closing Guide");
    check(s.dispatch("backspace") && s.search_query() == "hade", "backspace deletes last char");
    check(s.dispatch("text:s") && s.search_query() == "hades", "text:s restores query");
    render_and_check("render Search overlay with query");
    check(s.dispatch("y") && !s.search_open() && s.search_query() == "hades", "Y closes Search keeping query");
    check(s.visible_games().size() == 1 && s.visible_games()[0]->name == "Hades", "query filters grid to Hades");

    // 5. Detail screen, launch-options picker, launch banner, cloud, delete, options
    check(s.dispatch("a") && s.screen() == pc_ui::Screen::Detail, "A on Hades opens Detail screen");
    render_and_check("render Detail screen (Hades)");
    check(s.dispatch("a") && s.picker_open(), "A on Play opens launch-options picker for multi-option game");
    render_and_check("render Launch options picker");
    check(s.dispatch("down") && s.picker_sel() == 1 && s.dispatch("up") && s.picker_sel() == 0,
          "picker up/down moves selection");
    check(s.dispatch("a") && !s.picker_open() && s.launch_banner_open(), "A on picker starts launch banner");
    render_and_check("render Launch banner");
    check(s.dispatch("b") && !s.launch_banner_open() && s.screen() == pc_ui::Screen::Detail,
          "B cancels launch banner back to Detail");

    check(s.dispatch("right") && s.dispatch("a") && s.delete_confirm_open() && !s.delete_yes(),
          "Trash icon opens Delete confirm defaulting to Cancel");
    render_and_check("render Delete confirm sheet");
    check(s.dispatch("b") && !s.delete_confirm_open(), "B closes Delete confirm");

    check(s.dispatch("right") && s.dispatch("a") && s.cloud_open(), "Cloud icon opens Cloud sheet");
    render_and_check("render Cloud sheet");
    check(s.dispatch("b") && !s.cloud_open(), "B closes Cloud sheet");

    check(s.dispatch("menu") && s.options_open(), "Menu opens Game options ActionSheet");
    render_and_check("render Game options ActionSheet");
    check(s.dispatch("b") && !s.options_open(), "B closes Game options ActionSheet");
    check(s.dispatch("b") && s.screen() == pc_ui::Screen::Library, "B returns from Detail to Library");

    // Clear search from sidebar Search row using X
    check(s.dispatch("left") && s.focus() == ui_nav::Focus::sidebar, "left enters sidebar");
    check(s.sidebar_index() == ui_nav::kSidebarSearch, "sidebar cursor stays on Search row");
    check(s.dispatch("x") && s.search_query().empty(), "X on sidebar Search clears query");

    // Also verify install + cancel guard on an uninstalled Steam game (Subnautica)
    check(s.dispatch("a") && s.search_open() && s.dispatch("text:subnautica") && s.dispatch("y"),
          "filter grid to Subnautica");
    check(s.visible_games().size() == 1 && !s.visible_games()[0]->installed, "Subnautica is not installed");
    check(s.dispatch("a") && s.screen() == pc_ui::Screen::Detail, "open Subnautica Detail");
    const size_t q_before = s.queue_count();
    check(s.dispatch("a") && s.queue_count() == q_before + 1, "A on INSTALL queues Subnautica");
    render_and_check("render Detail screen (installing)");
    check(s.dispatch("a") && s.queue_count() == q_before + 1, "cancel guard ignores immediate A");
    s.tick(1.5);
    check(s.dispatch("a") && s.queue_count() == q_before, "A after cancel guard cancels install");
    check(s.dispatch("b") && s.screen() == pc_ui::Screen::Library, "B returns to Library");
    check(s.dispatch("left") && s.sidebar_index() == ui_nav::kSidebarSearch && s.dispatch("x") &&
              s.search_query().empty(),
          "clear Subnautica search");

    // 6. Download queue screen
    for (int i = 0; i < 16 && s.sidebar_index() != ui_nav::kSidebarQueue; ++i) check(s.dispatch("down"), "walk to Downloads block");
    check(s.dispatch("a") && s.screen() == pc_ui::Screen::Queue, "A on Downloads opens Queue screen");
    const bool au0 = s.queue_auto_update();
    const size_t q0 = s.queue_count();
    check(q0 >= 1, "demo Queue has active/queued items");
    render_and_check("render Queue screen");
    check(s.dispatch("a") && s.queue_auto_update() != au0, "A on row 0 toggles Auto-update");
    check(s.dispatch("down") && s.dispatch("a") && s.queue_count() == q0 - 1,
          "A on active download cancels it");
    check(s.dispatch("b") && s.screen() == pc_ui::Screen::Library, "B returns from Queue to Library");

    // 7. Storage management screen
    check(s.dispatch("left") && s.focus() == ui_nav::Focus::sidebar, "left enters sidebar");
    for (int i = 0; i < 16 && s.sidebar_index() != ui_nav::kSidebarStorage; ++i) check(s.dispatch("down"), "walk to Disk widget");
    check(s.dispatch("a") && s.screen() == pc_ui::Screen::Storage, "A on Disk widget opens Storage");
    render_and_check("render Storage drive list");
    check(s.dispatch("a") && s.storage_drive_open(), "A opens drive installed games");
    render_and_check("render Storage drive games");
    check(s.dispatch("down") && s.dispatch("a") && s.storage_action_open(),
          "A on installed game opens Storage action sheet");
    render_and_check("render Storage action sheet");
    check(s.dispatch("down") && s.dispatch("a") && s.storage_move_open(),
          "Move option opens move progress sheet");
    render_and_check("render Storage move progress sheet");
    check(s.dispatch("b") && !s.storage_move_open(), "B cancels move progress sheet");
    check(s.dispatch("b") && !s.storage_drive_open(), "B returns to drive list");
    check(s.dispatch("b") && s.screen() == pc_ui::Screen::Library, "B returns to Library");

    // 8. In-game Guide overlay (Home / Achievements / Settings + Toast + suppressed base hints)
    check(s.dispatch("guide") && s.guide_open() && s.guide_tab() == 0, "guide toggles overlay on Home tab");
    render_and_check("render Guide Home tab");
    check(region_uniform(fb, 1400, 1000, 1880, 1055),
          "Guide suppresses bottom-right hint bar on base Library screen");
    check(s.dispatch("right") && s.guide_tab() == 1, "right switches to Guide Achievements tab");
    check(s.dispatch("down") && s.dispatch("down") && s.dispatch("down") && s.dispatch("a") && s.has_active_toast(),
          "A on locked achievement unlocks it and shows toast");
    render_and_check("render Guide Achievements tab + Toast");
    check(s.dispatch("right") && s.guide_tab() == 2, "right switches to Guide Settings tab");
    check(s.dispatch("right") && s.guide_tab() == 2 && s.guide_fps_on(),
          "right on Settings row toggles FPS counter without leaving tab");
    check(s.dispatch("left") && s.guide_tab() == 2 && !s.guide_fps_on(),
          "left on Settings row toggles FPS counter off without leaving tab");
    check(s.dispatch("a") && s.guide_fps_on(), "A toggles FPS counter on");
    check(s.dispatch("down") && s.dispatch("a") && s.guide_graph_on(), "A toggles frame-time graph on");
    render_and_check("render Guide Settings tab + FPS counter + graph");
    s.tick(6.0);
    check(!s.has_active_toast(), "toast expires after 5s");
    check(s.dispatch("g") && !s.guide_open(), "g closes Guide overlay");

    // Verify grid selection clamps after Detail and Storage delete on Installed view
    check(s.dispatch("rb") && s.view() == 3, "rb switches to Installed view");
    const size_t inst_before = s.visible_games().size();
    check(inst_before >= 3, "Installed view has >= 3 games before delete tests");
    for (int i = 0; i < 16 && s.grid_sel() < int(inst_before) - 1; ++i) check(s.dispatch("right"), "move selection to last installed game");
    check(s.dispatch("a") && s.screen() == pc_ui::Screen::Detail, "open last installed game Detail");
    check(s.dispatch("right") && s.dispatch("a") && s.delete_confirm_open(), "open Delete confirm on Detail");
    check(s.dispatch("left") && s.dispatch("a") && !s.delete_confirm_open(), "confirm Delete on Detail");
    check(s.dispatch("b") && s.screen() == pc_ui::Screen::Library, "back to Installed grid");
    check(s.visible_games().size() == inst_before - 1 && s.grid_sel() == int(inst_before) - 2,
          "grid_sel clamps after Detail delete");

    check(s.dispatch("b") && s.focus() == ui_nav::Focus::sidebar, "focus sidebar");
    for (int i = 0; i < 16 && s.sidebar_index() != ui_nav::kSidebarStorage; ++i) check(s.dispatch("down"), "walk to Disk widget");
    check(s.dispatch("a") && s.screen() == pc_ui::Screen::Storage, "open Storage");
    check(s.dispatch("a") && s.storage_drive_open(), "open Internal drive");
    check(s.dispatch("down") && s.dispatch("a") && s.storage_action_open(), "open action sheet on first drive game");
    check(s.dispatch("up") && s.dispatch("a") && s.storage_delete_open(), "open Storage delete confirm");
    check(s.dispatch("left") && s.dispatch("a") && !s.storage_delete_open(), "confirm Delete on Storage");
    check(s.dispatch("b") && s.dispatch("b") && s.screen() == pc_ui::Screen::Library, "back from Storage to Library");
    check(s.visible_games().size() == inst_before - 2 && s.grid_sel() == int(inst_before) - 3,
          "grid_sel clamps after Storage delete");

    check(hashes.size() >= 15, "rendered at least 15 distinct frames across all screens");

    // 9. Scripted navigation parser + PNG file generation
    {
        pc_ui::Session scripted;
        check(scripted.load_fonts(assets), "scripted session fonts load");
        check(scripted.run_script("down,right,a,g,b"), "run_script executes comma-separated steps");
        check(scripted.screen() == pc_ui::Screen::Detail && !scripted.guide_open(),
              "script navigated to Detail and toggled Guide on/off");
        check(scripted.run_script("b down quit") && scripted.should_quit(),
              "run_script handles whitespace-separated steps and quit");
        check(!scripted.run_script("unknown_command"), "run_script rejects unknown actions");

        const auto tmp = unique_temp_dir("pc_ui_session_png_test");
        TempDirGuard guard(tmp);
        std::filesystem::create_directories(tmp);
        const std::string png_path = (tmp / "test.png").string();
        std::vector<uint32_t> png_fb;
        check(scripted.render(png_fb) && pc_ui::write_png(png_path, png_fb.data(), pc_ui::kWidth, pc_ui::kHeight),
              "write_png writes valid PNG file");
        std::vector<uint8_t> bytes;
        check(pc_ui::read_file_bytes(png_path, bytes) && bytes.size() > 10000, "PNG file is non-empty");
        const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
        bool magic_ok = bytes.size() >= 33 && std::memcmp(bytes.data(), sig, 8) == 0;
        bool ihdr_ok = magic_ok && std::memcmp(bytes.data() + 12, "IHDR", 4) == 0 &&
                       read_u32_be(bytes.data() + 16) == uint32_t(pc_ui::kWidth) &&
                       read_u32_be(bytes.data() + 20) == uint32_t(pc_ui::kHeight);
        check(ihdr_ok, "PNG has valid signature and 1920x1080 IHDR");
    }

    // 10. Safe synthetic VDF/ACF Steam library loader (no real Steam directory touched)
    {
        const auto tmp = unique_temp_dir("pc_ui_session_steam_fixture");
        TempDirGuard guard(tmp);
        const auto lib2 = tmp / "lib2";
        const std::string fake_id1 = std::string("7656119") + "0000000001";
        const std::string fake_id2 = std::string("7656119") + "0000000002";
        const std::string fake_id9 = std::string("7656119") + "0000000009";
        const std::string bom = "\xEF\xBB\xBF";

        write_text(tmp / "steamapps" / "libraryfolders.vdf",
                   bom +
                   "\"libraryfolders\"\n{\n"
                   "  \"0\"\n  {\n    \"path\" \"" + tmp.string() + "\"\n  }\n"
                   "  \"1\"\n  {\n    \"path\" \"" + lib2.string() + "\"\n  }\n"
                   "}\n");
        // Dummy account files that MUST NEVER be read or reflected in output
        write_text(tmp / "config" / "loginusers.vdf",
                   "\"users\"\n{\n  \"" + fake_id1 + "\"\n  {\n    \"AccountName\" \"secret_acct\"\n  }\n}\n");
        write_text(tmp / "config" / "config.vdf", "\"InstallConfigStore\" { \"Token\" \"SECRET_TOKEN_12345\" }\n");

        write_text(tmp / "steamapps" / "appmanifest_990001.acf",
                   bom +
                   "\"AppState\"\n{\n"
                   "  \"appid\" \"990001\"\n"
                   "  \"name\" \"Synthetic Space Quest\"\n"
                   "  \"StateFlags\" \"4\"\n"
                   "  \"SizeOnDisk\" \"2147483648\"\n"
                   "  \"installdir\" \"SyntheticSpaceQuest\"\n"
                   "  \"LastOwner\" \"" + fake_id2 + "\"\n"
                   "}\n");
        write_text(lib2 / "steamapps" / "appmanifest_990002.acf",
                   "\"AppState\"\n{\n"
                   "  \"appid\" \"990002\"\n"
                   "  \"name\" \"Synthetic Harbor\"\n"
                   "  \"StateFlags\" \"0\"\n"
                   "  \"SizeOnDisk\" \"1073741824\"\n"
                   "  \"installdir\" \"SyntheticHarbor\"\n"
                   "}\n");
        write_text(tmp / "steamapps" / "appmanifest_990003.acf",
                   "\"AppState\"\n{\n"
                   "  \"appid\" \"990003\"\n"
                   "  \"name\" \"Signal " + fake_id9 + "\"\n"
                   "  \"StateFlags\" \"4\"\n"
                   "  \"SizeOnDisk\" \"18446744073709551615\"\n"
                   "  \"installdir\" \"Signal_" + fake_id9 + "\"\n"
                   "}\n");
        write_text(lib2 / "steamapps" / "appmanifest_990004.acf",
                   "\"AppState\"\n{\n"
                   "  \"appid\" \"990004\"\n"
                   "  \"name\" \"Overflow Size Test\"\n"
                   "  \"StateFlags\" \"4\"\n"
                   "  \"SizeOnDisk\" \"99999999999999999999999\"\n"
                   "  \"installdir\" \"OverflowSizeTest\"\n"
                   "}\n");
        write_text(tmp / "appcache" / "librarycache" / "990001_library_600x900.png", "fake-png");

        pc_ui::Session steam_sess;
        check(steam_sess.load_fonts(assets), "steam fixture session fonts load");
        std::string err;
        check(steam_sess.load_steam_library(tmp.string(), &err), "load_steam_library succeeds on synthetic fixture");
        check(steam_sess.steam_local_mode(), "steam_local_mode is enabled");
        check(steam_sess.all_games().size() == 4, "parsed 4 apps across 2 library folders including BOM");
        check(steam_sess.drives().size() == 2, "discovered 2 library drives");

        const pc_ui::GameEntry* g1 = nullptr;
        const pc_ui::GameEntry* g2 = nullptr;
        const pc_ui::GameEntry* g3 = nullptr;
        const pc_ui::GameEntry* g4 = nullptr;
        for (const auto& g : steam_sess.all_games()) {
            if (g.appid == 990001) g1 = &g;
            if (g.appid == 990002) g2 = &g;
            if (g.appid == 990003) g3 = &g;
            if (g.appid == 990004) g4 = &g;
        }
        check(g1 && g1->name == "Synthetic Space Quest" && g1->installed && g1->size_bytes == 2147483648ull,
              "app 990001 fields extracted accurately");
        check(g1 && g1->cover_path.find("990001_library_600x900.png") != std::string::npos,
              "app 990001 cover path discovered");
        check(g2 && g2->name == "Synthetic Harbor" && !g2->installed && g2->size_bytes == 1073741824ull,
              "app 990002 fields extracted accurately");
        check(g3 && g3->size_bytes == (std::numeric_limits<uint64_t>::max)() &&
                  g3->name.find("<steamid>") != std::string::npos &&
                  g3->install_dir.find("<steamid>") != std::string::npos,
              "app 990003 redacts SteamID64 in name and installdir via redact::steam_ids");
        check(g4 && g4->size_bytes == 0, "app 990004 ERANGE SizeOnDisk is rejected safely");
        check(!pc_ui::detail::has_move_space(1000ull << 30, (std::numeric_limits<uint64_t>::max)()),
              "has_move_space guards against uint64_t overflow");

        check(steam_sess.persona().find("7656119") == std::string::npos, "persona contains no SteamID64");
        for (const auto& g : steam_sess.all_games()) {
            check(g.no_cover && g.cover_px.empty() && g.hero_px.empty(),
                  "Steam entry without decoded image pixels uses grey-gradient no_cover");
            check(g.name.find("7656119") == std::string::npos &&
                      g.install_dir.find("7656119") == std::string::npos &&
                      g.name.find("secret_acct") == std::string::npos &&
                      g.name.find("SECRET_TOKEN") == std::string::npos,
                  "no SteamID or secret leaked into game entry or installdir");
        }
        std::vector<uint32_t> sfb;
        check(steam_sess.render(sfb) && has_non_page_pixels(sfb), "synthetic Steam library renders cleanly");
    }

    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "OK", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
