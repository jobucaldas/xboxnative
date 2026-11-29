// SPDX-License-Identifier: GPL-3.0-or-later
// Focused guest Winsock ordinal and XInput ordinal contract test.
#include <cstdio>
#include <initializer_list>
#include "../host/x86/x86_guest.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

int main() {
    Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W); mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    ThunkTable table; Host host; Registry reg; Guest guest(mem, host, reg); guest.cur_teb = 0x1000;
    bool xinput_called = false; host.xinput_call = [&](Host::XInputCall& q) { if (q.kind == Host::XInputCall::Kind::GetCapabilitiesEx) { q.result = 0; q.output.assign(32, 0xab); return; } xinput_called = q.kind == Host::XInputCall::Kind::GetState && q.index == 1; q.result = 1167; };
    guest.register_all(); Cpu cpu(mem, table); cpu.reg[ESP] = 0x2f000; cpu.fs_base = guest.cur_teb;
    struct Route { unsigned ordinal; const char* name; unsigned argc; } routes[] = {
        {1,"accept",3}, {101,"WSAAsyncSelect",4}, {11,"inet_addr",1}, {111,"WSAGetLastError",0}, {112,"WSASetLastError",1},
        {115,"WSAStartup",2}, {116,"WSACleanup",0}, {12,"inet_ntoa",1}, {13,"listen",2}, {14,"ntohl",1},
        {15,"ntohs",1}, {151,"__WSAFDIsSet",2}, {16,"recv",4}, {17,"recvfrom",6}, {18,"select",5}, {19,"send",4},
        {2,"bind",3}, {20,"sendto",6}, {21,"setsockopt",5}, {22,"shutdown",2}, {23,"socket",3}, {3,"closesocket",1},
        {4,"connect",3}, {5,"getpeername",3}, {51,"gethostbyaddr",3}, {52,"gethostbyname",1}, {57,"gethostname",2},
        {6,"getsockname",3}, {7,"getsockopt",5}, {8,"htonl",1}, {9,"htons",1},
    };
    for (const auto& route : routes) {
        auto it = reg.map.find({"ws2_32.dll", Registry::key_sym(route.name)}); CHECK(it != reg.map.end());
        if (it != reg.map.end()) CHECK(it->second.argc == route.argc && it->second.conv == Conv::Stdcall);
        auto ordinal = reg.ordinals.find({"ws2_32.dll", uint16_t(route.ordinal)});
        CHECK(ordinal != reg.ordinals.end() && ordinal->second == Registry::key_sym(route.name));
    }
    CHECK(reg.map.count({"ws2_32.dll", "#111"}) && reg.map.count({"ws2_32.dll", "#112"}) &&
          reg.map.count({"ws2_32.dll", "#115"}) && reg.map.count({"ws2_32.dll", "#116"}));
    auto call = [&](const char* dll, const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
        unsigned index = 0; for (uint32_t value : args) mem.w32(cpu.reg[ESP] + 4 + 4 * index++, value);
        return reg.map.at({dll, Registry::key_sym(name)}).fn(cpu);
    };
    CHECK(call("ws2_32.dll", "htons", {0x1234}) == 0x3412); CHECK(call("ws2_32.dll", "ntohs", {0x3412}) == 0x1234);
    CHECK(call("ws2_32.dll", "htonl", {0x12345678u}) == 0x78563412u); CHECK(call("ws2_32.dll", "ntohl", {0x78563412u}) == 0x12345678u);
    CHECK(call("ws2_32.dll", "WSASetLastError", {10035u}) == 0 && call("ws2_32.dll", "WSAGetLastError", {}) == 10035u);
    mem.write_bytes(0x5000, "127.0.0.1", 10); CHECK(call("ws2_32.dll", "inet_addr", {0x5000}) == 0x0100007fu);
    mem.write_bytes(0x5020, "255.255.255.255", 16); CHECK(call("ws2_32.dll", "inet_addr", {0x5020}) == 0xffffffffu);
    mem.write_bytes(0x5040, "0x7f.1", 7); CHECK(call("ws2_32.dll", "inet_addr", {0x5040}) == 0x0100007fu);
    mem.write_bytes(0x5060, "256.0.0.1", 10); CHECK(call("ws2_32.dll", "inet_addr", {0x5060}) == 0xffffffffu);
    guest.set_last_error(0); CHECK(call("ws2_32.dll", "inet_addr", {0}) == 0xffffffffu && guest.last_error() == 10014u);
    CHECK(call("ws2_32.dll", "socket", {2, 1, 6}) == uint32_t(-1) && guest.last_error() == 10045);
    CHECK(call("ws2_32.dll", "inet_ntoa", {0}) == 0 && guest.last_error() == 10045);

    // Host-backed Winsock forwarder contract: 64-bit native socket handle table, memory checks, select, HOSTENT, cleanup.
    {
        const uintptr_t kNativeListen = uintptr_t(0x123456789abcdef0ull);
        const uintptr_t kNativeClient = uintptr_t(0xfedcba9876543210ull);
        unsigned closed_count = 0;
        bool recv_reached_host = false, msgsize_mode = false;
        unsigned socket_host_calls = 0, last_recvfrom_cap = ~0u;
        bool last_recvfrom_has_addr = false;
        host.socket_call = [&](Host::SocketCall& q) {
            ++socket_host_calls;
            q.supported = true;
            switch (q.kind) {
            case Host::SocketCall::Kind::Startup: q.result = 0; q.data.assign(400, 0); break;
            case Host::SocketCall::Kind::Cleanup: q.result = 0; break;
            case Host::SocketCall::Kind::Socket: q.socket = kNativeListen; q.result = 0; break;
            case Host::SocketCall::Kind::CloseSocket:
                if (q.socket != kNativeListen && q.socket != kNativeClient) { q.result = -1; q.last_error = 10038; break; }
                ++closed_count; q.result = 0; break;
            case Host::SocketCall::Kind::Bind:
            case Host::SocketCall::Kind::Connect:
            case Host::SocketCall::Kind::Listen:
            case Host::SocketCall::Kind::Shutdown:
            case Host::SocketCall::Kind::SetSockOpt:
                q.result = (q.socket == kNativeListen) ? 0 : -1;
                if (q.result < 0) q.last_error = 10038;
                break;
            case Host::SocketCall::Kind::Accept:
                if (q.socket != kNativeListen) { q.result = -1; q.last_error = 10038; break; }
                q.socket = kNativeClient; q.result = 0;
                if (q.has_addr) { q.addr = {2, 0, 0x1f, 0x90, 127, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0}; q.args[0] = 16; }
                break;
            case Host::SocketCall::Kind::Send:
            case Host::SocketCall::Kind::SendTo:
                q.result = int(q.data.size());
                break;
            case Host::SocketCall::Kind::Recv:
                recv_reached_host = true;
                if (msgsize_mode) { q.data = {'t', 'r'}; q.result = -1; q.last_error = 10040; break; }
                if (q.socket != kNativeClient) { q.result = -1; q.last_error = 10038; break; }
                q.data = {'p', 'o', 'n', 'g'}; q.result = 4;
                break;
            case Host::SocketCall::Kind::RecvFrom:
                last_recvfrom_has_addr = q.has_addr; last_recvfrom_cap = q.args[2];
                if (msgsize_mode) {
                    q.data = {'t', 'r'}; q.result = -1; q.last_error = 10040;
                    if (q.has_addr) { q.addr = {2, 0, 0x20, 0x01, 127, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0}; q.args[2] = 16; }
                    break;
                }
                if (q.socket != kNativeListen) { q.result = -1; q.last_error = 10038; break; }
                q.data = {'u', 'd', 'p'}; q.result = 3;
                if (q.has_addr) { q.addr = {2, 0, 0x20, 0x01, 127, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0}; q.args[2] = 16; }
                break;
            case Host::SocketCall::Kind::GetSockOpt:
                q.data = {1, 0, 0, 0}; q.args[2] = 4; q.result = 0;
                break;
            case Host::SocketCall::Kind::IoctlSocket:
                q.args[1] = 123; q.result = 0;
                break;
            case Host::SocketCall::Kind::GetSockName:
            case Host::SocketCall::Kind::GetPeerName:
                q.addr = {2, 0, 0x12, 0x34, 127, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0}; q.args[0] = 16; q.result = 0;
                break;
            case Host::SocketCall::Kind::GetHostName:
                q.name = "xbox-mock-host"; q.result = 0;
                break;
            case Host::SocketCall::Kind::Select:
                CHECK(q.has_timeout && q.timeout_sec == 1 && q.timeout_usec == 500);
                CHECK(q.read_fds.size() == 1 && q.read_fds[0] == kNativeListen);
                q.result = 1;
                break;
            case Host::SocketCall::Kind::InetNtoa:
                q.name = (q.args[0] == 0x0100007fu) ? "127.0.0.1" : "0.0.0.0"; q.result = 0;
                break;
            case Host::SocketCall::Kind::GetHostByName:
            case Host::SocketCall::Kind::GetHostByAddr:
                q.name = "localhost"; q.host_aliases = {"loopback"}; q.host_addrtype = 2; q.host_length = 4;
                q.host_addrs = {{127, 0, 0, 1}}; q.result = 0;
                break;
            default:
                q.supported = false;
                break;
            }
        };

        const uint32_t s_listen = call("ws2_32.dll", "socket", {2, 1, 6});
        CHECK(s_listen != 0 && s_listen != 0xffffffffu);
        uintptr_t resolved = 0;
        CHECK(host.lookup_socket(s_listen, resolved) && resolved == kNativeListen);

        // Pre-validate writable guest memory BEFORE recv invokes host.
        mem.map(0x60000, 0x1000, PROT_R);
        guest.set_last_error(0);
        CHECK(call("ws2_32.dll", "recv", {s_listen, 0x60000, 4, 0}) == 0xffffffffu && guest.last_error() == 10014u);
        CHECK(!recv_reached_host);

        const uint32_t sa = 0x5100, salen = 0x5120;
        mem.w32(salen, 16);
        const uint32_t s_client = call("ws2_32.dll", "accept", {s_listen, sa, salen});
        CHECK(s_client != 0 && s_client != 0xffffffffu && s_client != s_listen);
        CHECK(mem.r32(salen) == 16 && mem.r8(sa + 4) == 127 && mem.r8(sa + 7) == 1);

        const uint32_t rx = 0x5200;
        CHECK(call("ws2_32.dll", "recv", {s_client, rx, 16, 0}) == 4 && mem.read_bytes(rx, 4) == std::vector<uint8_t>({'p', 'o', 'n', 'g'}));
        CHECK(call("ws2_32.dll", "recvfrom", {s_listen, rx, 16, 0, 0, 0}) == 3 && mem.read_bytes(rx, 3) == std::vector<uint8_t>({'u', 'd', 'p'}));
        mem.w32(salen, 16);
        CHECK(call("ws2_32.dll", "recvfrom", {s_listen, rx, 16, 0, sa, salen}) == 3 && mem.r32(salen) == 16 && mem.r8(sa + 2) == 0x20);

        // WSAEMSGSIZE still delivers the truncated prefix (and the sender address for recvfrom) while failing the call.
        msgsize_mode = true;
        mem.write_bytes(rx, "\0\0\0\0", 4); mem.w32(salen, 16);
        guest.set_last_error(0);
        CHECK(call("ws2_32.dll", "recv", {s_client, rx, 2, 0}) == 0xffffffffu && guest.last_error() == 10040u && mem.r8(rx) == 't' && mem.r8(rx + 1) == 'r');
        mem.write_bytes(rx, "\0\0\0\0", 4); mem.w32(salen, 16); mem.w8(sa + 2, 0);
        guest.set_last_error(0);
        CHECK(call("ws2_32.dll", "recvfrom", {s_listen, rx, 2, 0, sa, salen}) == 0xffffffffu && guest.last_error() == 10040u &&
              mem.r8(rx) == 't' && mem.r8(rx + 1) == 'r' && mem.r32(salen) == 16 && mem.r8(sa + 2) == 0x20);
        msgsize_mode = false;
        // A non-null `from` with zero capacity reaches the host as has_addr with capacity 0 (so Winsock can answer WSAEFAULT).
        mem.w32(salen, 0);
        CHECK(call("ws2_32.dll", "recvfrom", {s_listen, rx, 16, 0, sa, salen}) == 3 && last_recvfrom_has_addr && last_recvfrom_cap == 0);

        // A read-only page fails every read+write precheck (fromlen, optlen, argp, fd_set) before the host is called.
        {
            const unsigned before_ro = socket_host_calls;
            auto efault = [&](const char* name, std::initializer_list<uint32_t> args) {
                guest.set_last_error(0);
                return call("ws2_32.dll", name, args) == 0xffffffffu && guest.last_error() == 10014u;
            };
            mem.w32(salen, 16);
            CHECK(efault("accept", {s_listen, sa, 0x60000}));
            CHECK(efault("recvfrom", {s_listen, rx, 16, 0, sa, 0x60000}));
            CHECK(efault("getsockopt", {s_listen, 0xffffu, 4u, 0x5300, 0x60000}));
            CHECK(efault("ioctlsocket", {s_listen, 0x4004667fu, 0x60000}));
            CHECK(efault("select", {0, 0x60000, 0, 0, 0}));
            CHECK(socket_host_calls == before_ro);
        }

        // SO_BSP_STATE carries native pointers: refused with WSAENOPROTOOPT without reaching the host.
        {
            const unsigned before_bsp = socket_host_calls;
            mem.w32(0x5310, 64); guest.set_last_error(0);
            CHECK(call("ws2_32.dll", "getsockopt", {s_listen, 0xffffu, 0x1009u, 0x5300, 0x5310}) == 0xffffffffu && guest.last_error() == 10042u);
            CHECK(socket_host_calls == before_bsp);
        }

        const uint32_t optval = 0x5300, optlen = 0x5310, argp = 0x5320, hbuf = 0x5340;
        mem.w32(optlen, 4); mem.w32(optval, 0);
        CHECK(call("ws2_32.dll", "getsockopt", {s_listen, 0xffffu, 4u, optval, optlen}) == 0 && mem.r32(optval) == 1 && mem.r32(optlen) == 4);
        mem.w32(argp, 1);
        CHECK(call("ws2_32.dll", "ioctlsocket", {s_listen, 0x4004667fu, argp}) == 0 && mem.r32(argp) == 123);
        CHECK(call("ws2_32.dll", "gethostname", {hbuf, 32}) == 0 && mem.read_cstr(hbuf, 32) == "xbox-mock-host");

        const uint32_t fds = 0x5400, tv = 0x5420;
        mem.w32(fds, 1); mem.w32(fds + 4, s_listen);
        mem.w32(tv, 1); mem.w32(tv + 4, 500);
        CHECK(call("ws2_32.dll", "__WSAFDIsSet", {s_listen, fds}) == 1 && call("ws2_32.dll", "__WSAFDIsSet", {s_client, fds}) == 0);
        CHECK(call("ws2_32.dll", "select", {0, fds, 0, 0, tv}) == 1 && mem.r32(fds) == 1 && mem.r32(fds + 4) == s_listen);
        mem.w32(fds, 0);
        guest.set_last_error(0); CHECK(call("ws2_32.dll", "select", {0, fds, 0, 0, 0}) == 0xffffffffu && guest.last_error() == 10022u);
        mem.w32(fds, 1); mem.w32(fds + 4, 0xdeadbeefu);
        guest.set_last_error(0); CHECK(call("ws2_32.dll", "select", {0, fds, 0, 0, 0}) == 0xffffffffu && guest.last_error() == 10038u);

        const uint32_t ntoa_ptr = call("ws2_32.dll", "inet_ntoa", {0x0100007fu});
        CHECK(ntoa_ptr != 0 && mem.read_cstr(ntoa_ptr, 32) == "127.0.0.1");
        // Each guest thread gets its own result buffer, so two threads' inet_ntoa results never overwrite each other.
        {
            const uint32_t saved_tid = mem.r32(guest.cur_teb + 0x24);
            mem.w32(guest.cur_teb + 0x24, 0xAAA1u); const uint32_t t1 = call("ws2_32.dll", "inet_ntoa", {0x0100007fu});
            mem.w32(guest.cur_teb + 0x24, 0xAAA2u); const uint32_t t2 = call("ws2_32.dll", "inet_ntoa", {0u});
            CHECK(t1 && t2 && t1 != t2 && mem.read_cstr(t1, 32) == "127.0.0.1" && mem.read_cstr(t2, 32) == "0.0.0.0");
            mem.w32(guest.cur_teb + 0x24, 0xAAA1u); CHECK(call("ws2_32.dll", "inet_ntoa", {0x0100007fu}) == t1);
            mem.w32(guest.cur_teb + 0x24, saved_tid);
        }
        mem.write_bytes(0x5500, "localhost", 10);
        const uint32_t he = call("ws2_32.dll", "gethostbyname", {0x5500});
        CHECK(he != 0 && mem.read_cstr(mem.r32(he), 32) == "localhost" && mem.r(he + 8, 2) == 2 && mem.r(he + 10, 2) == 4);
        const uint32_t alias_ptr = mem.r32(mem.r32(he + 4));
        CHECK(alias_ptr != 0 && mem.read_cstr(alias_ptr, 32) == "loopback");
        const uint32_t addr_ptr = mem.r32(mem.r32(he + 12));
        CHECK(addr_ptr != 0 && mem.r32(addr_ptr) == 0x0100007fu);
        mem.w32(0x5520, 0x0100007fu);
        const uint32_t he_rev = call("ws2_32.dll", "gethostbyaddr", {0x5520, 4, 2});
        CHECK(he_rev != 0 && mem.read_cstr(mem.r32(he_rev), 32) == "localhost");

        // Closing one socket removes it from the handle table; close_open_sockets closes remaining ones.
        CHECK(call("ws2_32.dll", "closesocket", {s_client}) == 0 && closed_count == 1 && !host.lookup_socket(s_client, resolved));
        guest.set_last_error(0);
        CHECK(call("ws2_32.dll", "closesocket", {s_client}) == 0xffffffffu && guest.last_error() == 10038u);
        host.close_open_sockets();
        CHECK(closed_count == 2 && host.socket_handles.empty() && host.native_sockets.empty());

        // WSAStartup refuses an unwritable WSADATA before the host starts up; only the final WSACleanup retires open socket tokens.
        {
            const unsigned before_start = socket_host_calls;
            guest.set_last_error(0);
            CHECK(call("ws2_32.dll", "WSAStartup", {0x202, 0x60000}) == 10014u && guest.last_error() == 10014u &&
                  socket_host_calls == before_start && host.wsa_startup_count == 0);
            CHECK(call("ws2_32.dll", "WSAStartup", {0x202, 0x5600}) == 0 && call("ws2_32.dll", "WSAStartup", {0x202, 0x5600}) == 0 && host.wsa_startup_count == 2);
            const uint32_t s_open = call("ws2_32.dll", "socket", {2, 1, 6});
            CHECK(s_open != 0xffffffffu && host.lookup_socket(s_open, resolved));
            const unsigned closed_before = closed_count;
            CHECK(call("ws2_32.dll", "WSACleanup", {}) == 0 && host.wsa_startup_count == 1 && host.lookup_socket(s_open, resolved) && closed_count == closed_before);
            CHECK(call("ws2_32.dll", "WSACleanup", {}) == 0 && host.wsa_startup_count == 0 &&
                  !host.lookup_socket(s_open, resolved) && closed_count == closed_before + 1 && host.native_sockets.empty());
            const unsigned before_extra = socket_host_calls;
            guest.set_last_error(0);
            CHECK(call("ws2_32.dll", "WSACleanup", {}) == 0xffffffffu && guest.last_error() == 10093u &&
                  socket_host_calls == before_extra && host.wsa_startup_count == 0);
        }
        host.socket_call = {};
        guest.set_last_error(0);
        CHECK(call("ws2_32.dll", "WSACleanup", {}) == 0xffffffffu && guest.last_error() == 10093u);
    }

    auto xinput = reg.ordinals.at({"xinput1_3.dll", 2}); CHECK(xinput == Registry::key_sym("XInputGetState"));
    CHECK(reg.ordinals.count({"xinput1_3.dll", 3}) == 1 && reg.ordinals.count({"xinput1_3.dll", 4}) == 1 && reg.ordinals.count({"xinput1_3.dll", 5}) == 1 && reg.ordinals.count({"xinput1_3.dll", 7}) == 1 && reg.ordinals.count({"xinput1_3.dll", 8}) == 1);
    CHECK(reg.ordinals.count({"xinput9_1_0.dll", 3}) == 0 && reg.ordinals.count({"xinput9_1_0.dll", 4}) == 0 && reg.ordinals.count({"xinput9_1_0.dll", 5}) == 0 && reg.ordinals.count({"xinput9_1_0.dll", 7}) == 0 && reg.ordinals.count({"xinput9_1_0.dll", 8}) == 0);
    mem.w32(cpu.reg[ESP] + 4, 1); mem.w32(cpu.reg[ESP] + 8, 0x4000); CHECK(reg.map.at({"xinput1_3.dll", xinput}).fn(cpu) == 1167 && xinput_called);
    CHECK(reg.ordinals.at({"xinput1_4.dll", 108}) == Registry::key_sym("XInputGetCapabilitiesEx"));
    CHECK(call("xinput1_4.dll", "XInputGetCapabilitiesEx", {0, 1, 0, 0x4000}) == 0 && mem.read_bytes(0x4000, 32) == std::vector<uint8_t>(32, 0xab));
    std::printf("x86-socket-input: %d checks, %d failures\n", checks, failures); return failures ? 1 : 0;
}
