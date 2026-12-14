// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Valve Source Engine Query protocol (A2S_INFO, A2S_PLAYER, A2S_RULES) over UDP
// for ISteamMatchmakingServers (issue #180).
//
// Portable across POSIX (poll + non-blocking BSD sockets) and Windows/UWP
// (Winsock2 under WINAPI_FAMILY_APP). Provides pure binary wire encode/parse +
// multi-packet split reassembly, plus bounded non-blocking UDP query helpers.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace steam_a2s {

// Wire framing markers and message type bytes (Source Engine Server Queries)
constexpr uint32_t kSinglePacketHeader = 0xFFFFFFFFu;
constexpr uint32_t kSplitPacketHeader = 0xFFFFFFFEu;
constexpr uint32_t kSplitCompressedFlag = 0x80000000u;

constexpr uint8_t kReqInfo = 0x54;      // 'T' + "Source Engine Query\0"
constexpr uint8_t kReqPlayer = 0x55;    // 'U' + 4-byte challenge
constexpr uint8_t kReqRules = 0x56;     // 'V' + 4-byte challenge

constexpr uint8_t kRespChallenge = 0x41; // 'A' + 4-byte challenge
constexpr uint8_t kRespInfo = 0x49;      // 'I'
constexpr uint8_t kRespPlayer = 0x44;    // 'D'
constexpr uint8_t kRespRules = 0x45;     // 'E'

// A2S_INFO Extra Data Flag (EDF) bitmask
constexpr uint8_t kEdfPort = 0x80;
constexpr uint8_t kEdfSteamId = 0x10;
constexpr uint8_t kEdfSourceTv = 0x40;
constexpr uint8_t kEdfKeywords = 0x20;
constexpr uint8_t kEdfGameId = 0x01;

// Resource and timing bounds
constexpr uint8_t kMaxSplitPackets = 64;
constexpr size_t kMaxReassembledBytes = 256 * 1024;
constexpr size_t kMaxRecvDatagram = 65536;
constexpr int kDefaultTimeoutMs = 2000;
constexpr int kMaxChallengeRetries = 3;

enum class Status {
    Ok = 0,
    InvalidArgument,
    ResolveFailed,
    SocketError,
    Timeout,
    Refused,
    MalformedPacket,
    CompressedUnsupported,
    ChallengeLimit,
    TooManyFragments,
    PayloadTooLarge,
    UnexpectedResponse,
};

struct ServerInfo {
    uint8_t protocol = 0;
    std::string name;
    std::string map;
    std::string folder;
    std::string game;
    uint16_t appid = 0;
    uint8_t players = 0;
    uint8_t max_players = 0;
    uint8_t bots = 0;
    char server_type = 0;
    char environment = 0;
    uint8_t visibility = 0;
    uint8_t vac = 0;
    std::string version;
    uint8_t edf = 0;
    bool has_port = false;
    uint16_t port = 0;
    bool has_steamid = false;
    uint64_t steamid = 0;
    bool has_sourcetv = false;
    uint16_t sourcetv_port = 0;
    std::string sourcetv_name;
    bool has_keywords = false;
    std::string keywords;
    bool has_gameid = false;
    uint64_t gameid = 0;

    uint32_t effective_appid() const {
        return has_gameid ? uint32_t(gameid & 0xFFFFFFu) : uint32_t(appid);
    }
};

struct PlayerInfo {
    uint8_t index = 0;
    std::string name;
    int32_t score = 0;
    float duration = 0.0f;
};

struct RuleInfo {
    std::string name;
    std::string value;
};

template <class T>
struct Result {
    using value_type = T;
    Status status = Status::InvalidArgument;
    int os_error = 0;
    std::string error;
    T value{};
    bool ok() const { return status == Status::Ok; }
};

using InfoResult = Result<ServerInfo>;
using PlayersResult = Result<std::vector<PlayerInfo>>;
using RulesResult = Result<std::vector<RuleInfo>>;

