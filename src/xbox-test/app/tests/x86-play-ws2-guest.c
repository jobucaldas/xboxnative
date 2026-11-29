// SPDX-License-Identifier: GPL-3.0-or-later
// i686 Winsock2 guest fixture exercised via x86::run_image under Wine.
#include <winsock2.h>
#include <windows.h>

void* __cdecl memset(void* dst, int val, size_t n) {
    unsigned char* p = (unsigned char*)dst;
    while (n--) *p++ = (unsigned char)val;
    return dst;
}
static void fail(unsigned code) { ExitProcess(code); }
static int eq_bytes(const void* a, const void* b, unsigned n) {
    const unsigned char* pa = (const unsigned char*)a;
    const unsigned char* pb = (const unsigned char*)b;
    for (unsigned i = 0; i < n; ++i) if (pa[i] != pb[i]) return 0;
    return 1;
}
static int eq_str(const char* a, const char* b) {
    while (*a && *b) { if (*a++ != *b++) return 0; }
    return *a == *b;
}

void WINAPI entry(void) {
    WSADATA wsa = {0};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) fail(1);

    if (htons(0x1234) != 0x3412 || ntohs(0x3412) != 0x1234) fail(2);
    if (htonl(0x12345678u) != 0x78563412u || ntohl(0x78563412u) != 0x12345678u) fail(3);
    unsigned long lo = inet_addr("127.0.0.1");
    if (lo != htonl(INADDR_LOOPBACK)) fail(4);
    struct in_addr in = {0};
    in.s_addr = lo;
    const char* s = inet_ntoa(in);
    if (!s || !eq_str(s, "127.0.0.1")) fail(5);
    WSASetLastError(10035);
    if (WSAGetLastError() != 10035) fail(6);

    char hname[256] = {0};
    if (gethostname(hname, sizeof(hname)) != 0 || hname[0] == '\0') fail(7);
    struct hostent* he = gethostbyname("127.0.0.1");
    if (!he || he->h_addrtype != AF_INET || he->h_length != 4 || !he->h_addr_list || !he->h_addr_list[0]) fail(8);
    if (!eq_bytes(he->h_addr_list[0], &lo, 4)) fail(9);

    SOCKET srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (srv == INVALID_SOCKET) fail(10);
    struct sockaddr_in sa = {0};
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = lo;
    sa.sin_port = 0;
    if (bind(srv, (const struct sockaddr*)&sa, sizeof(sa)) != 0) fail(11);
    int salen = sizeof(sa);
    if (getsockname(srv, (struct sockaddr*)&sa, &salen) != 0 || salen != sizeof(sa) || sa.sin_port == 0) fail(12);
    if (listen(srv, 4) != 0) fail(13);

    SOCKET cli = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (cli == INVALID_SOCKET) fail(14);
    int rcvbuf = 32768;
    if (setsockopt(cli, SOL_SOCKET, SO_RCVBUF, (const char*)&rcvbuf, sizeof(rcvbuf)) != 0) fail(15);
    int gotbuf = 0, gotlen = sizeof(gotbuf);
    if (getsockopt(cli, SOL_SOCKET, SO_RCVBUF, (char*)&gotbuf, &gotlen) != 0 || gotlen != sizeof(gotbuf) || gotbuf <= 0) fail(16);

    u_long nonblock = 1;
    if (ioctlsocket(cli, FIONBIO, &nonblock) != 0) fail(17);
    if (connect(cli, (const struct sockaddr*)&sa, sizeof(sa)) != 0) {
        if (WSAGetLastError() != WSAEWOULDBLOCK) fail(18);
    }
    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(cli, &wfds);
    struct timeval tv = {5, 0};
    if (select(0, NULL, &wfds, NULL, &tv) <= 0 || !FD_ISSET(cli, &wfds)) fail(19);
    int soerr = -1, errlen = sizeof(soerr);
    if (getsockopt(cli, SOL_SOCKET, SO_ERROR, (char*)&soerr, &errlen) != 0 || soerr != 0) fail(20);
    nonblock = 0;
    if (ioctlsocket(cli, FIONBIO, &nonblock) != 0) fail(21);

    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(srv, &rfds);
    tv.tv_sec = 5; tv.tv_usec = 0;
    if (select(0, &rfds, NULL, NULL, &tv) <= 0 || !FD_ISSET(srv, &rfds)) fail(22);

    struct sockaddr_in peer = {0};
    int peerlen = sizeof(peer);
    SOCKET acc = accept(srv, (struct sockaddr*)&peer, &peerlen);
    if (acc == INVALID_SOCKET || peerlen != sizeof(peer) || peer.sin_addr.s_addr != lo) fail(23);

    struct sockaddr_in remote = {0};
    int remotelen = sizeof(remote);
    if (getpeername(cli, (struct sockaddr*)&remote, &remotelen) != 0 || remotelen != sizeof(remote) || remote.sin_port != sa.sin_port) fail(24);

    static const char msg[] = "ping-ws2";
    if (send(cli, msg, 8, 0) != 8) fail(25);
    FD_ZERO(&rfds);
    FD_SET(acc, &rfds);
    tv.tv_sec = 5; tv.tv_usec = 0;
    if (select(0, &rfds, NULL, NULL, &tv) <= 0 || !FD_ISSET(acc, &rfds)) fail(26);
    char rx[32] = {0};
    if (recv(acc, rx, sizeof(rx), 0) != 8 || !eq_bytes(rx, msg, 8)) fail(27);
    if (shutdown(cli, SD_SEND) != 0) fail(28);
    if (recv(acc, rx, sizeof(rx), 0) != 0) fail(29);
    if (closesocket(cli) != 0 || closesocket(acc) != 0 || closesocket(srv) != 0) fail(30);

    if (WSACleanup() != 0) fail(39);
    if (WSACleanup() != SOCKET_ERROR || WSAGetLastError() != WSANOTINITIALISED) fail(44);
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) fail(40);

    SOCKET u1 = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    SOCKET u2 = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (u1 == INVALID_SOCKET || u2 == INVALID_SOCKET) fail(31);
    struct sockaddr_in usa = {0};
    usa.sin_family = AF_INET;
    usa.sin_addr.s_addr = lo;
    usa.sin_port = 0;
    if (bind(u1, (const struct sockaddr*)&usa, sizeof(usa)) != 0) fail(32);
    int usalen = sizeof(usa);
    if (getsockname(u1, (struct sockaddr*)&usa, &usalen) != 0 || usa.sin_port == 0) fail(33);
    if (sendto(u2, "dgram1", 6, 0, (const struct sockaddr*)&usa, sizeof(usa)) != 6) fail(34);
    struct sockaddr_in ufrom = {0};
    int ufromlen = sizeof(ufrom);
    if (recvfrom(u1, rx, sizeof(rx), 0, (struct sockaddr*)&ufrom, &ufromlen) != 6 ||
        !eq_bytes(rx, "dgram1", 6) || ufromlen != sizeof(ufrom) || ufrom.sin_addr.s_addr != lo) fail(35);
    if (sendto(u2, "dgram2", 6, 0, (const struct sockaddr*)&usa, sizeof(usa)) != 6) fail(36);
    if (recvfrom(u1, rx, sizeof(rx), 0, NULL, NULL) != 6 || !eq_bytes(rx, "dgram2", 6)) fail(37);
    // A datagram larger than the buffer: WSAEMSGSIZE, but the truncated prefix and the sender address still arrive.
    if (sendto(u2, "dgram3-long", 11, 0, (const struct sockaddr*)&usa, sizeof(usa)) != 11) fail(41);
    memset(rx, 0, sizeof(rx));
    memset(&ufrom, 0, sizeof(ufrom));
    ufromlen = sizeof(ufrom);
    if (recvfrom(u1, rx, 4, 0, (struct sockaddr*)&ufrom, &ufromlen) != SOCKET_ERROR || WSAGetLastError() != WSAEMSGSIZE) fail(42);
    if (!eq_bytes(rx, "dgra", 4) || ufromlen != sizeof(ufrom) || ufrom.sin_addr.s_addr != lo) fail(43);
    if (closesocket(u1) != 0) fail(38);
    // Intentionally leave u2 and the second WSAStartup active so run_image's SocketGuard cleans both up.

    ExitProcess(0);
}
