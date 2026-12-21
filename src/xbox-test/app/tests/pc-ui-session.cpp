// SPDX-License-Identifier: GPL-3.0-or-later
// Pure SDL-free offline unit and render test for pc_ui_session.h
// Exercises all launcher screens, overlays, scripted navigation, synthetic
// VDF/ACF parsing (never touching real Steam paths), pixel diversity, and PNG output

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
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

// ---- layout / rendering invariant helpers (section 11) ----

constexpr int kW = pc_ui::kWidth;
constexpr int kH = pc_ui::kHeight;

uint32_t px_at(const std::vector<uint32_t>& fb, int x, int y) { return fb[size_t(y) * size_t(kW) + size_t(x)]; }

int chan_spread(uint32_t p) {
    const int r = int((p >> 16) & 0xFF), g = int((p >> 8) & 0xFF), b = int(p & 0xFF);
    return std::max({r, g, b}) - std::min({r, g, b});
}

double rel_lum(uint32_t p) {
    auto lin = [](int v) {
        const double s = v / 255.0;
        return s <= 0.03928 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * lin(int((p >> 16) & 0xFF)) + 0.7152 * lin(int((p >> 8) & 0xFF)) + 0.0722 * lin(int(p & 0xFF));
}

double contrast(uint32_t a, uint32_t b) {
    const double la = rel_lum(a), lb = rel_lum(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

// Rows [y0,y1) x columns [x0,x1) all equal to the page colour.
bool region_is_page(const std::vector<uint32_t>& fb, int x0, int y0, int x1, int y1) {
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            if (px_at(fb, x, y) != ui::theme::page) return false;
    return true;
}

struct Bbox { int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1; };

Bbox content_bbox(const std::vector<uint32_t>& fb, int w, int h) {
    Bbox b;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (fb[size_t(y) * size_t(w) + size_t(x)] != ui::theme::page) {
                b.x0 = std::min(b.x0, x); b.x1 = std::max(b.x1, x);
                b.y0 = std::min(b.y0, y); b.y1 = std::max(b.y1, y);
            }
    return b;
}

// Box-average down / nearest up, the two ways a host presents the fixed 1920x1080 canvas.
std::vector<uint32_t> present_at(const std::vector<uint32_t>& src, int w, int h) {
    std::vector<uint32_t> out(size_t(w) * size_t(h));
    if (w >= kW) {
        const int k = w / kW;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) out[size_t(y) * size_t(w) + size_t(x)] = px_at(src, x / k, y / k);
        return out;
    }
    const int num = kW, den = w;  // 1920/1280 = 3/2
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const int sx0 = x * num / den, sx1 = std::max(sx0 + 1, (x + 1) * num / den);
            const int sy0 = y * num / den, sy1 = std::max(sy0 + 1, (y + 1) * num / den);
            int r = 0, g = 0, b = 0, n = 0;
            for (int sy = sy0; sy < sy1 && sy < kH; ++sy)
                for (int sx = sx0; sx < sx1 && sx < kW; ++sx) {
                    const uint32_t p = px_at(src, sx, sy);
                    r += int((p >> 16) & 0xFF); g += int((p >> 8) & 0xFF); b += int(p & 0xFF); ++n;
                }
            out[size_t(y) * size_t(w) + size_t(x)] =
                0xFF000000u | (uint32_t(r / n) << 16) | (uint32_t(g / n) << 8) | uint32_t(b / n);
        }
    }
    return out;
}

// Render into a buffer with padding columns and trailing rows filled with a canary; any draw
// that lands outside the 1920x1080 view (negative size, bad clip, overflow) disturbs it.
bool render_guarded(pc_ui::Session& s, std::vector<uint32_t>& fb) {
    constexpr int pad = 64, extra = 8;
    constexpr uint32_t canary = 0xDEADBEEFu;
    const int stride = kW + pad;
    std::vector<uint32_t> buf(size_t(stride) * size_t(kH + extra), canary);
    if (!s.render(buf.data(), kW, kH, stride)) return false;
    bool guard_ok = true;
    for (int y = 0; y < kH + extra && guard_ok; ++y) {
        for (int x = (y < kH ? kW : 0); x < stride; ++x) {
            if (buf[size_t(y) * size_t(stride) + size_t(x)] != canary) { guard_ok = false; break; }
        }
    }
    fb.assign(size_t(kW) * size_t(kH), 0);
    for (int y = 0; y < kH; ++y)
        std::copy(buf.begin() + size_t(y) * size_t(stride), buf.begin() + size_t(y) * size_t(stride) + size_t(kW),
                  fb.begin() + size_t(y) * size_t(kW));
    return guard_ok;
}