// ---- binary wire helpers
inline void write_u8(std::vector<uint8_t>& out, uint8_t v) { out.push_back(v); }
inline void write_u16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(uint8_t(v & 0xffu));
    out.push_back(uint8_t((v >> 8) & 0xffu));
}
inline void write_u32(std::vector<uint8_t>& out, uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(uint8_t((v >> (8 * i)) & 0xffu));
}
inline void write_u64(std::vector<uint8_t>& out, uint64_t v) {
    for (int i = 0; i < 8; ++i) out.push_back(uint8_t((v >> (8 * i)) & 0xffu));
}
inline uint32_t read_u32_le(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
inline uint16_t read_u16_le(const uint8_t* p) {
    return static_cast<uint16_t>(static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8));
}

class Reader {
public:
    Reader(const uint8_t* data, size_t size) : data_(data), size_(size) {}
    size_t remaining() const { return size_ - pos_; }
    bool empty() const { return pos_ >= size_; }

    bool read_u8(uint8_t& out) {
        if (remaining() < 1) return false;
        out = data_[pos_++];
        return true;
    }
    bool read_u16(uint16_t& out) {
        if (remaining() < 2) return false;
        out = read_u16_le(data_ + pos_);
        pos_ += 2;
        return true;
    }
    bool read_u32(uint32_t& out) {
        if (remaining() < 4) return false;
        out = read_u32_le(data_ + pos_);
        pos_ += 4;
        return true;
    }
    bool read_i32(int32_t& out) {
        uint32_t u = 0;
        if (!read_u32(u)) return false;
        std::memcpy(&out, &u, sizeof out);
        return true;
    }
    bool read_u64(uint64_t& out) {
        if (remaining() < 8) return false;
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v |= uint64_t(data_[pos_ + size_t(i)]) << (8 * i);
        pos_ += 8;
        out = v;
        return true;
    }
    bool read_f32(float& out) {
        uint32_t u = 0;
        if (!read_u32(u)) return false;
        std::memcpy(&out, &u, sizeof out);
        return true;
    }
    bool read_cstr(std::string& out) {
        const void* nul = std::memchr(data_ + pos_, '\0', remaining());
        if (!nul) return false;
        const size_t len = static_cast<size_t>(static_cast<const uint8_t*>(nul) - (data_ + pos_));
        out.assign(reinterpret_cast<const char*>(data_ + pos_), len);
        pos_ += len + 1;
        return true;
    }

private:
    const uint8_t* data_;
    size_t size_;
    size_t pos_ = 0;
};

// ---- request packet builders
inline std::vector<uint8_t> build_info_request(std::optional<uint32_t> challenge = std::nullopt) {
    static const char kQuery[] = "Source Engine Query";
    std::vector<uint8_t> req;
    req.reserve(4 + 1 + sizeof(kQuery) + (challenge ? 4 : 0));
    write_u32(req, kSinglePacketHeader);
    write_u8(req, kReqInfo);
    req.insert(req.end(), reinterpret_cast<const uint8_t*>(kQuery),
               reinterpret_cast<const uint8_t*>(kQuery) + sizeof(kQuery));
    if (challenge) write_u32(req, *challenge);
    return req;
}

inline std::vector<uint8_t> build_player_request(uint32_t challenge = 0xFFFFFFFFu) {
    std::vector<uint8_t> req;
    req.reserve(9);
    write_u32(req, kSinglePacketHeader);
    write_u8(req, kReqPlayer);
    write_u32(req, challenge);
    return req;
}

inline std::vector<uint8_t> build_rules_request(uint32_t challenge = 0xFFFFFFFFu) {
    std::vector<uint8_t> req;
    req.reserve(9);
    write_u32(req, kSinglePacketHeader);
    write_u8(req, kReqRules);
    write_u32(req, challenge);
    return req;
}

