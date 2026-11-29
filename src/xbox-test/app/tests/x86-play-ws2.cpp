// SPDX-License-Identifier: GPL-3.0-or-later
// End-to-end Win64 host + i686 guest Winsock2 forwarder test under Wine.
#include <cstdio>
#include <fstream>
#include <iterator>
#include <vector>
#include "../host/x86/x86_play.h"

#if defined(_WIN32)
static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); } } while (0)

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("x86-play-ws2: missing guest executable path\n");
        return 1;
    }
    std::ifstream in(argv[1], std::ios::binary);
    std::vector<uint8_t> file{std::istreambuf_iterator<char>(in), {}};
    CHECK(!file.empty());

    unsigned opened = 0, closed = 0;
    auto r = x86::run_image(file, "x86-play-ws2-guest.exe", "x86-play-ws2-guest.exe",
                            nullptr, nullptr, 50000000ull, nullptr, false, nullptr, nullptr,
                            [&](x86::Host& h) {
                                h.socket_call = [&](x86::Host::SocketCall& q) {
                                    x86::play_socket_call(q);
                                    if ((q.kind == x86::Host::SocketCall::Kind::Socket ||
                                         q.kind == x86::Host::SocketCall::Kind::Accept) &&
                                        q.result == 0 && q.socket != ~uintptr_t(0)) {
                                        ++opened;
                                    } else if (q.kind == x86::Host::SocketCall::Kind::CloseSocket && q.result == 0) {
                                        ++closed;
                                    }
                                };
                            });
    CHECK(r.loaded);
    CHECK(r.fault.empty());
    CHECK(r.unresolved.empty());
    CHECK(r.finished && r.exit_code == 0);
    // Guest created 5 sockets (listen, client, accept, udp1, udp2), closed 4 explicitly, and leaked 1 for SocketGuard.
    CHECK(opened == 5 && closed == 5);
    std::printf("x86-play-ws2: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
#else
int main() {
    std::printf("x86-play-ws2: Windows/Wine only\n");
    return 0;
}
#endif
