// SPDX-License-Identifier: GPL-3.0-or-later
// Native + real loopback UDP regression for Valve Source Engine Query protocol
// (A2S_INFO, A2S_PLAYER, A2S_RULES) in steam_a2s.h (issue #180).
#include "../steam_a2s.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

using namespace steam_a2s;

#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); return 1; } } while (0)

namespace {

// Synthetic non-7656119 SteamIDs / GameIDs for fixture checks
constexpr uint64_t kFakeServerSteamId = 0x0110000100000042ULL;
constexpr uint64_t kFakeGameId = 0x000000000033f4dcULL; // AppID 3405020 (non-7656119)

void push_cstr(std::vector<uint8_t>& out, const char* s) {
    out.insert(out.end(), reinterpret_cast<const uint8_t*>(s),
               reinterpret_cast<const uint8_t*>(s) + strlen(s) + 1);
}

void push_f32(std::vector<uint8_t>& out, float f) {
    uint32_t u = 0;
    memcpy(&u, &f, 4);
    write_u32(out, u);
}

std::vector<uint8_t> wrap_single(const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> pkt;
    write_u32(pkt, kSinglePacketHeader);
    pkt.insert(pkt.end(), payload.begin(), payload.end());
    return pkt;
}

std::vector<uint8_t> make_split_fragment(uint32_t pkt_id, uint8_t total, uint8_t index,
                                         uint16_t split_size, const uint8_t* data, size_t len) {
    std::vector<uint8_t> pkt;
    write_u32(pkt, kSplitPacketHeader);
    write_u32(pkt, pkt_id);
    write_u8(pkt, total);
    write_u8(pkt, index);
    write_u16(pkt, split_size);
    pkt.insert(pkt.end(), data, data + len);
    return pkt;
}

std::vector<std::vector<uint8_t>> split_wire_packet(const std::vector<uint8_t>& wire_pkt,
                                                    uint32_t pkt_id, uint16_t chunk_size) {
    std::vector<std::vector<uint8_t>> frags;
    const size_t total = (wire_pkt.size() + chunk_size - 1) / chunk_size;
    for (size_t i = 0; i < total; ++i) {
        const size_t off = i * chunk_size;
        const size_t n = (std::min<size_t>)(chunk_size, wire_pkt.size() - off);
        frags.push_back(make_split_fragment(pkt_id, uint8_t(total), uint8_t(i), chunk_size,
                                            wire_pkt.data() + off, n));
    }
    return frags;
}

std::vector<uint8_t> sample_info_payload(bool with_edf, uint8_t edf_mask = kEdfPort | kEdfSteamId | kEdfSourceTv | kEdfKeywords | kEdfGameId) {
    std::vector<uint8_t> p;
    write_u8(p, kRespInfo);
    write_u8(p, 17);
    push_cstr(p, "Test Source Server");
    push_cstr(p, "de_dust2");
    push_cstr(p, "cstrike");
    push_cstr(p, "Counter-Strike");
    write_u16(p, 240);
    write_u8(p, 12);
    write_u8(p, 24);
    write_u8(p, 2);
    write_u8(p, 'd');
    write_u8(p, 'l');
    write_u8(p, 1);
    write_u8(p, 1);
    push_cstr(p, "1.0.0.85");
    if (with_edf) {
        write_u8(p, edf_mask);
        if (edf_mask & kEdfPort) write_u16(p, 27015);
        if (edf_mask & kEdfSteamId) write_u64(p, kFakeServerSteamId);
        if (edf_mask & kEdfSourceTv) {
            write_u16(p, 27020);
            push_cstr(p, "SourceTV Relay");
        }
        if (edf_mask & kEdfKeywords) push_cstr(p, "coop,vanilla,ranked");
        if (edf_mask & kEdfGameId) write_u64(p, kFakeGameId);
    }
    return p;
}

std::vector<uint8_t> sample_players_payload() {
    std::vector<uint8_t> p;
    write_u8(p, kRespPlayer);
    write_u8(p, 2);
    write_u8(p, 0);
    push_cstr(p, "Alice");
    write_u32(p, 42);
    push_f32(p, 123.5f);
    write_u8(p, 1);
    push_cstr(p, "Bob");
    write_u32(p, static_cast<uint32_t>(int32_t(-3)));
    push_f32(p, 9.25f);
    return p;
}

std::vector<uint8_t> sample_rules_payload(size_t count) {
    std::vector<uint8_t> p;
    write_u8(p, kRespRules);
    write_u16(p, uint16_t(count));
    for (size_t i = 0; i < count; ++i) {
        std::string key = "sv_rule_" + std::to_string(i);
        std::string val = "value_" + std::to_string(i * 17);
        push_cstr(p, key.c_str());
        push_cstr(p, val.c_str());
    }
    return p;
}

// Loopback UDP server for end-to-end socket testing
struct LoopbackServer {
    enum class Mode { Normal, ChallengeLoop, CompressedSplit, WrongType, DuplicateFlood, Silent };
    Mode mode = Mode::Normal;
    detail::WsaSession wsa;
    detail::Socket sock;
    uint16_t port = 0;
    std::atomic<bool> stop{false};
    std::atomic<unsigned> requests{0};
    std::thread worker;