// ---- single and multi-packet split reassembly
// Each Source split packet starts with:
//   [0..3]   0xFFFFFFFE
//   [4..7]   packet_id (bit 31 = bz2 compressed, rejected cleanly)
//   [8]      total packet count (1..kMaxSplitPackets)
//   [9]      0-based packet index (0..total-1)
//   [10..11] split size (> 0)
//   [12..]   fragment bytes
// Once all `total` distinct fragments arrive, concatenating them produces a
// standard message prefixed with 0xFFFFFFFF, which is stripped into `payload`.
class SplitAssembler {
public:
    enum class FeedResult { Complete, NeedMore, Duplicate, IdMismatch, Error };

    void reset() {
        active_ = false;
        packet_id_ = 0;
        total_ = 0;
        received_ = 0;
        total_bytes_ = 0;
        fragments_.clear();
        seen_.clear();
    }

    FeedResult feed(const uint8_t* data, size_t len, std::vector<uint8_t>& payload,
                    Status& err_status, std::string& err_msg) {
        auto fail = [&](Status st, const char* msg) {
            reset();
            err_status = st;
            err_msg = msg;
            return FeedResult::Error;
        };
        if (!data || len < 4) return fail(Status::MalformedPacket, "a2s: datagram shorter than 4-byte header");
        const uint32_t hdr = read_u32_le(data);
        if (hdr == kSinglePacketHeader) {
            if (len < 5) return fail(Status::MalformedPacket, "a2s: single packet missing payload type");
            payload.assign(data + 4, data + len);
            reset();
            return FeedResult::Complete;
        }
        if (hdr != kSplitPacketHeader) return fail(Status::MalformedPacket, "a2s: unexpected packet header");
        if (len < 12) return fail(Status::MalformedPacket, "a2s: truncated split packet header");
        const uint32_t raw_id = read_u32_le(data + 4);
        if ((raw_id & kSplitCompressedFlag) != 0) {
            return fail(Status::CompressedUnsupported, "a2s: compressed split packet (0x80000000) is not supported");
        }
        const uint8_t total = data[8];
        const uint8_t index = data[9];
        const uint16_t split_size = read_u16_le(data + 10);
        if (total == 0) return fail(Status::MalformedPacket, "a2s: split packet total count is zero");
        if (total > kMaxSplitPackets) return fail(Status::TooManyFragments, "a2s: split packet count exceeds limit");
        if (index >= total) return fail(Status::MalformedPacket, "a2s: split packet index out of range");
        if (split_size == 0) return fail(Status::MalformedPacket, "a2s: split packet size is zero");
        const size_t frag_len = len - 12;
        if (frag_len == 0) return fail(Status::MalformedPacket, "a2s: empty split packet fragment");
        if (!active_) {
            active_ = true;
            packet_id_ = raw_id;
            total_ = total;
            received_ = 0;
            total_bytes_ = 0;
            fragments_.assign(total, {});
            seen_.assign(total, 0);
        } else {
            if (raw_id != packet_id_) return FeedResult::IdMismatch;
            if (total != total_) return fail(Status::MalformedPacket, "a2s: inconsistent split packet total count");
        }
        if (seen_[index]) return FeedResult::Duplicate;
        if (frag_len > kMaxReassembledBytes - total_bytes_) {
            return fail(Status::PayloadTooLarge, "a2s: reassembled split payload exceeds maximum size");
        }
        fragments_[index].assign(data + 12, data + len);
        seen_[index] = 1;
        total_bytes_ += frag_len;
        ++received_;
        if (received_ < total_) return FeedResult::NeedMore;

        std::vector<uint8_t> assembled;
        assembled.reserve(total_bytes_);
        for (const auto& frag : fragments_) assembled.insert(assembled.end(), frag.begin(), frag.end());
        reset();
        if (assembled.size() < 5 || read_u32_le(assembled.data()) != kSinglePacketHeader) {
            err_status = Status::MalformedPacket;
            err_msg = "a2s: reassembled payload missing 0xFFFFFFFF header";
            return FeedResult::Error;
        }
        payload.assign(assembled.begin() + 4, assembled.end());
        return FeedResult::Complete;
    }

private:
    bool active_ = false;
    uint32_t packet_id_ = 0;
    uint8_t total_ = 0;
    uint8_t received_ = 0;
    size_t total_bytes_ = 0;
    std::vector<std::vector<uint8_t>> fragments_;
    std::vector<uint8_t> seen_;
};

