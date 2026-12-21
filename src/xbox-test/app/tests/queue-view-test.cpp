// SPDX-License-Identifier: GPL-3.0-or-later
// Native unit tests for queue_view.h (queue rows, sidebar download block, storage game rows).
#include "../queue_view.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace {

struct G { std::string name; uint64_t bytes; };

std::string name_of(uint32_t id) { return id == 7 ? "Seven" : ""; }

void fraction() {
    assert(queue_view::download_fraction(5, 0) == 0.0);
    assert(queue_view::download_fraction(50, 100) == 0.5);
    assert(queue_view::download_fraction(300, 100) == 3.0);   // unclamped, like the old inline code
}

void queue_rows() {
    // idle: no rows at all
    assert(queue_view::build_queue_rows(0, 0, 0, 0, "", "", {}, name_of).empty());

    // running job leads, waiting ids follow as "Queued"
    auto rows = queue_view::build_queue_rows(9, 1, 0.25, 2097152.0, "Nine", "", {7, 8}, name_of);
    assert(rows.size() == 3);
    assert(rows[0].appid == 9 && rows[0].busy && rows[0].pct == 0.25f);
    assert(rows[0].name == app_models::display_title(9, "Nine"));
    assert(rows[0].status.find("25%") != std::string::npos);
    assert(rows[0].status.find("2.0 MB/s") != std::string::npos);
    assert(rows[1].appid == 7 && !rows[1].busy && rows[1].pct == 0.0f && rows[1].status == "Queued");
    assert(rows[1].name == app_models::display_title(7, "Seven"));
    assert(rows[2].name == app_models::display_title(8, ""));

    // finished job with an app id keeps a row, shows the status text, no progress
    rows = queue_view::build_queue_rows(9, 3, 0.9, 1.0, "Nine", "Cannot reach Steam", {}, name_of);
    assert(rows.size() == 1 && !rows[0].busy && rows[0].pct == 0.0f && rows[0].status == "Cannot reach Steam");

    // finished state without an app id is hidden, waiting rows still show
    rows = queue_view::build_queue_rows(0, 2, 1.0, 0, "", "Installed", {7}, name_of);
    assert(rows.size() == 1 && rows[0].appid == 7);
}

void sidebar_download() {
    auto idle = queue_view::build_sidebar_download(0, 9, "Nine", 10, 20, 1048576.0);
    assert(idle.name.empty() && idle.status.empty() && idle.pct == 0.0f);
    auto done = queue_view::build_sidebar_download(2, 9, "Nine", 20, 20, 1048576.0);
    assert(done.name.empty() && done.status.empty());

    auto run = queue_view::build_sidebar_download(1, 9, "Nine", 10, 40, 1572864.0);
    assert(run.name == app_models::display_title(9, "Nine"));
    assert(run.pct == 0.25f);
    assert(run.status == "1.5 MB/s");

    auto unknown_total = queue_view::build_sidebar_download(1, 9, "Nine", 10, 0, 0.0);
    assert(unknown_total.pct == 0.0f && unknown_total.status == "0.0 MB/s");
    auto over = queue_view::build_sidebar_download(1, 9, "Nine", 50, 40, 0.0);
    assert(over.pct == 1.0f);   // the sidebar bar clamps
}

void storage_rows() {
    std::vector<G> none;
    auto rows = queue_view::build_storage_game_rows(none, true, 0);
    assert(rows.size() == 1 && rows[0].name == "Use for new installs" && rows[0].size.empty() && rows[0].focused);

    std::vector<G> games{{"Alpha", 1073741824ull}, {"Beta", 0}};
    rows = queue_view::build_storage_game_rows(games, true, 2);
    assert(rows.size() == 3);
    assert(!rows[0].focused && !rows[1].focused && rows[2].focused);
    assert(rows[1].name == "Alpha" && rows[1].size == storage_roots::size_text(1073741824ull));
    assert(rows[2].size == storage_roots::size_text(0));
    assert(!rows[1].size.empty());

    // focus outside the grid, or a selection past the end, focuses nothing
    rows = queue_view::build_storage_game_rows(games, false, 1);
    for (const auto& r : rows) assert(!r.focused);
    rows = queue_view::build_storage_game_rows(games, true, 9);
    for (const auto& r : rows) assert(!r.focused);
    rows = queue_view::build_storage_game_rows(games, true, -1);
    for (const auto& r : rows) assert(!r.focused);
}

}  // namespace

int main() {
    fraction();
    queue_rows();
    sidebar_download();
    storage_rows();
    std::puts("queue-view-test: ok");
    return 0;
}