bool sidebar_to(pc_ui::Session& s, int target) {
    if (!s.dispatch("b")) return false;
    for (int i = 0; i < 16 && s.sidebar_index() != target; ++i)
        if (!s.dispatch(s.sidebar_index() < target ? "down" : "up")) return false;
    return s.sidebar_index() == target;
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

    // 11. Layout and rendering invariants across screens and presented viewports
    {
        using Case = std::pair<const char*, std::function<bool(pc_ui::Session&)>>;
        const std::vector<Case> cases = {
            {"library grid", [](pc_ui::Session&) { return true; }},
            {"sidebar", [](pc_ui::Session& q) { return q.dispatch("b") && q.focus() == ui_nav::Focus::sidebar; }},
            {"sort popup", [](pc_ui::Session& q) { return q.dispatch("up") && q.dispatch("a") && q.sort_open(); }},
            {"filters panel", [](pc_ui::Session& q) {
                 return q.dispatch("up") && q.dispatch("right") && q.dispatch("a") && q.filters_open(); }},
            {"search", [](pc_ui::Session& q) {
                 return sidebar_to(q, ui_nav::kSidebarSearch) && q.dispatch("a") && q.dispatch("text:ha") &&
                        q.search_open(); }},
            {"accounts", [](pc_ui::Session& q) {
                 return sidebar_to(q, ui_nav::kSidebarProfile) && q.dispatch("a") && q.accounts_open(); }},
            {"signin qr", [](pc_ui::Session& q) {
                 for (int i = 0; i < 5; ++i) if (!q.dispatch("rb")) return false;
                 return q.dispatch("a") && q.screen() == pc_ui::Screen::SignIn; }},
            {"detail", [](pc_ui::Session& q) { return q.dispatch("a") && q.screen() == pc_ui::Screen::Detail; }},
            {"queue", [](pc_ui::Session& q) {
                 return sidebar_to(q, ui_nav::kSidebarQueue) && q.dispatch("a") && q.screen() == pc_ui::Screen::Queue; }},
            {"storage", [](pc_ui::Session& q) {
                 return sidebar_to(q, ui_nav::kSidebarStorage) && q.dispatch("a") &&
                        q.screen() == pc_ui::Screen::Storage; }},
            {"settings", [](pc_ui::Session& q) {
                 return q.dispatch("guide") && q.dispatch("right") && q.dispatch("right") && q.guide_tab() == 2; }},
        };
        struct Vp { int w, h; };
        const Vp viewports[] = {{1280, 720}, {1920, 1080}, {3840, 2160}};

        for (const auto& cs : cases) {
            pc_ui::Session s1;
            s1.load_fonts(assets);
            const bool reached = cs.second(s1);
            check(reached, (std::string("reach screen: ") + cs.first).c_str());
            std::vector<uint32_t> f1;
            const bool guard_ok = render_guarded(s1, f1);
            check(guard_ok, (std::string("no draw outside the canvas (canary intact): ") + cs.first).c_str());
            check(has_non_page_pixels(f1), (std::string("non-blank frame: ") + cs.first).c_str());

            // identical session + inputs render identically
            pc_ui::Session s2;
            s2.load_fonts(assets);
            cs.second(s2);
            std::vector<uint32_t> f2;
            s2.render(f2);
            check(hash_frame(f1) == hash_frame(f2), (std::string("deterministic render: ") + cs.first).c_str());

            const Bbox b1 = content_bbox(f1, kW, kH);
            check(b1.x1 >= b1.x0 && b1.x0 >= 0 && b1.x1 < kW && b1.y0 >= 0 && b1.y1 < kH,
                  (std::string("content bbox inside canvas: ") + cs.first).c_str());
            for (const Vp& vp : viewports) {
                const auto scaled = present_at(f1, vp.w, vp.h);
                const Bbox b = content_bbox(scaled, vp.w, vp.h);
                const double k = double(vp.w) / double(kW);
                const double tol = 2.0 * std::max(1.0, k);
                const bool ok = vp.w * 9 == vp.h * 16 && b.x1 >= b.x0 &&
                                std::fabs(b.x0 - b1.x0 * k) <= tol && std::fabs(b.x1 - (b1.x1 + 1) * k) <= tol + k &&
                                std::fabs(b.y0 - b1.y0 * k) <= tol && std::fabs(b.y1 - (b1.y1 + 1) * k) <= tol + k;
                check(ok, (std::string("16:9 presentation keeps content bounds at ") + std::to_string(vp.w) + "x" +
                           std::to_string(vp.h) + ": " + cs.first).c_str());
            }
        }

        // Cover fallback: plain greyscale vertical gradient, no colourful placeholder motif.
        {
            pc_ui::Session s;
            s.load_fonts(assets);
            std::vector<uint32_t> fb;
            s.render(fb);
            int tiles_checked = 0;
            bool grey = true, rows_flat = true, gradient_down = true;
            for (int i = 0; i < int(s.visible_games().size()); ++i) {
                const ui::Rect g = ui_launcher::grid_tile(i, s.grid_top());
                if (g.y < ui_launcher::kGridClipTop || g.y + g.h > ui_launcher::kGridClipY) continue;
                ++tiles_checked;
                const int x0 = int(g.x) + 16, x1 = int(g.x + g.w) - 16;
                // above the label scrim (55% of height) and below the badge row
                const int y0 = int(g.y) + 50, y1 = int(g.y + g.h * 0.5f);
                int prev_l = 255;
                for (int y = y0; y < y1; ++y) {
                    const uint32_t first = px_at(fb, x0, y);
                    for (int x = x0; x < x1; ++x) {
                        const uint32_t p = px_at(fb, x, y);
                        if (chan_spread(p) > 2) grey = false;
                        if (p != first) rows_flat = false;
                    }
                    const int l = int(first & 0xFF);
                    if (l > prev_l) gradient_down = false;
                    prev_l = l;
                }
            }
            check(tiles_checked >= 5, "fallback tiles sampled in the visible grid");
            check(grey, "fallback tile pixels are neutral grey (no saturated colour)");
            check(rows_flat, "fallback tile rows are uniform across x (no circle/motif placeholder)");
            check(gradient_down, "fallback tile gradient only darkens downward");
        }

        // Grid geometry: tiles positive-sized, non-overlapping, gutters stay empty (no text overflow),
        // selection always inside the scroll window, deterministic return from every excursion.
        {
            pc_ui::Session s;
            s.load_fonts(assets);
            bool tiles_ok = true;
            for (int top = 0; top < 4; ++top) {
                for (int i = 0; i < 20; ++i) {
                    const ui::Rect a = ui_launcher::grid_tile(i, top);
                    if (a.w <= 0 || a.h <= 0 || a.x < 0 || a.x + a.w > kW) tiles_ok = false;
                    for (int j = i + 1; j < 20; ++j) {
                        const ui::Rect b = ui_launcher::grid_tile(j, top);
                        if (a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h) tiles_ok = false;
                    }
                }
            }
            check(tiles_ok, "grid tile rects are positive, on-canvas and never overlap");

            const int n = int(s.visible_games().size());
            bool gutters_clean = true, sel_visible = true, bounds_ok = true;
            std::vector<uint32_t> fb;
            for (int step = 0; step < n + 4; ++step) {
                s.render(fb);
                const ui::Rect sel = ui_launcher::grid_tile(s.grid_sel(), s.grid_top());
                if (sel.y < ui_launcher::kGridClipTop || sel.y + sel.h > ui_launcher::kGridClipY) sel_visible = false;
                if (s.grid_sel() < 0 || s.grid_sel() >= n || s.grid_top() < 0) bounds_ok = false;
                for (int i = 0; i < n; ++i) {
                    const ui::Rect g = ui_launcher::grid_tile(i, s.grid_top());
                    if (g.y < ui_launcher::kGridClipTop || g.y + g.h > ui_launcher::kGridClipY) continue;
                    if (i % ui_launcher::kGridCols == ui_launcher::kGridCols - 1) continue;
                    const int gx0 = int(g.x + g.w) + 12, gx1 = int(g.x + ui_launcher::kTilePitchX) - 12;
                    if (!region_is_page(fb, gx0, int(g.y) + 8, gx1, int(g.y + g.h) - 8)) gutters_clean = false;
                }
                s.dispatch(step % 2 ? "right" : "down");
            }
            check(gutters_clean, "inter-tile gutters stay empty (labels/rings never spill out of tiles)");
            check(sel_visible, "selected tile stays fully inside the grid clip window while scrolling");
            check(bounds_ok, "grid_sel/grid_top stay in bounds while walking the grid");
            for (int i = 0; i < n + 8; ++i) s.dispatch("down");
            const int bottom = s.grid_sel();
            check(bottom >= 0 && bottom < n, "spamming down never leaves the grid");
            for (int i = 0; i < n + 8; ++i) s.dispatch("up");
            check(s.header_focus() >= 0 || s.grid_sel() == 0, "spamming up ends on header or first tile");
            check(s.grid_top() == 0, "scroll offset returns to top after walking back up");
        }

        // Sidebar and content column never bleed into each other.
        {
            pc_ui::Session s;
            s.load_fonts(assets);
            std::vector<uint32_t> fb;
            s.dispatch("b");
            s.render(fb);
            check(region_is_page(fb, int(ui_launcher::kSidebarX + ui_launcher::kSidebarW) + 12, 240,
                                 int(ui_launcher::kGridX) - 12, int(ui_launcher::kGridClipY)),
                  "gutter between sidebar and content is empty with sidebar focused");
            check(region_is_page(fb, 0, 0, int(ui_launcher::kSidebarX), kH),
                  "left margin outside sidebar is empty");
        }

        // Focus contrast: the focused tile gets a ring that is legible against the page; unfocused has none.
        {
            check(contrast(ui::theme::text, ui::theme::page) >= 7.0, "primary text contrast on page >= 7:1");
            check(contrast(ui::theme::text2, ui::theme::page) >= 7.0, "secondary text contrast on page >= 7:1");
            check(contrast(ui::theme::textDim, ui::theme::page) >= 4.5, "dim text contrast on page >= 4.5:1");
            check(contrast(ui::theme::text2, ui::theme::control) >= 4.5, "text on control pill >= 4.5:1");
            check(contrast(ui::theme::onAccent, ui::theme::accent) >= 4.5, "label on accent button >= 4.5:1");
            pc_ui::Session s;
            s.load_fonts(assets);
            std::vector<uint32_t> focused, unfocused;
            s.render(focused);
            s.dispatch("b");
            s.render(unfocused);
            const ui::Rect g = ui_launcher::grid_tile(0, 0);
            double best_focus = 0.0, best_unfocus = 0.0;
            const int ry = int(g.y + g.h * 0.5f);
            for (int x = int(g.x) - 12; x < int(g.x) - 1; ++x) {
                best_focus = std::max(best_focus, contrast(px_at(focused, x, ry), ui::theme::page));
                best_unfocus = std::max(best_unfocus, contrast(px_at(unfocused, x, ry), ui::theme::page));
            }
            check(best_focus >= 3.0, "focused tile ring has >= 3:1 contrast against the page");
            check(best_unfocus < 1.05, "unfocused tile has no ring");
        }

        // Detail page: primary and icon controls stay separated and inside their lane.
        {
            pc_ui::Session s;
            s.load_fonts(assets);
            std::vector<uint32_t> fb;
            check(s.dispatch("a") && s.screen() == pc_ui::Screen::Detail, "detail opens for control layout");
            s.render(fb);
            // primary 64..320, icons start at 336: the 16px gap holds neither fill
            check(px_at(fb, 200, 420) != px_at(fb, 328, 420), "primary fill ends before the icon column");
            check(px_at(fb, 376, 424) != px_at(fb, 328, 424), "first icon button sits inside its own lane");
            check(chan_spread(px_at(fb, 328, 424)) <= 2, "gap between primary and icon buttons is neutral");
        }

        // Navigation round-trips are consistent and deterministic.
        {
            auto trip = [&](pc_ui::Session& s) {
                std::vector<std::string> log;
                auto rec = [&](const char* k) {
                    s.dispatch(k);
                    log.push_back(std::to_string(int(s.screen())) + ":" + std::to_string(int(s.focus())) + ":" +
                                  std::to_string(s.grid_sel()) + ":" + std::to_string(s.grid_top()) + ":" +
                                  std::to_string(s.sidebar_index()) + ":" + std::to_string(s.header_focus()));
                };
                for (const char* k : {"right", "down", "left", "up", "down", "left", "right", "up", "right", "down",
                                      "a", "b", "left", "right", "up", "down", "b", "b", "down", "up"})
                    rec(k);
                return log;
            };
            pc_ui::Session a, b;
            a.load_fonts(assets);
            b.load_fonts(assets);
            check(trip(a) == trip(b), "scripted navigation round-trip is deterministic across sessions");

            pc_ui::Session s;
            s.load_fonts(assets);
            s.dispatch("right"); s.dispatch("down");
            const int sel0 = s.grid_sel(), top0 = s.grid_top();
            check(s.dispatch("left") && s.dispatch("left") && s.focus() == ui_nav::Focus::sidebar,
                  "grid left edge reaches the sidebar");
            check(s.dispatch("right") && s.focus() == ui_nav::Focus::grid && s.grid_sel() >= 0,
                  "right from sidebar returns to grid");
            s.dispatch("up");
            if (s.header_focus() >= 0) check(s.dispatch("down") && s.focus() == ui_nav::Focus::grid,
                                            "down from header returns to grid");
            check(s.dispatch("a") && s.screen() == pc_ui::Screen::Detail, "grid to detail");
            const int detail_game = s.grid_sel();
            check(s.dispatch("b") && s.screen() == pc_ui::Screen::Library && s.grid_sel() == detail_game,
                  "detail back keeps the grid selection");
            (void)sel0; (void)top0;

            // Queue / storage / settings focus and scroll bounds
            check(sidebar_to(s, ui_nav::kSidebarQueue) && s.dispatch("a") && s.screen() == pc_ui::Screen::Queue,
                  "open queue for bounds walk");
            bool qb = true;
            for (int i = 0; i < 20; ++i) { s.dispatch(i < 10 ? "down" : "up"); if (s.queue_sel() < 0 || s.queue_sel() > int(s.queue_count()) + 1) qb = false; }
            check(qb, "queue selection stays within rows");
            check(s.dispatch("b") && s.screen() == pc_ui::Screen::Library, "queue back to library");
            check(sidebar_to(s, ui_nav::kSidebarStorage) && s.dispatch("a") && s.screen() == pc_ui::Screen::Storage,
                  "open storage for bounds walk");
            bool sb = true;
            for (int i = 0; i < 20; ++i) { s.dispatch(i < 10 ? "down" : "up"); if (s.storage_drive_sel() < 0 || s.storage_drive_sel() >= int(s.drives().size())) sb = false; }
            check(sb, "storage drive selection stays within drives");
            check(s.dispatch("b") && s.screen() == pc_ui::Screen::Library, "storage back to library");
            check(s.dispatch("guide") && s.dispatch("right") && s.dispatch("right") && s.guide_tab() == 2, "open settings tab");
            bool gb = true;
            for (int i = 0; i < 24; ++i) { s.dispatch(i < 12 ? "down" : "up"); if (s.guide_sel() < 0 || s.guide_tab() != 2) gb = false; }
            check(gb, "settings row selection stays on the settings tab");
            check(s.dispatch("guide") && !s.guide_open(), "settings closes");
        }

        // Sort transitions keep selection valid and the frame in bounds.
        {
            pc_ui::Session s;
            s.load_fonts(assets);
            std::vector<uint32_t> fb;
            bool ok = true;
            for (int mode = 0; mode < ui_launcher::kSortOptionCount; ++mode) {
                ok = ok && s.dispatch("up") && s.dispatch("a") && s.sort_open();
                const int cur = s.sort_mode();
                for (int d = 0; d < (mode - cur + ui_launcher::kSortOptionCount) % ui_launcher::kSortOptionCount; ++d)
                    s.dispatch("down");
                ok = ok && s.dispatch("a") && !s.sort_open() && s.sort_mode() == mode;
                ok = ok && render_guarded(s, fb) && has_non_page_pixels(fb);
                ok = ok && s.grid_sel() >= 0 && s.grid_sel() < int(s.visible_games().size());
                s.dispatch("down");
            }
            check(ok, "every sort mode applies, renders in bounds and keeps a valid selection");
        }
    }

    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "OK", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