// ---- payload parsers (input starts at response header byte, after 0xFFFFFFFF)
inline bool parse_challenge(const uint8_t* data, size_t len, uint32_t& challenge, std::string& err) {
    if (!data || len != 5 || data[0] != kRespChallenge) {
        err = "a2s: malformed S2C_CHALLENGE response";
        return false;
    }
    challenge = read_u32_le(data + 1);
    return true;
}

inline bool parse_info(const uint8_t* data, size_t len, ServerInfo& out, std::string& err) {
    out = ServerInfo{};
    if (!data || len < 1 || data[0] != kRespInfo) {
        err = "a2s: malformed A2S_INFO header";
        return false;
    }
    Reader r(data + 1, len - 1);
    uint8_t server_type = 0;
    uint8_t env = 0;
    if (!r.read_u8(out.protocol) || !r.read_cstr(out.name) || !r.read_cstr(out.map) ||
        !r.read_cstr(out.folder) || !r.read_cstr(out.game) || !r.read_u16(out.appid) ||
        !r.read_u8(out.players) || !r.read_u8(out.max_players) || !r.read_u8(out.bots) ||
        !r.read_u8(server_type) || !r.read_u8(env) || !r.read_u8(out.visibility) ||
        !r.read_u8(out.vac) || !r.read_cstr(out.version)) {
        out = ServerInfo{};
        err = "a2s: truncated A2S_INFO response";
        return false;
    }
    out.server_type = static_cast<char>(server_type);
    out.environment = static_cast<char>(env);
    if (!r.empty()) {
        if (!r.read_u8(out.edf)) {
            out = ServerInfo{};
            err = "a2s: truncated A2S_INFO EDF";
            return false;
        }
        if ((out.edf & kEdfPort) != 0) {
            if (!r.read_u16(out.port)) {
                out = ServerInfo{};
                err = "a2s: truncated A2S_INFO port field";
                return false;
            }
            out.has_port = true;
        }
        if ((out.edf & kEdfSteamId) != 0) {
            if (!r.read_u64(out.steamid)) {
                out = ServerInfo{};
                err = "a2s: truncated A2S_INFO steamid field";
                return false;
            }
            out.has_steamid = true;
        }
        if ((out.edf & kEdfSourceTv) != 0) {
            if (!r.read_u16(out.sourcetv_port) || !r.read_cstr(out.sourcetv_name)) {
                out = ServerInfo{};
                err = "a2s: truncated A2S_INFO sourcetv field";
                return false;
            }
            out.has_sourcetv = true;
        }
        if ((out.edf & kEdfKeywords) != 0) {
            if (!r.read_cstr(out.keywords)) {
                out = ServerInfo{};
                err = "a2s: truncated A2S_INFO keywords field";
                return false;
            }
            out.has_keywords = true;
        }
        if ((out.edf & kEdfGameId) != 0) {
            if (!r.read_u64(out.gameid)) {
                out = ServerInfo{};
                err = "a2s: truncated A2S_INFO gameid field";
                return false;
            }
            out.has_gameid = true;
        }
    }
    return true;
}

inline bool parse_players(const uint8_t* data, size_t len, std::vector<PlayerInfo>& out, std::string& err) {
    out.clear();
    if (!data || len < 2 || data[0] != kRespPlayer) {
        err = "a2s: malformed A2S_PLAYER header";
        return false;
    }
    Reader r(data + 1, len - 1);
    uint8_t count = 0;
    if (!r.read_u8(count)) {
        err = "a2s: truncated A2S_PLAYER count";
        return false;
    }
    out.reserve(count);
    for (uint8_t i = 0; i < count; ++i) {
        PlayerInfo p;
        if (!r.read_u8(p.index) || !r.read_cstr(p.name) || !r.read_i32(p.score) || !r.read_f32(p.duration)) {
            out.clear();
            err = "a2s: truncated A2S_PLAYER entry";
            return false;
        }
        out.push_back(std::move(p));
    }
    return true;
}

