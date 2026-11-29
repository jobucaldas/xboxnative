// SPDX-License-Identifier: GPL-3.0-or-later
// Native test for the download-queue / storage screens' navigation contract
// (ui_nav.h): the sidebar entries keep their targets from any screen, the
// focus walk between the sidebar and the page's own rows wraps, and the
// queue-row status copy matches what main.cpp's row model draws. Assert-based,
// no rendering; run through tests/ui-screens.sh.
#include <cstdio>
#include <cstring>

#include "../ui_nav.h"

namespace {

int g_failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_failures;
}

}  // namespace

int main() {
    using namespace ui_nav;

    // ---- the sidebar entries the queue/storage screens hang off ----
    {
        // item 14's order plus the multi-store tabs: Profile(0), Search(1),
        // All games(2), Installed(3), Steam(4), Epic Games(5), GOG(6),
        // Amazon Games(7), Download queue(8), Storage management(9)
        check(sidebar_target(kSidebarQueue) == 8, "entry 8 opens the download queue");
        check(sidebar_target(kSidebarStorage) == 9, "entry 9 opens storage management");
        int a = kSidebarQueue;
        sidebar_move(a, true);  check(a == 9, "sidebar down 8->9 (queue -> storage)");
        sidebar_move(a, false); check(a == 8, "sidebar up 9->8");
        sidebar_move(a, true);  sidebar_move(a, true);  check(a == 0, "sidebar down wraps 9->0 (storage -> profile)");
        // the store tabs sit between Installed and the queue, so the queue is still
        // reached by walking up from storage and the tabs by walking up from the queue
        a = kSidebarQueue;
        sidebar_move(a, false); check(a == 7, "sidebar up 8->7 (queue -> Amazon Games tab)");
    }

    // ---- focus walk between the sidebar and the page rows ----
    {
        Focus f = Focus::sidebar;
        check(lateral(f, 0, false) && f == Focus::grid, "right from the sidebar focuses the rows");
        check(lateral(f, 0, true) && f == Focus::sidebar, "left from the rows returns to the sidebar");
        f = Focus::grid;
        check(!lateral(f, 3, true) && f == Focus::grid, "left inside the rows with no sidebar does nothing");
    }

    // ---- queue row copy for every download state the queue screen draws ----
    {
        check(!std::strcmp(dl_status_text(1, 40, ""), "Downloading"), "running row reads Downloading");
        check(!std::strcmp(dl_status_text(2, 100, ""), "Installed"), "finished row reads Installed");
        check(!std::strcmp(dl_status_text(3, 0, "Cannot reach Steam"), "Cannot reach Steam"),
              "failed row shows the download message");
        check(!std::strcmp(dl_status_text(4, 0, ""), "Cancelled"), "cancelled row reads Cancelled");
        check(!std::strcmp(dl_status_text(0, 0, ""), "Waiting"), "idle row reads Waiting");
        check(!std::strcmp(dl_status_text(0, 40, ""), "Queued"), "queued row reads Queued");
    }

    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "OK", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
