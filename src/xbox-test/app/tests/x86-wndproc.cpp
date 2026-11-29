// SPDX-License-Identifier: GPL-3.0-or-later
// x86 stage 4: runs the 32-bit window/WndProc fixture (x86-wndproc/fixture-wndproc.c)
// against a recording host and checks what crossed the guest/host boundary. The host
// here is a fake record layer, not Play's u32c: native windows are plain numbers, and
// DefWindowProcW answers wParam ^ lParam so the fixture can tell its own answer from
// the guest's. Usage: x86-wndproc <fixture-wndproc.exe>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include "../host/x86/x86_play.h"
using namespace x86;
static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); } } while (0)

struct Posted { uintptr_t hwnd; uint32_t message, wp, lp, time; int32_t x, y; };
struct Created { std::u16string cls, title; uint32_t style, ex_style; int32_t x, y, cx, cy; uintptr_t native; };
struct DefCall { uintptr_t hwnd; uint32_t message, wp, lp; };
int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: x86-wndproc <fixture-wndproc.exe>\n"); return 2; }
    std::ifstream f(argv[1], std::ios::binary);
    if (!f) { std::printf("FAIL cannot open %s\n", argv[1]); return 2; }
    std::vector<uint8_t> file{std::istreambuf_iterator<char>(f), {}};
    std::vector<Posted> queue; std::vector<Created> created; std::vector<uintptr_t> destroyed; std::vector<DefCall> defaults;
    std::vector<std::u16string> classes;
    uintptr_t next_native = 0x1000;
    auto r = x86::run_image(file, "x86-wndproc.exe", "x86-wndproc.exe", nullptr, nullptr, 50'000'000, nullptr, false, nullptr, nullptr,
        [&](x86::Host& host) {
            host.register_window_class = [&](const std::u16string& name) { classes.push_back(name); return true; };
            host.create_window = [&](const x86::Host::WindowCreate& q) -> uintptr_t {
                created.push_back({q.class_name, q.title, q.style, q.ex_style, int32_t(q.x), int32_t(q.y), int32_t(q.width), int32_t(q.height), next_native});
                return next_native++;
            };
            host.destroy_window = [&](uintptr_t hwnd) { destroyed.push_back(hwnd); return true; };
            host.window_call = [&](x86::Host::WindowCall& q) {
                if (q.name == "PostMessageW") {
                    queue.push_back({q.args[0], uint32_t(q.args[1]), uint32_t(q.args[2]), uint32_t(q.args[3]), 0, 0, 0});
                    q.result = 1; q.supported = true; return;
                }
                if (q.name == "PeekMessageW" || q.name == "GetMessageW") {  // the route peeks, then removes through the real call
                    auto it = std::find_if(queue.begin(), queue.end(), [&](const Posted& m) { return !q.args[1] || m.hwnd == q.args[1]; });
                    q.result = it == queue.end() ? 0 : 1; q.supported = true;
                    if (it != queue.end()) {
                        q.output.resize(sizeof(Posted)); std::memcpy(q.output.data(), &*it, sizeof(Posted));
                        if (q.args[4] & 1) queue.erase(it);
                    }
                    return;
                }
                if (q.name == "DefWindowProcW") {
                    defaults.push_back({q.args[0], uint32_t(q.args[1]), uint32_t(q.args[2]), uint32_t(q.args[3])});
                    q.result = uint32_t(q.args[2]) ^ uint32_t(q.args[3]); q.supported = true; return;
                }
                q.result = 0; q.supported = false;
            };
        });
    std::printf("play: loaded=%d finished=%d exit=%u imports=%u bound=%u\n", r.loaded ? 1 : 0, r.finished ? 1 : 0, r.exit_code, r.imports, r.bound);
    for (const auto& u : r.unresolved) std::printf("play: unresolved %s\n", u.c_str());
    if (!r.fault.empty()) std::printf("play: fault kind=%s eip=0x%08x %s\n", r.fault_kind.c_str(), r.fault_eip, r.fault.c_str());
    if (!r.finished || r.exit_code != 42 || !r.fault.empty() || !r.unresolved.empty()) {
        if (r.finished && (r.exit_code & 0xC0000000u) == 0x40000000u)
            std::printf("x86-wndproc: FIRST FAIL id=%u line=%u\n", r.exit_code & 0xFFFFu, (r.exit_code >> 16) & 0x3FFFu);
        else std::printf("x86-wndproc: FIRST FAIL id=unavailable (fixture did not return an encoded check failure)\n");
        return 1;
    }
    std::printf("play: wndproc fixture ran to exit 42\n");
    // The host side of the same run: classes, windows and what was (not) handed to the native DefWindowProc.
    CHECK(classes.size() == 2 && classes[0] == u"X86WndProcFixture" && classes[1] == u"X86ClobberWnd");
    CHECK(created.size() == 4);  // main, clobber, and the two vetoed windows
    if (created.size() == 4) {
        CHECK(created[0].cls == u"X86WndProcFixture" && created[0].title == u"Fixture Title");
        CHECK(created[0].style == 0x00CF0000u && created[0].ex_style == 0x40000u);  // WS_OVERLAPPEDWINDOW, WS_EX_APPWINDOW
        CHECK(created[0].x == 10 && created[0].y == 20 && created[0].cx == 300 && created[0].cy == 200);
        CHECK(created[1].cls == u"X86ClobberWnd");
    }
    // Windows created then vetoed by their WndProc are destroyed on the host, and the main window by the guest.
    CHECK(destroyed.size() == 4);
    if (created.size() == 4 && destroyed.size() == 4) {
        CHECK(destroyed[0] == created[2].native && destroyed[1] == created[3].native);
        CHECK(destroyed[2] == created[0].native && destroyed[3] == created[1].native);
    }
    // Only the explicit WM_USER+5 forward reaches the native DefWindowProc: creation and destruction
    // notices carry guest pointers and are answered on the guest side.
    CHECK(defaults.size() == 1 && defaults[0].message == 0x0405u && defaults[0].wp == 0xAAAAu && defaults[0].lp == 0x5555u);
    CHECK(queue.empty());
    std::printf("x86-wndproc: host checks=%d failed=%d\n", checks, failures);
    return failures ? 1 : 0;
}