inline bool parse_rules(const uint8_t* data, size_t len, std::vector<RuleInfo>& out, std::string& err) {
    out.clear();
    if (!data || len < 3 || data[0] != kRespRules) {
        err = "a2s: malformed A2S_RULES header";
        return false;
    }
    Reader r(data + 1, len - 1);
    uint16_t count = 0;
    if (!r.read_u16(count)) {
        err = "a2s: truncated A2S_RULES count";
        return false;
    }
    if (size_t(count) > r.remaining() / 2) {
        err = "a2s: A2S_RULES count exceeds remaining packet bytes";
        return false;
    }
    out.reserve(count);
    for (uint16_t i = 0; i < count; ++i) {
        RuleInfo rule;
        if (!r.read_cstr(rule.name) || !r.read_cstr(rule.value)) {
            out.clear();
            err = "a2s: truncated A2S_RULES entry";
            return false;
        }
        out.push_back(std::move(rule));
    }
    return true;
}

// ---- portable non-blocking UDP socket helpers
namespace detail {
#ifdef _WIN32
using sock_t = SOCKET;
constexpr sock_t kBadSock = INVALID_SOCKET;
inline int last_error() { return WSAGetLastError(); }
inline void close_sock(sock_t s) { closesocket(s); }
inline bool set_nonblocking(sock_t s) { u_long on = 1; return ioctlsocket(s, FIONBIO, &on) == 0; }
inline bool would_block(int e) { return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS; }
inline bool is_refused(int e) { return e == WSAECONNREFUSED || e == WSAECONNRESET; }
inline int sock_send(sock_t s, const uint8_t* buf, size_t len) {
    return send(s, reinterpret_cast<const char*>(buf), static_cast<int>(len), 0);
}
inline int sock_recv(sock_t s, uint8_t* buf, size_t len) {
    return recv(s, reinterpret_cast<char*>(buf), static_cast<int>(len), 0);
}
// Returns 1 when readable/error-ready, 0 on timeout, -1 on error
inline int wait_readable(sock_t s, int timeout_ms, int& err) {
    fd_set read_set, err_set;
    FD_ZERO(&read_set);
    FD_ZERO(&err_set);
    FD_SET(s, &read_set);
    FD_SET(s, &err_set);
    timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    int rc = select(0, &read_set, nullptr, &err_set, &tv);
    if (rc < 0) err = last_error();
    return rc;
}
struct WsaSession {
    bool ok = false;
    int error = 0;
    WsaSession() {
        WSADATA wsa;
        error = WSAStartup(MAKEWORD(2, 2), &wsa);
        ok = (error == 0);
    }
    ~WsaSession() {
        if (ok) WSACleanup();
    }
    WsaSession(const WsaSession&) = delete;
    WsaSession& operator=(const WsaSession&) = delete;
};
#else
using sock_t = int;
constexpr sock_t kBadSock = -1;
inline int last_error() { return errno; }
inline void close_sock(sock_t s) { close(s); }
inline bool set_nonblocking(sock_t s) {
    int flags = fcntl(s, F_GETFL, 0);
    return flags >= 0 && fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
}
inline bool would_block(int e) { return e == EINPROGRESS || e == EWOULDBLOCK || e == EAGAIN; }
inline bool is_refused(int e) { return e == ECONNREFUSED || e == ECONNRESET; }
inline int sock_send(sock_t s, const uint8_t* buf, size_t len) {
#ifdef MSG_NOSIGNAL
    constexpr int flags = MSG_NOSIGNAL;
#else
    constexpr int flags = 0;
#endif
    return static_cast<int>(send(s, buf, len, flags));
}
inline int sock_recv(sock_t s, uint8_t* buf, size_t len) {
    return static_cast<int>(recv(s, buf, len, 0));
}
inline int wait_readable(sock_t s, int timeout_ms, int& err) {
    int wait_ms = (std::max)(1, timeout_ms);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(wait_ms);
    for (;;) {
        pollfd pfd{};
        pfd.fd = s;
        pfd.events = POLLIN;
        int rc = poll(&pfd, 1, wait_ms);
        if (rc < 0 && errno == EINTR) {
            const int64_t rem = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now()).count();
            if (rem <= 0) return 0;
            wait_ms = static_cast<int>(rem);
            continue;
        }
        if (rc < 0) err = errno;
        return rc;
    }
}
struct WsaSession {
    bool ok = true;
    int error = 0;
};
#endif

