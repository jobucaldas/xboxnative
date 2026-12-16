// SPDX-License-Identifier: GPL-3.0-or-later
// Native smoke test for the UI toolkit (ui_theme.h, ui_canvas.h, ui_font.h, ui_glyphs.h):
// renders a 1920x1080 specimen page to a PNG and asserts the basics the later screens rely on.
// Build/run through tests/ui-render.sh; assets come from out/ui-assets (fetch-ui-assets.sh).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "ui_canvas.h"
#include "ui_font.h"
#include "ui_glyphs.h"
#include "ui_theme.h"
#include "../ui_launcher.h"   // item D15: the startup/loading and sign-in screens render here too

namespace {

int g_failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_failures;
}

// ---- minimal PNG writer: 8-bit RGBA, stored (uncompressed) deflate blocks. No dependencies.
uint32_t crc_table[256];
void crc_init() {
    for (uint32_t n = 0; n < 256; ++n) {
        uint32_t c = n;
        for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_table[n] = c;
    }
}
uint32_t crc32(const uint8_t* p, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) c = crc_table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}
void put32(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back(uint8_t(x >> 24)); v.push_back(uint8_t(x >> 16)); v.push_back(uint8_t(x >> 8)); v.push_back(uint8_t(x));
}
void chunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data) {
    put32(out, uint32_t(data.size()));
    std::vector<uint8_t> body(type, type + 4);
    body.insert(body.end(), data.begin(), data.end());
    out.insert(out.end(), body.begin(), body.end());
    put32(out, crc32(body.data(), body.size()));
}
bool write_png(const char* path, const uint32_t* px, int w, int h) {
    std::vector<uint8_t> raw;
    raw.reserve(size_t(w) * h * 4 + h);
    for (int y = 0; y < h; ++y) {
        raw.push_back(0);  // filter: none
        for (int x = 0; x < w; ++x) {
            uint32_t p = px[size_t(y) * w + x];
            raw.push_back(uint8_t(p >> 16)); raw.push_back(uint8_t(p >> 8)); raw.push_back(uint8_t(p));
            raw.push_back(uint8_t(p >> 24));
        }
    }
    std::vector<uint8_t> z{0x78, 0x01};
    size_t pos = 0;
    while (pos < raw.size()) {
        size_t n = std::min<size_t>(65535, raw.size() - pos);
        bool last = pos + n == raw.size();
        z.push_back(last ? 1 : 0);
        z.push_back(uint8_t(n)); z.push_back(uint8_t(n >> 8));
        uint16_t inv = uint16_t(~n);
        z.push_back(uint8_t(inv)); z.push_back(uint8_t(inv >> 8));
        z.insert(z.end(), raw.begin() + long(pos), raw.begin() + long(pos + n));
        pos += n;
    }
    uint32_t a = 1, b = 0;
    for (uint8_t v : raw) { a = (a + v) % 65521; b = (b + a) % 65521; }
    put32(z, (b << 16) | a);
    std::vector<uint8_t> out{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::vector<uint8_t> ihdr;
    put32(ihdr, uint32_t(w)); put32(ihdr, uint32_t(h));
    ihdr.insert(ihdr.end(), {8, 6, 0, 0, 0});  // 8-bit RGBA
    chunk(out, "IHDR", ihdr);
    chunk(out, "IDAT", z);
    chunk(out, "IEND", {});
    FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    bool ok = std::fwrite(out.data(), 1, out.size(), f) == out.size();
    return std::fclose(f) == 0 && ok;
}

bool read_file(const std::string& path, std::vector<uint8_t>& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    out.resize(size_t(n > 0 ? n : 0));
    bool ok = n > 0 && std::fread(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    return ok;
}

std::string out_dir() {
    const char* d = std::getenv("UI_RENDER_OUT");
    return d && *d ? d : "/tmp/xb51-renders";
}

}  // namespace

int main(int argc, char** argv) {
    std::string assets = argc > 1 ? argv[1] : "out/ui-assets";
    crc_init();

    std::vector<uint8_t> reg, semi, bold;
    if (!read_file(assets + "/selawk.ttf", reg) || !read_file(assets + "/selawksb.ttf", semi) ||
        !read_file(assets + "/selawkb.ttf", bold)) {
        std::fprintf(stderr, "missing fonts under %s (run src/tools/fetch-ui-assets.sh)\n", assets.c_str());
        return 2;
    }
    ui::Font font;
    bool loaded = font.load(ui::Face::Regular, reg.data(), reg.size()) &&
                  font.load(ui::Face::Semibold, semi.data(), semi.size()) &&
                  font.load(ui::Face::Bold, bold.data(), bold.size());
    check(loaded && font.ready(), "fonts load (regular/semibold/bold)");

    const int W = ui::theme::width, H = ui::theme::height;
    std::vector<uint32_t> px(size_t(W) * H, ui::theme::page);
    ui::Canvas c(px.data(), W, H, W);
    const std::string out = out_dir();
    std::string mk = "mkdir -p '" + out + "'";
    if (std::system(mk.c_str()) != 0) { std::fprintf(stderr, "cannot create %s\n", out.c_str()); return 2; }
    const std::string png = out + "/ui-smoke.png";

    // ---- assertions that need no drawing
    float w1 = font.measure(ui::Face::Regular, 24, "Megabonk");
    float w2 = font.measure(ui::Face::Regular, 24, "Megabonk Deluxe");
    check(w2 > w1 && w1 > 0, "measure is monotonic in length");
    check(font.measure(ui::Face::Bold, 24, "Megabonk") > font.measure(ui::Face::Regular, 24, "Megabonk"),
          "bold is wider than regular");
    check(font.measure(ui::Face::Regular, 48, "Megabonk") > w1 * 1.8f, "measure scales with pixel size");
    check(font.measure(ui::Face::Regular, 24, "Caf\xC3\xA9 \xE2\x9C\x93") > 0, "UTF-8 decodes");
    std::string long_name = "The Legend of a Very Long Steam Game Name: Definitive Edition";
    std::string ell = font.ellipsize(ui::Face::Regular, 22, long_name, 168);
    check(font.measure(ui::Face::Regular, 22, ell) <= 168 && ell != long_name, "ellipsize fits the width");
    check(font.ellipsize(ui::Face::Regular, 22, "Hades", 168) == "Hades", "ellipsize leaves short text alone");
    auto lines = font.wrap(ui::Face::Regular, 24, "A long description that has to wrap across several lines inside a card.",
                           300);
    check(lines.size() > 1, "wrap produces multiple lines");
    bool wrap_fits = true;
    for (const auto& l : lines) wrap_fits = wrap_fits && font.measure(ui::Face::Regular, 24, l) <= 300;
    check(wrap_fits, "every wrapped line fits the width");

    // ---- specimen page
    c.fill(ui::theme::page);
    c.fill_round_rect(ui::rect(32, 32, 411, 1016), ui::theme::radiusPanel, ui::theme::panel);

    // type scale, all three faces
    using namespace ui::theme;
    float y = 96;
    const ui::theme::Type scale[] = {title, screenTitle, section, tab, cardLabel, button, panelHeading, sidebar, body, tile,
                              toastTitle, hintText, smallText, caption, micro, badge};
    const char* names[] = {"title 44/600", "screenTitle 56/600", "section 32/600", "tab 32/400", "cardLabel 32/400",
                           "button 30/600", "panelHeading 26/600", "sidebar 24/400", "body 24/400", "tile 22/400",
                           "toastTitle 22/600", "hintText 20/400", "small 19/400", "caption 18/400", "micro 16/400",
                           "badge 15/700"};
    for (size_t i = 0; i < sizeof(scale) / sizeof(scale[0]); ++i) {
        ui::Face f = scale[i].weight >= 700 ? ui::Face::Bold : scale[i].weight >= 600 ? ui::Face::Semibold : ui::Face::Regular;
        float lh = font.line_height(f, float(scale[i].px));
        font.draw(c, ui::Face::Regular, 16, 524, y + lh * 0.5f, names[i], textMuted);
        font.draw(c, f, float(scale[i].px), 700, y, "Library \xE2\x80\x94 42", text);
        y += lh + 2;
    }

    // wrapped paragraph in a card
    const float card_y = y + 16;
    c.fill_round_rect(ui::rect(524, card_y, 560, 140), radiusCard, card);
    font.draw_wrapped(c, ui::Face::Regular, 24, 548, card_y + 40, 512,
                      "A deck-building roguelike where every run rewrites the rules. Wraps to the card width and "
                      "ellipsizes when it runs out of lines.",
                      text2, 3);

    // rounded rects, focus ring, donut
    float bx = 1120, by = 96;
    c.fill_round_rect(ui::rect(bx, by, 256, 80), radiusControl, accent);
    c.stroke_round_rect(ui::rect(bx, by, 256, 80), radiusControl, 1, accentEdge, ui::Align::Inside);
    font.draw(c, ui::Face::Semibold, 30, bx + 40, by + 52, "PLAY", onAccent);
    c.stroke_round_rect(ui::rect(bx - ringOffset, by - ringOffset, 256 + ringOffset * 2, 80 + ringOffset * 2),
                        radiusControl + ringRadiusDelta, ringWidth, focus);
    c.fill_round_rect(ui::rect(bx, by + 120, 80, 80), radiusControl, controlDark);
    ui::glyphs::trash(c, ui::rect(bx + 28, by + 148, 24, 24), icon, 2);
    c.fill_round_rect(ui::rect(bx + 96, by + 120, 80, 80), radiusControl, controlDark);
    ui::glyphs::cloud(c, ui::rect(bx + 120, by + 148, 28, 20), icon, 2);
    c.fill_round_rect(ui::rect(bx + 192, by + 120, 80, 80), radiusControl, controlDark);
    ui::glyphs::cog(c, ui::rect(bx + 215, by + 143, 34, 34), icon, 2);

    float dcx = bx + 56, dcy = by + 300;
    c.fill_donut(dcx, dcy, 28, 5, 0, ui::kTau, track);
    c.fill_donut(dcx, dcy, 28, 5, -ui::kPi * 0.5f, ui::kTau * 0.62f, accent);
    font.draw(c, ui::Face::Regular, 16, dcx - 16, dcy + 5, "62%", textDim);
    c.fill_round_rect(ui::rect(dcx + 64, dcy - 4, 456, 8), 4, track);
    c.fill_round_rect(ui::rect(dcx + 64, dcy - 4, 456 * 0.43f, 8), 4, accent);

    // controller glyphs
    float gx = 1120, gy = 560;
    const char letters[4] = {'A', 'B', 'X', 'Y'};
    for (int i = 0; i < 4; ++i) {
        ui::glyphs::face_button(c, gx + 20 + i * 56, gy, 40, letters[i], font, glyph, glyphLabel);
        ui::glyphs::face_button(c, gx + 20 + i * 56, gy + 64, 40, letters[i], font, buttonA, onAccent);
    }
    ui::glyphs::menu(c, gx + 244, gy, 26, glyph, 0xFFC8C8C8);
    ui::glyphs::view(c, gx + 300, gy, 26, glyph, 2);
    float hint_x = gx, hint_y = gy + 120;
    hint_x += ui::glyphs::prompt(c, hint_x, hint_y, font, 'A', "Select", 26, glyph, glyphLabel, hint, 20) + 34;
    hint_x += ui::glyphs::prompt(c, hint_x, hint_y, font, 'B', "Back", 26, glyph, glyphLabel, hint, 20) + 34;
    ui::glyphs::prompt(c, hint_x, hint_y, font, 'Y', "Sort", 26, glyph, glyphLabel, hint, 20);

    // scrim + sheet over a card
    c.fill_round_rect(ui::rect(1120, 760, 704, 240), radiusCard, card);
    font.draw(c, ui::Face::Semibold, 26, 1148, 806, "Delete this game?", text);
    ui::Canvas::Clip saved = c.clip();
    c.set_clip(ui::rect(1120, 780, 704, 240));
    c.fill_rect_alpha(1120, 780, 704, 240, scrim, scrimAlpha);
    c.set_clip(saved);
    c.fill_round_rect(ui::rect(1240, 840, 464, 120), radiusCard, panel);
    font.draw(c, ui::Face::Regular, 22, 1264, 884, "The dimmed card shows through the scrim.", textDim);
    c.fill_round_rect(ui::rect(1264, 904, 160, 40), radiusControl, controlDark);
    font.draw(c, ui::Face::Semibold, 20, 1290, 931, "Cancel", text2);

    // image blit with a rounded mask, from a synthetic gradient
    const int iw = 168, ih = 252;
    std::vector<uint32_t> art(size_t(iw) * ih);
    for (int yy = 0; yy < ih; ++yy)
        for (int xx = 0; xx < iw; ++xx) {
            unsigned r = unsigned(24 + xx * 200 / iw), g = unsigned(60 + yy * 150 / ih), b = unsigned(90 + (xx + yy) * 120 / (iw + ih));
            art[size_t(yy) * iw + xx] = ui::theme::argb(255, r, g, b);
        }
    ui::Image img{art.data(), iw, ih, iw};
    const float img_y = card_y + 164;
    c.draw_image(img, ui::rect(524, img_y, 112, 168), ui::Fit::Cover, radiusTile);
    c.draw_image(img, ui::rect(660, img_y, 112, 168), ui::Fit::Cover, 0);
    c.draw_image(img, ui::rect(796, img_y, 112, 168), ui::Fit::Contain, radiusTile);

    // sidebar sample: selected row, active bar, storage donut
    c.fill_round_rect(ui::rect(64, 264, 347, 64), radiusControl, control);
    c.fill_rect(64 + 347 + 18, 264, 6, 64, accent);
    font.draw(c, ui::Face::Regular, 24, 96, 306, "All games", text);
    font.draw(c, ui::Face::Regular, 24, 64, 1000, "Storage", text2);

    // ---- pixel assertions
    auto at = [&](int xx, int yy) { return px[size_t(yy) * W + xx]; };
    check(at(33, 33) == page, "rounded rect corner pixel is page colour");
    check(at(200, 500) == panel, "rounded rect centre pixel is panel colour");
    check(at(1120 + 128, 96 + 40) == accent, "primary button centre is the accent green");
    // focus ring: 3px band 6px outside the button, centred on the ring rect's edge
    check(at(int(1120 - ringOffset), 96 + 40) == focus, "focus ring pixel is white");
    check(at(int(1120 - ringOffset - ringWidth - 3), 96 + 40) == page, "outside the focus ring is page colour");
    // scrim: black at 140/255 over the card leaves ~45% of the card colour
    uint32_t dimmed = at(1160, 820);
    unsigned dim_r = (dimmed >> 16) & 0xFF;
    check(dim_r >= 12 && dim_r <= 18, "scrim dims the card by the expected alpha");
    check(at(524, int(img_y)) == page, "image blit honours the rounded mask");
    check(at(660 + 56, int(img_y) + 84) != page, "unmasked image blit covers its centre");

    // ---- text coverage: the title band must contain near-white pixels
    int white = 0;
    for (int yy = 60; yy < 130; ++yy)
        for (int xx = 524; xx < 900; ++xx)
            if (((at(xx, yy) >> 16) & 0xFF) > 200) ++white;
    check(white > 200, "text renders (title band has white coverage)");
    // anti-aliasing: the title band must also contain intermediate greys
    int grey = 0;
    for (int yy = 60; yy < 130; ++yy)
        for (int xx = 524; xx < 900; ++xx) {
            unsigned v = (at(xx, yy) >> 16) & 0xFF;
            if (v > 30 && v < 200) ++grey;
        }
    check(grey > 100, "text is anti-aliased (intermediate greys present)");

    // glyph letters sit in the middle of their disc: ink bbox centre within 0.75px, both axes
    for (char letter : {'A', 'B', 'X', 'Y'}) {
        const int D = 26; std::vector<uint32_t> buf(D * D, 0xFF000000u);
        ui::Canvas gc(buf.data(), D, D, D);
        ui::glyphs::face_button(gc, D * 0.5f, D * 0.5f, float(D), letter, font, 0xFFFFFFFFu, 0xFF000000u);
        int x0 = D, y0 = D, x1 = -1, y1 = -1;
        for (int y = 0; y < D; ++y) for (int x = 0; x < D; ++x) {
            const float dx = x + 0.5f - D * 0.5f, dy = y + 0.5f - D * 0.5f;
            if (dx * dx + dy * dy > 9.0f * 9.0f) continue;   // inside the disc, away from its edge
            if ((buf[y * D + x] & 0xFF) < 128) { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
        }
        const float cx = (x0 + x1 + 1) * 0.5f, cy = (y0 + y1 + 1) * 0.5f;
        char msg[64]; std::snprintf(msg, sizeof msg, "glyph %c letter is centred in its disc", letter);
        check(x1 >= 0 && std::fabs(cx - D * 0.5f) <= 0.75f && std::fabs(cy - D * 0.5f) <= 0.75f, msg);
    }
    // ---- item D15: the startup/loading splash and the sign-in screen, in the
    // same design language (page background, panel card, accent-green
    // indeterminate bar, one status line, a hint bar). Rendered here so the
    // suite covers the full-screen states the launcher shows before the library.
    {
        std::vector<uint32_t> spx(size_t(W) * H, ui::theme::page);
        ui::Canvas sc(spx.data(), W, H, W);
        ui_launcher::StartupVM st;
        st.status = "Signing in to Steam";
        st.detail = "This can take a few seconds";
        st.phase = 0.25f;
        ui_launcher::draw_startup(sc, font, st);
        const std::string sp = out + "/ui-startup.png";
        check(write_png(sp.c_str(), spx.data(), W, H), "startup splash PNG written");
        std::printf("render: %s\n", sp.c_str());
        auto sat = [&](int xx, int yy) { return spx[size_t(yy) * W + xx]; };
        check(sat(600, 320) == ui::theme::panel, "startup: the card is panel");
        // the mark is a donut r 21..26 around (960, 376): probe its left band
        check(sat(937, 376) == ui::theme::accent, "startup: the mark is the accent green");
        // the indeterminate bar: accent segment left of the track's centre at phase .25
        int bar = 0;
        for (int xx = 720; xx < 1200; ++xx) if (sat(xx, 568) == ui::theme::accent) ++bar;
        check(bar > 100, "startup: the indeterminate bar draws an accent segment");
        check(sat(850, 571) == ui::theme::accent && sat(1190, 571) == ui::theme::track,
              "startup: the segment slides along the track");
        // failure state: danger status, no bar, an A Retry hint
        std::vector<uint32_t> fpx(size_t(W) * H, ui::theme::page);
        ui::Canvas fc(fpx.data(), W, H, W);
        ui_launcher::StartupVM ft;
        ft.status = "Could not load your games";
        ft.detail = "Press A to retry, or check boot.log";
        ft.failed = true;
        ui_launcher::draw_startup(fc, font, ft);
        const std::string fp = out + "/ui-startup-failed.png";
        check(write_png(fp.c_str(), fpx.data(), W, H), "startup failure PNG written");
        std::printf("render: %s\n", fp.c_str());
        int danger = 0, barfail = 0, hints = 0;
        for (int yy = 400; yy < 620; ++yy)
            for (int xx = 600; xx < 1320; ++xx) {
                if (fpx[size_t(yy) * W + xx] == ui::theme::danger) ++danger;
                if (fpx[size_t(yy) * W + xx] == ui::theme::accent) ++barfail;
            }
        for (int yy = int(ui_launcher::kHintBandTop); yy < H; ++yy)
            for (int xx = 0; xx < W; ++xx) if (fpx[size_t(yy) * W + xx] == ui::theme::glyph) ++hints;
        check(danger > 100, "startup: the failure status is the danger colour");
        check(barfail == 0, "startup: no progress bar while failed");
        check(hints > 0, "startup: the failure state draws its hint bar");
        // sign-in still renders (the QR screen shares the design language)
        std::vector<uint32_t> qpx(size_t(W) * H, ui::theme::page);
        ui::Canvas qc(qpx.data(), W, H, W);
        ui_launcher::SignVM sv;
        sv.source = "Steam";
        ui_launcher::draw_signin(qc, font, sv);
        const std::string qp = out + "/ui-signin.png";
        check(write_png(qp.c_str(), qpx.data(), W, H), "sign-in PNG written");
        std::printf("render: %s\n", qp.c_str());
        check(qpx[size_t(560) * W + 500] == 0xFFFFFFFF, "sign-in: the QR card stays white");
    }

    bool wrote = write_png(png.c_str(), px.data(), W, H);
    check(wrote, "PNG written");
    if (wrote) std::printf("render: %s\n", png.c_str());

    // ---- regression checks: U+2026 ellipsis, font kerning/cache, AA shapes ----
    {
        // U+2026 in Selawik has a clipped glyf header; shape bounds must render all 3 dots
        auto measure_dots = [&](ui::Face face, float size, int& clusters, int& span_w) {
            const int BW = 128, BH = 128;
            std::vector<uint32_t> buf(size_t(BW) * BH, 0xFF000000u);
            ui::Canvas gc(buf.data(), BW, BH, BW);
            font.draw(gc, face, size, 16.0f, 80.0f, "\xE2\x80\xA6", 0xFFFFFFFFu);
            int x0 = BW, x1 = -1;
            clusters = 0;
            bool in_run = false;
            for (int x = 0; x < BW; ++x) {
                bool col = false;
                for (int y = 0; y < BH; ++y)
                    if ((buf[size_t(y) * BW + x] & 0xFFu) > 20u) { col = true; break; }
                if (col) {
                    x0 = std::min(x0, x);
                    x1 = std::max(x1, x);
                    if (!in_run) { ++clusters; in_run = true; }
                } else {
                    in_run = false;
                }
            }
            span_w = x1 >= x0 ? (x1 - x0 + 1) : 0;
        };
        auto dot_width = [&](ui::Face face, float size) {
            const int BW = 128, BH = 128;
            std::vector<uint32_t> buf(size_t(BW) * BH, 0xFF000000u);
            ui::Canvas gc(buf.data(), BW, BH, BW);
            font.draw(gc, face, size, 16.0f, 80.0f, ".", 0xFFFFFFFFu);
            int x0 = BW, x1 = -1;
            for (int x = 0; x < BW; ++x)
                for (int y = 0; y < BH; ++y)
                    if ((buf[size_t(y) * BW + x] & 0xFFu) > 20u) { x0 = std::min(x0, x); x1 = std::max(x1, x); }
            return x1 >= x0 ? (x1 - x0 + 1) : 0;
        };
        int c_reg = 0, w_reg = 0, c_semi = 0, w_semi = 0;
        measure_dots(ui::Face::Regular, 32.0f, c_reg, w_reg);
        measure_dots(ui::Face::Semibold, 32.0f, c_semi, w_semi);
        const int dw_reg = dot_width(ui::Face::Regular, 32.0f);
        const int dw_semi = dot_width(ui::Face::Semibold, 32.0f);
        check(c_reg == 3 && w_reg > dw_reg * 2, "ellipsis (Regular 32px) renders 3 distinct dots > 2x period width");
        check(c_semi == 3 && w_semi > dw_semi * 2, "ellipsis (Semibold 32px) renders 3 distinct dots > 2x period width");

        // Cache key bit packing at px >= 64 must not collide between faces
        auto ink_pixels = [&](ui::Face face, float size) {
            const int BW = 128, BH = 128;
            std::vector<uint32_t> buf(size_t(BW) * BH, 0xFF000000u);
            ui::Canvas gc(buf.data(), BW, BH, BW);
            font.draw(gc, face, size, 16.0f, 96.0f, "H", 0xFFFFFFFFu);
            int sum = 0;
            for (uint32_t p : buf) if ((p & 0xFFu) > 20u) ++sum;
            return sum;
        };
        check(ink_pixels(ui::Face::Bold, 72.0f) > ink_pixels(ui::Face::Regular, 72.0f),
              "glyph cache distinguishes faces at px >= 64 (no bit overlap)");

        // Kerning pairs use glyph indices (not Unicode codepoints) across measure, draw, and string_ink_box
        std::vector<uint8_t> kern_reg = reg;
        const int ntables = (int(kern_reg[4]) << 8) | int(kern_reg[5]);
        for (int i = 0; i < ntables; ++i) {
            uint8_t* rec = kern_reg.data() + 12 + i * 16;
            if (std::memcmp(rec, "GPOS", 4) == 0) {
                std::memcpy(rec, "kern", 4);
                const uint32_t off = uint32_t(kern_reg.size());
                const uint32_t len = 24u;
                rec[8] = uint8_t(off >> 24); rec[9] = uint8_t(off >> 16); rec[10] = uint8_t(off >> 8); rec[11] = uint8_t(off);
                rec[12] = uint8_t(len >> 24); rec[13] = uint8_t(len >> 16); rec[14] = uint8_t(len >> 8); rec[15] = uint8_t(len);
                // Selawik glyph index: 'A'=2, 'V'=100 (distinct from codepoints 65, 86)
                const uint16_t kern_tbl[12] = {0, 1, 0, 20, 1, 1, 6, 0, 0, 2, 100, uint16_t(int16_t(-200))};
                for (uint16_t w : kern_tbl) { kern_reg.push_back(uint8_t(w >> 8)); kern_reg.push_back(uint8_t(w)); }
                break;
            }
        }
        ui::Font kfont;
        check(kfont.load(ui::Face::Regular, kern_reg.data(), kern_reg.size()), "kerned test font loads");
        const float m_av = kfont.measure(ui::Face::Regular, 48.0f, "AV");
        const float m_a = kfont.measure(ui::Face::Regular, 48.0f, "A");
        const float m_v = kfont.measure(ui::Face::Regular, 48.0f, "V");
        check(m_av < m_a + m_v - 2.0f, "measure applies glyph-index pair kerning (AV)");
        std::vector<uint32_t> kbuf(size_t(200) * 80, 0xFF000000u);
        ui::Canvas kc(kbuf.data(), 200, 80, 200);
        const float d_av = kfont.draw(kc, ui::Face::Regular, 48.0f, 10.0f, 60.0f, "AV", 0xFFFFFFFFu);
        check(std::fabs(d_av - m_av) < 0.05f, "draw advance matches measure with glyph-index pair kerning");
        float ix0 = 0, iy0 = 0, ix1 = 0, iy1 = 0;
        const bool got_ink = kfont.string_ink_box(ui::Face::Regular, 48.0f, "AV", ix0, iy0, ix1, iy1);
        check(got_ink && ix1 < m_a + m_v - 2.0f, "string_ink_box applies glyph-index pair kerning");
    }

    {
        // stroke_circle cardinal extrema are never clipped into octagons
        const int S = 64;
        std::vector<uint32_t> buf(size_t(S) * S, 0xFF000000u);
        ui::Canvas sc(buf.data(), S, S, S);
        sc.stroke_circle(32.5f, 32.5f, 20.0f, 6.0f, 0xFFFFFFFFu, ui::Align::Center);
        auto at_s = [&](int x, int y) { return buf[size_t(y) * S + x]; };
        // Outer edge is at radius + half = 23 from (32.5, 32.5): solid at 10..54, AA at 9 and 55
        check(at_s(32, 10) == 0xFFFFFFFFu && at_s(32, 54) == 0xFFFFFFFFu &&
              at_s(10, 32) == 0xFFFFFFFFu && at_s(54, 32) == 0xFFFFFFFFu &&
              (at_s(32, 9) & 0xFFu) > 100u && (at_s(32, 55) & 0xFFu) > 100u &&
              (at_s(9, 32) & 0xFFu) > 100u && (at_s(55, 32) & 0xFFu) > 100u,
              "stroke_circle Align::Center reaches full outer cardinal extrema");

        // Align::Outside (radius 16, width 6 -> outer 22 from (32.5, 32.5)): solid at 11..53, AA at 10 and 54
        buf.assign(size_t(S) * S, 0xFF000000u);
        sc.stroke_circle(32.5f, 32.5f, 16.0f, 6.0f, 0xFFFFFFFFu, ui::Align::Outside);
        check(at_s(32, 11) == 0xFFFFFFFFu && at_s(32, 53) == 0xFFFFFFFFu &&
              at_s(11, 32) == 0xFFFFFFFFu && at_s(53, 32) == 0xFFFFFFFFu &&
              (at_s(32, 10) & 0xFFu) > 100u && (at_s(32, 54) & 0xFFu) > 100u,
              "stroke_circle Align::Outside reaches full outer cardinal extrema");

        // fill_circle with fractional center preserves cardinal AA pixels
        buf.assign(size_t(S) * S, 0xFF000000u);
        sc.fill_circle(32.5f, 32.5f, 10.0f, 0xFFFFFFFFu);
        check((at_s(22, 32) & 0xFFu) > 80u && (at_s(42, 32) & 0xFFu) > 80u &&
              (at_s(32, 22) & 0xFFu) > 80u && (at_s(32, 42) & 0xFFu) > 80u,
              "fill_circle fractional center preserves cardinal AA edge");

        // fill_round_rect edge AA coverage (not inverted), thin sliver (no double blend), alpha < 255
        buf.assign(size_t(S) * S, 0xFF000000u);
        sc.fill_round_rect(ui::rect(10.2f, 10.0f, 20.6f, 20.0f), 4.0f, 0xFFFFFFFFu);
        const unsigned left_edge = at_s(10, 20) & 0xFFu;
        const unsigned right_edge = at_s(30, 20) & 0xFFu;
        check(left_edge >= 190u && left_edge <= 220u && right_edge >= 190u && right_edge <= 220u,
              "fill_round_rect horizontal edge coverage uses inside overlap, not outside");
        // Rounded corner row coverage decreases monotonically outward
        check((at_s(12, 10) & 0xFFu) >= (at_s(11, 10) & 0xFFu) &&
              (at_s(11, 10) & 0xFFu) >= (at_s(10, 10) & 0xFFu),
              "fill_round_rect corner row AA is monotonic");

        // Thin sliver (solid0 >= solid1) blends once with true overlap
        buf.assign(size_t(S) * S, 0xFF000000u);
        sc.fill_round_rect(ui::rect(10.2f, 10.0f, 0.5f, 10.0f), 0.1f, 0xFFFFFFFFu);
        const unsigned sliver = at_s(10, 15) & 0xFFu;
        check(sliver >= 115u && sliver <= 140u, "fill_round_rect thin sliver computes exact overlap once");

        // Translucent fill_round_rect composites to opaque 0xFF alpha
        buf.assign(size_t(S) * S, 0xFFFFFFFFu);
        sc.fill_round_rect(ui::rect(10.0f, 10.0f, 40.0f, 40.0f), 8.0f, ui::theme::argb(180, 0, 0, 0));
        bool all_opaque = true;
        for (uint32_t p : buf) if ((p >> 24) != 0xFFu) { all_opaque = false; break; }
        const unsigned mid_v = at_s(30, 30) & 0xFFu;
        check(all_opaque && mid_v >= 70u && mid_v <= 80u,
              "fill_round_rect with alpha < 255 composites cleanly into opaque pixels");
    }

    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "OK", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