    bool start(Mode m) {
        if (!wsa.ok) return false;
        mode = m;
        detail::sock_t fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (fd == detail::kBadSock) return false;
        sock.s = fd;
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        if (bind(sock.s, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) return false;
        sockaddr_in bound{};
#ifdef _WIN32
        int blen = sizeof bound;
#else
        socklen_t blen = sizeof bound;
#endif
        if (getsockname(sock.s, reinterpret_cast<sockaddr*>(&bound), &blen) != 0) return false;
        port = ntohs(bound.sin_port);
        if (!detail::set_nonblocking(sock.s)) return false;
        worker = std::thread([this] { run(); });
        return true;
    }

    ~LoopbackServer() {
        stop.store(true);
        if (worker.joinable()) worker.join();
    }

    void run() {
        constexpr uint32_t kChallenge = 0xCAFEBABEu;
        uint8_t buf[2048];
        while (!stop.load()) {
            int wait_err = 0;
            int ready = detail::wait_readable(sock.s, 20, wait_err);
            if (ready <= 0) continue;
            sockaddr_in from{};
#ifdef _WIN32
            int flen = sizeof from;
            int n = recvfrom(sock.s, reinterpret_cast<char*>(buf), sizeof buf, 0,
                             reinterpret_cast<sockaddr*>(&from), &flen);
#else
            socklen_t flen = sizeof from;
            ssize_t rn = recvfrom(sock.s, buf, sizeof buf, 0,
                                  reinterpret_cast<sockaddr*>(&from), &flen);
            int n = static_cast<int>(rn);
#endif
            if (n < 5) continue;
            ++requests;
            if (mode == Mode::Silent) continue;
            if (read_u32_le(buf) != kSinglePacketHeader) continue;

            auto send_pkt = [&](const std::vector<uint8_t>& pkt) {
#ifdef _WIN32
                sendto(sock.s, reinterpret_cast<const char*>(pkt.data()), static_cast<int>(pkt.size()), 0,
                       reinterpret_cast<const sockaddr*>(&from), flen);
#else
                sendto(sock.s, pkt.data(), pkt.size(), 0,
                       reinterpret_cast<const sockaddr*>(&from), flen);
#endif
            };

            auto send_challenge = [&] {
                std::vector<uint8_t> ch;
                write_u8(ch, kRespChallenge);
                write_u32(ch, kChallenge);
                send_pkt(wrap_single(ch));
            };

            if (mode == Mode::ChallengeLoop) {
                send_challenge();
                continue;
            }
            if (mode == Mode::CompressedSplit) {
                const uint8_t dummy[] = {0x42, 0x5a, 0x68};
                send_pkt(make_split_fragment(0x80000001u, 1, 0, 1248, dummy, sizeof dummy));
                continue;
            }
            if (mode == Mode::WrongType) {
                send_pkt(wrap_single(sample_players_payload()));
                continue;
            }
            if (mode == Mode::DuplicateFlood) {
                const uint8_t part[] = {0xff, 0xff, 0xff, 0xff, kRespRules, 0x00, 0x00};
                auto frag = make_split_fragment(0x00009999u, 2, 0, 1248, part, sizeof part);
                // Burst duplicate fragments so the inner recv drain loop must yield to deadline
                while (!stop.load()) {
                    for (int k = 0; k < 32 && !stop.load(); ++k) send_pkt(frag);
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                continue;
            }

            const uint8_t kind = buf[4];
            if (kind == kReqInfo) {
                // Standard A2S_INFO with challenge-response: 25 bytes without challenge, 29 with challenge
                if (n == 25) {
                    send_challenge();
                } else if (n == 29 && read_u32_le(buf + 25) == kChallenge) {
                    send_pkt(wrap_single(sample_info_payload(true)));
                }
            } else if (kind == kReqPlayer && n == 9) {
                if (read_u32_le(buf + 5) != kChallenge) {
                    send_challenge();
                } else {
                    send_pkt(wrap_single(sample_players_payload()));
                }
            } else if (kind == kReqRules && n == 9) {
                if (read_u32_le(buf + 5) != kChallenge) {
                    send_challenge();
                } else {
                    auto wire = wrap_single(sample_rules_payload(18));
                    auto frags = split_wire_packet(wire, 0x00001234u, 96);
                    if (frags.size() >= 3) {
                        // Send out of order + one duplicate to exercise reassembly over real UDP
                        send_pkt(frags.back());
                        send_pkt(frags[0]);
                        send_pkt(frags[0]);
                        for (size_t i = frags.size() - 1; i > 1; --i) send_pkt(frags[i - 1]);
                    }
                }
            }
        }
    }
};

} // namespace

int main() {
    // ---- 1: request builders
    {
        auto req0 = build_info_request();
        CHECK(req0.size() == 25);
        CHECK(read_u32_le(req0.data()) == kSinglePacketHeader && req0[4] == kReqInfo);
        CHECK(memcmp(req0.data() + 5, "Source Engine Query\0", 20) == 0);

        auto req1 = build_info_request(0x11223344u);
        CHECK(req1.size() == 29 && read_u32_le(req1.data() + 25) == 0x11223344u);

        auto preq = build_player_request();
        CHECK(preq.size() == 9 && preq[4] == kReqPlayer && read_u32_le(preq.data() + 5) == 0xFFFFFFFFu);

        auto rreq = build_rules_request(0xabcdef01u);
        CHECK(rreq.size() == 9 && rreq[4] == kReqRules && read_u32_le(rreq.data() + 5) == 0xabcdef01u);
    }

    // ---- 2: wire parsing (valid + truncated + malformed)
    {
        std::string err;
        // S2C_CHALLENGE
        std::vector<uint8_t> ch = {kRespChallenge, 0x78, 0x56, 0x34, 0x12};
        uint32_t val = 0;
        CHECK(parse_challenge(ch.data(), ch.size(), val, err) && val == 0x12345678u);
        CHECK(!parse_challenge(ch.data(), 4, val, err));
        ch.push_back(0);
        CHECK(!parse_challenge(ch.data(), ch.size(), val, err));
        ch[0] = 0x42;
        CHECK(!parse_challenge(ch.data(), 5, val, err));

        // A2S_INFO without EDF
        auto no_edf = sample_info_payload(false);
        ServerInfo info;
        CHECK(parse_info(no_edf.data(), no_edf.size(), info, err));
        CHECK(info.protocol == 17 && info.name == "Test Source Server" && info.map == "de_dust2");
        CHECK(info.folder == "cstrike" && info.game == "Counter-Strike" && info.appid == 240);
        CHECK(info.effective_appid() == 240);
        CHECK(info.players == 12 && info.max_players == 24 && info.bots == 2);
        CHECK(info.server_type == 'd' && info.environment == 'l' && info.visibility == 1 && info.vac == 1);
        CHECK(info.version == "1.0.0.85" && !info.has_port && !info.has_steamid && !info.has_gameid);

        // A2S_INFO with partial EDF (keywords + gameid only)
        auto part_edf = sample_info_payload(true, kEdfKeywords | kEdfGameId);
        CHECK(parse_info(part_edf.data(), part_edf.size(), info, err));
        CHECK(!info.has_port && !info.has_steamid && !info.has_sourcetv);
        CHECK(info.has_keywords && info.keywords == "coop,vanilla,ranked");
        CHECK(info.has_gameid && info.gameid == kFakeGameId && info.effective_appid() == 3405020u);

        // A2S_INFO with full EDF
        auto with_edf = sample_info_payload(true);
        CHECK(parse_info(with_edf.data(), with_edf.size(), info, err));
        CHECK(info.has_port && info.port == 27015);
        CHECK(info.has_steamid && info.steamid == kFakeServerSteamId);
        CHECK(info.has_sourcetv && info.sourcetv_port == 27020 && info.sourcetv_name == "SourceTV Relay");
        CHECK(info.has_keywords && info.keywords == "coop,vanilla,ranked");
        CHECK(info.has_gameid && info.gameid == kFakeGameId);
        CHECK(info.effective_appid() == 3405020u);

        // Truncating A2S_INFO at any point inside required fields or EDF fails cleanly without OOB
        for (size_t cut = 0; cut < no_edf.size(); ++cut) {
            ServerInfo tmp;
            CHECK(!parse_info(no_edf.data(), cut, tmp, err));
        }
        for (size_t cut = no_edf.size() + 1; cut < with_edf.size(); ++cut) {
            ServerInfo tmp;
            CHECK(!parse_info(with_edf.data(), cut, tmp, err));
        }

        // A2S_PLAYER (0 players and 2 players)
        const uint8_t zero_players[] = {kRespPlayer, 0};
        std::vector<PlayerInfo> players;
        CHECK(parse_players(zero_players, sizeof zero_players, players, err) && players.empty());

        auto players_pkt = sample_players_payload();
        CHECK(parse_players(players_pkt.data(), players_pkt.size(), players, err));
        CHECK(players.size() == 2);
        CHECK(players[0].index == 0 && players[0].name == "Alice" && players[0].score == 42 &&
              std::fabs(players[0].duration - 123.5f) < 0.001f);
        CHECK(players[1].index == 1 && players[1].name == "Bob" && players[1].score == -3 &&
              std::fabs(players[1].duration - 9.25f) < 0.001f);
        for (size_t cut = 0; cut < players_pkt.size(); ++cut) {
            CHECK(!parse_players(players_pkt.data(), cut, players, err) && players.empty());
        }

        // A2S_RULES (0 rules and 5 rules)
        const uint8_t zero_rules[] = {kRespRules, 0, 0};
        std::vector<RuleInfo> rules;
        CHECK(parse_rules(zero_rules, sizeof zero_rules, rules, err) && rules.empty());

        auto rules_pkt = sample_rules_payload(5);
        CHECK(parse_rules(rules_pkt.data(), rules_pkt.size(), rules, err));
        CHECK(rules.size() == 5 && rules[0].name == "sv_rule_0" && rules[0].value == "value_0");
        CHECK(rules[4].name == "sv_rule_4" && rules[4].value == "value_68");
        for (size_t cut = 0; cut < rules_pkt.size(); ++cut) {
            CHECK(!parse_rules(rules_pkt.data(), cut, rules, err) && rules.empty());
        }
        // Huge declared rule count in a tiny packet must be rejected without allocating
        std::vector<uint8_t> bogus_rules = {kRespRules, 0xff, 0xff, 'a', 0, 'b', 0};
        CHECK(!parse_rules(bogus_rules.data(), bogus_rules.size(), rules, err));
    }

    // ---- 3: split-packet framing & reassembly guards
    {
        SplitAssembler sa;
        std::vector<uint8_t> out;
        Status st = Status::Ok;
        std::string err;

        // Single packet framing
        auto single = wrap_single(sample_info_payload(false));
        CHECK(sa.feed(single.data(), single.size(), out, st, err) == SplitAssembler::FeedResult::Complete);
        CHECK(out == sample_info_payload(false));

        // Out-of-order split packet reassembly + duplicate + mismatched ID
        auto full_rules = sample_rules_payload(25);
        auto wire_rules = wrap_single(full_rules);
        auto frags = split_wire_packet(wire_rules, 0x00112233u, 64);
        CHECK(frags.size() >= 4);

        CHECK(sa.feed(frags[2].data(), frags[2].size(), out, st, err) == SplitAssembler::FeedResult::NeedMore);
        CHECK(sa.feed(frags[2].data(), frags[2].size(), out, st, err) == SplitAssembler::FeedResult::Duplicate);
        auto other = make_split_fragment(0x00445566u, 2, 0, 64, wire_rules.data(), 16);
        CHECK(sa.feed(other.data(), other.size(), out, st, err) == SplitAssembler::FeedResult::IdMismatch);

        // Inconsistent total count resets SplitAssembler so a clean stream works without manual reset
        auto bad_same_id = make_split_fragment(0x00112233u, uint8_t(frags.size() + 1), 0, 64, wire_rules.data(), 16);
        CHECK(sa.feed(bad_same_id.data(), bad_same_id.size(), out, st, err) == SplitAssembler::FeedResult::Error);
        CHECK(st == Status::MalformedPacket);

        CHECK(sa.feed(frags[2].data(), frags[2].size(), out, st, err) == SplitAssembler::FeedResult::NeedMore);
        CHECK(sa.feed(frags[0].data(), frags[0].size(), out, st, err) == SplitAssembler::FeedResult::NeedMore);
        for (size_t i = 1; i < frags.size(); ++i) {
            if (i == 2) continue;
            auto r = sa.feed(frags[i].data(), frags[i].size(), out, st, err);
            if (i + 1 == frags.size()) CHECK(r == SplitAssembler::FeedResult::Complete);
            else CHECK(r == SplitAssembler::FeedResult::NeedMore);
        }
        CHECK(out == full_rules);

        // Reassembled payload missing 0xFFFFFFFF header fails cleanly
        sa.reset();
        const uint8_t no_ff_a[] = {1, 2, 3};
        const uint8_t no_ff_b[] = {4, 5, 6};
        auto nf0 = make_split_fragment(7, 2, 0, 1248, no_ff_a, sizeof no_ff_a);
        auto nf1 = make_split_fragment(7, 2, 1, 1248, no_ff_b, sizeof no_ff_b);
        CHECK(sa.feed(nf0.data(), nf0.size(), out, st, err) == SplitAssembler::FeedResult::NeedMore);
        CHECK(sa.feed(nf1.data(), nf1.size(), out, st, err) == SplitAssembler::FeedResult::Error);
        CHECK(st == Status::MalformedPacket);

        // Compressed split packet rejection (0x80000000 bit)
        sa.reset();
        auto compressed = make_split_fragment(0x80000007u, 2, 0, 1248, wire_rules.data(), 16);
        CHECK(sa.feed(compressed.data(), compressed.size(), out, st, err) == SplitAssembler::FeedResult::Error);
        CHECK(st == Status::CompressedUnsupported);

        // Bad header, truncated headers, zero total, too many fragments, bad index, zero split_size, empty fragment
        const uint8_t short_pkt[3] = {0xff, 0xff, 0xff};
        CHECK(sa.feed(short_pkt, 3, out, st, err) == SplitAssembler::FeedResult::Error && st == Status::MalformedPacket);
        const uint8_t empty_single[4] = {0xff, 0xff, 0xff, 0xff};
        CHECK(sa.feed(empty_single, 4, out, st, err) == SplitAssembler::FeedResult::Error && st == Status::MalformedPacket);
        const uint8_t bad_hdr[5] = {1, 2, 3, 4, 5};
        CHECK(sa.feed(bad_hdr, 5, out, st, err) == SplitAssembler::FeedResult::Error && st == Status::MalformedPacket);
        const uint8_t trunc_split[11] = {0xfe, 0xff, 0xff, 0xff, 1, 0, 0, 0, 2, 0, 0};
        CHECK(sa.feed(trunc_split, 11, out, st, err) == SplitAssembler::FeedResult::Error && st == Status::MalformedPacket);

        auto bad_total0 = make_split_fragment(1, 0, 0, 1248, wire_rules.data(), 10);
        CHECK(sa.feed(bad_total0.data(), bad_total0.size(), out, st, err) == SplitAssembler::FeedResult::Error &&
              st == Status::MalformedPacket);

        auto too_many = make_split_fragment(1, kMaxSplitPackets + 1, 0, 1248, wire_rules.data(), 10);
        CHECK(sa.feed(too_many.data(), too_many.size(), out, st, err) == SplitAssembler::FeedResult::Error &&
              st == Status::TooManyFragments);

        auto bad_idx = make_split_fragment(1, 2, 2, 1248, wire_rules.data(), 10);
        CHECK(sa.feed(bad_idx.data(), bad_idx.size(), out, st, err) == SplitAssembler::FeedResult::Error &&
              st == Status::MalformedPacket);

        auto bad_sz = make_split_fragment(1, 2, 0, 0, wire_rules.data(), 10);
        CHECK(sa.feed(bad_sz.data(), bad_sz.size(), out, st, err) == SplitAssembler::FeedResult::Error &&
              st == Status::MalformedPacket);

        auto empty_frag = make_split_fragment(1, 2, 0, 1248, wire_rules.data(), 0);
        CHECK(sa.feed(empty_frag.data(), empty_frag.size(), out, st, err) == SplitAssembler::FeedResult::Error &&
              st == Status::MalformedPacket);

        // PayloadTooLarge guard across fragments
        sa.reset();
        std::vector<uint8_t> big(8192, 0xaa);
        for (uint8_t i = 0; i < 33; ++i) {
            auto f = make_split_fragment(99, 40, i, 8192, big.data(), big.size());
            auto r = sa.feed(f.data(), f.size(), out, st, err);
            if (i == 32) {
                CHECK(r == SplitAssembler::FeedResult::Error && st == Status::PayloadTooLarge);
            } else {
                CHECK(r == SplitAssembler::FeedResult::NeedMore);
            }
        }
    }

    // ---- 4: real IPv4 loopback UDP queries (challenge, players, split rules, errors, timeout)
    {
        LoopbackServer srv;
        CHECK(srv.start(LoopbackServer::Mode::Normal));

        auto info = query_info("127.0.0.1", srv.port, 1000);
        CHECK(info.ok());
        CHECK(info.value.name == "Test Source Server" && info.value.map == "de_dust2");
        CHECK(info.value.has_steamid && info.value.steamid == kFakeServerSteamId);
        CHECK(info.value.effective_appid() == 3405020u);

        auto players = query_players("127.0.0.1", srv.port, 1000);
        CHECK(players.ok() && players.value.size() == 2);
        CHECK(players.value[0].name == "Alice" && players.value[1].name == "Bob");

        auto rules = query_rules("127.0.0.1", srv.port, 1000);
        CHECK(rules.ok() && rules.value.size() == 18);
        CHECK(rules.value[0].name == "sv_rule_0" && rules.value[17].name == "sv_rule_17");
    }

    {
        LoopbackServer loop_srv;
        CHECK(loop_srv.start(LoopbackServer::Mode::ChallengeLoop));
        auto r = query_info("127.0.0.1", loop_srv.port, 1000, 2);
        CHECK(!r.ok() && r.status == Status::ChallengeLimit);
    }

    {
        LoopbackServer comp_srv;
        CHECK(comp_srv.start(LoopbackServer::Mode::CompressedSplit));
        auto r = query_rules("127.0.0.1", comp_srv.port, 1000);
        CHECK(!r.ok() && r.status == Status::CompressedUnsupported);
    }

    {
        LoopbackServer wrong_srv;
        CHECK(wrong_srv.start(LoopbackServer::Mode::WrongType));
        auto r = query_info("127.0.0.1", wrong_srv.port, 1000);
        CHECK(!r.ok() && r.status == Status::UnexpectedResponse);
    }

    {
        LoopbackServer flood_srv;
        CHECK(flood_srv.start(LoopbackServer::Mode::DuplicateFlood));
        auto r = query_rules("127.0.0.1", flood_srv.port, 80);
        CHECK(!r.ok() && r.status == Status::Timeout);
    }

    {
        LoopbackServer silent_srv;
        CHECK(silent_srv.start(LoopbackServer::Mode::Silent));
        auto r = query_info("127.0.0.1", silent_srv.port, 60);
        CHECK(!r.ok() && r.status == Status::Timeout);
        CHECK(silent_srv.requests.load() >= 1);
    }

    {
        auto bad = query_info("", 27015);
        CHECK(!bad.ok() && bad.status == Status::InvalidArgument);
        auto bad_port = query_players("127.0.0.1", 0);
        CHECK(!bad_port.ok() && bad_port.status == Status::InvalidArgument);
        auto bad_to = query_rules("127.0.0.1", 27015, 0);
        CHECK(!bad_to.ok() && bad_to.status == Status::InvalidArgument);
    }

    puts("STEAM-A2S PASS: A2S_INFO/PLAYER/RULES wire codec, EDF, split-packet reassembly, challenge-response, loopback UDP & timeout");
    return 0;
}