struct Socket {
    sock_t s = kBadSock;
    explicit Socket(sock_t fd = kBadSock) : s(fd) {}
    ~Socket() { if (s != kBadSock) close_sock(s); }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    bool valid() const { return s != kBadSock; }
};

template <class Value, class BuildReq, class ParseResp>
Result<Value> run_query(const std::string& host, uint16_t port, int timeout_ms, int max_challenge_retries,
                        uint8_t expected_resp, BuildReq build_req, ParseResp parse_resp) {
    Result<Value> res;
    if (host.empty() || port == 0 || timeout_ms <= 0 || max_challenge_retries < 0) {
        res.status = Status::InvalidArgument;
        res.error = "a2s: invalid host, port, timeout, or retry bound";
        return res;
    }
    WsaSession wsa;
    if (!wsa.ok) {
        res.status = Status::SocketError;
        res.os_error = wsa.error;
        res.error = "a2s: WSAStartup failed";
        return res;
    }
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_protocol = IPPROTO_UDP;
    addrinfo* addrs = nullptr;
    const std::string port_str = std::to_string(port);
    const int gai = getaddrinfo(host.c_str(), port_str.c_str(), &hints, &addrs);
    if (gai != 0 || !addrs) {
        if (addrs) freeaddrinfo(addrs);
        res.status = Status::ResolveFailed;
        res.os_error = gai;
        res.error = "a2s: failed to resolve host";
        return res;
    }
    Socket sock;
    int connect_err = 0;
    for (addrinfo* p = addrs; p; p = p->ai_next) {
        Socket candidate(socket(p->ai_family, SOCK_DGRAM, IPPROTO_UDP));
        if (!candidate.valid()) {
            connect_err = last_error();
            continue;
        }
        if (!set_nonblocking(candidate.s)) {
            connect_err = last_error();
            continue;
        }
        if (connect(candidate.s, p->ai_addr,
#ifdef _WIN32
                    static_cast<int>(p->ai_addrlen)
#else
                    p->ai_addrlen
#endif
                    ) != 0) {
            connect_err = last_error();
            continue;
        }
        sock.s = candidate.s;
        candidate.s = kBadSock;
        break;
    }
    freeaddrinfo(addrs);
    if (!sock.valid()) {
        res.status = Status::SocketError;
        res.os_error = connect_err;
        res.error = "a2s: failed to open/connect UDP socket";
        return res;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    std::vector<uint8_t> req = build_req(std::nullopt);
    std::vector<uint8_t> recv_buf(kMaxRecvDatagram);
    SplitAssembler assembler;
    int retries_used = 0;

    auto send_now = [&]() -> bool {
        const int n = sock_send(sock.s, req.data(), req.size());
        if (n == static_cast<int>(req.size())) return true;
        const int err = last_error();
        res.status = is_refused(err) ? Status::Refused : Status::SocketError;
        res.os_error = err;
        res.error = "a2s: UDP send failed";
        return false;
    };
    if (!send_now()) return res;

    for (;;) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            res.status = Status::Timeout;
            res.error = "a2s: query timed out";
            return res;
        }
        const int64_t rem = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        const int wait_ms = static_cast<int>((std::max<int64_t>)(1, rem));
        int wait_err = 0;
        const int ready = wait_readable(sock.s, wait_ms, wait_err);
        if (ready == 0) {
            res.status = Status::Timeout;
            res.error = "a2s: query timed out";
            return res;
        }
        if (ready < 0) {
            res.status = Status::SocketError;
            res.os_error = wait_err;
            res.error = "a2s: socket wait failed";
            return res;
        }

        // Drain queued datagrams within the overall deadline and a per-wait cap
        constexpr int kMaxDrainPerWait = 64;
        for (int drained = 0; drained < kMaxDrainPerWait; ++drained) {
            if (std::chrono::steady_clock::now() >= deadline) {
                res.status = Status::Timeout;
                res.error = "a2s: query timed out";
                return res;
            }
            const int n = sock_recv(sock.s, recv_buf.data(), recv_buf.size());
            if (n < 0) {
                const int err = last_error();
                if (would_block(err)) break;
                res.status = is_refused(err) ? Status::Refused : Status::SocketError;
                res.os_error = err;
                res.error = is_refused(err) ? "a2s: connection refused" : "a2s: UDP recv failed";
                return res;
            }

            std::vector<uint8_t> payload;
            Status feed_err = Status::Ok;
            std::string feed_msg;
            const auto feed = assembler.feed(recv_buf.data(), static_cast<size_t>(n), payload, feed_err, feed_msg);
            if (feed == SplitAssembler::FeedResult::NeedMore ||
                feed == SplitAssembler::FeedResult::Duplicate ||
                feed == SplitAssembler::FeedResult::IdMismatch) {
                continue;
            }
            if (feed == SplitAssembler::FeedResult::Error) {
                res.status = feed_err;
                res.error = std::move(feed_msg);
                return res;
            }

            if (payload[0] == kRespChallenge) {
                uint32_t challenge = 0;
                if (!parse_challenge(payload.data(), payload.size(), challenge, res.error)) {
                    res.status = Status::MalformedPacket;
                    return res;
                }
                if (retries_used >= max_challenge_retries) {
                    res.status = Status::ChallengeLimit;
                    res.error = "a2s: exceeded challenge retry limit";
                    return res;
                }
                ++retries_used;
                req = build_req(challenge);
                assembler.reset();
                if (!send_now()) return res;
                break;
            }
            if (payload[0] != expected_resp) {
                res.status = Status::UnexpectedResponse;
                res.error = "a2s: unexpected response type";
                return res;
            }
            if (!parse_resp(payload.data(), payload.size(), res.value, res.error)) {
                res.status = Status::MalformedPacket;
                return res;
            }
            res.status = Status::Ok;
            return res;
        }
    }
}
} // namespace detail

// ---- public UDP query operations
inline InfoResult query_info(const std::string& host, uint16_t port,
                             int timeout_ms = kDefaultTimeoutMs,
                             int max_challenge_retries = kMaxChallengeRetries) {
    return detail::run_query<InfoResult::value_type>(
        host, port, timeout_ms, max_challenge_retries, kRespInfo,
        [](std::optional<uint32_t> ch) { return build_info_request(ch); },
        [](const uint8_t* p, size_t n, ServerInfo& out, std::string& err) {
            return parse_info(p, n, out, err);
        });
}

inline PlayersResult query_players(const std::string& host, uint16_t port,
                                   int timeout_ms = kDefaultTimeoutMs,
                                   int max_challenge_retries = kMaxChallengeRetries) {
    return detail::run_query<PlayersResult::value_type>(
        host, port, timeout_ms, max_challenge_retries, kRespPlayer,
        [](std::optional<uint32_t> ch) { return build_player_request(ch.value_or(0xFFFFFFFFu)); },
        [](const uint8_t* p, size_t n, std::vector<PlayerInfo>& out, std::string& err) {
            return parse_players(p, n, out, err);
        });
}

inline RulesResult query_rules(const std::string& host, uint16_t port,
                               int timeout_ms = kDefaultTimeoutMs,
                               int max_challenge_retries = kMaxChallengeRetries) {
    return detail::run_query<RulesResult::value_type>(
        host, port, timeout_ms, max_challenge_retries, kRespRules,
        [](std::optional<uint32_t> ch) { return build_rules_request(ch.value_or(0xFFFFFFFFu)); },
        [](const uint8_t* p, size_t n, std::vector<RuleInfo>& out, std::string& err) {
            return parse_rules(p, n, out, err);
        });
}

} // namespace steam_a2s
