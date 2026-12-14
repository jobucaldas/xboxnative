// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Pure Steam CM websocket binary frame helpers (no WinRT or zlib dependencies)
// Wire format matches steam-user's CM websocket transport:
// [u32le rawEMsg][u32le protoHeaderLen][protoHeaderBytes][bodyBytes],
// where rawEMsg = EMsg | PB_PROTOMASK for protobuf-framed messages
#include "steam_wire.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

enum {
    EMSG_Multi = 1,
    EMSG_ClientLogon = 5514,
    EMSG_ClientLogOnResponse = 751,
};

constexpr uint32_t PB_PROTOMASK = 0x80000000u;

// Appends a 32-bit little-endian integer to `o`
inline void put_u32le(std::string& o, uint32_t v) {
    for (int i = 0; i < 4; i++) o += static_cast<char>((v >> (8 * i)) & 0xFFu);
}

// Reads a 32-bit little-endian integer from `s` at `off` (0 when out of bounds)
inline uint32_t get_u32le(const std::string& s, size_t off) {
    if (off > s.size() || s.size() - off < 4) return 0;
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v |= static_cast<uint32_t>(static_cast<uint8_t>(s[off + i])) << (8 * i);
    return v;
}

// Decoded header and payload slices of a protobuf-framed CM websocket packet
struct CmHeader {
    uint32_t emsg = 0;
    bool isProto = false;
    std::string headerBytes, bodyBytes;
};

// Encodes a protobuf-framed CM packet: [emsg | PB_PROTOMASK][headerLen][header][body]
inline std::string cm_build_frame(uint32_t emsg, const std::string& header, const std::string& body) {
    std::string f;
    f.reserve(8 + header.size() + body.size());
    put_u32le(f, emsg | PB_PROTOMASK);
    put_u32le(f, static_cast<uint32_t>(header.size()));
    f += header;
    f += body;
    return f;
}

// Parses a binary CM frame into `h`; returns false on truncated or non-protobuf frames
inline bool cm_parse_frame(const std::string& f, CmHeader& h) {
    if (f.size() < 8) return false;
    const uint32_t raw = get_u32le(f, 0);
    h.isProto = (raw & PB_PROTOMASK) != 0;
    h.emsg = raw & ~PB_PROTOMASK;
    if (!h.isProto) return false;   // phase 1 only speaks protobuf-framed messages (true for all CM websocket traffic)
    const uint32_t hlen = get_u32le(f, 4);
    if (static_cast<size_t>(hlen) > f.size() - 8) return false;
    h.headerBytes = f.substr(8, hlen);
    h.bodyBytes = f.substr(8 + static_cast<size_t>(hlen));
    return true;
}

// Expands EMSG_Multi (1) recursively into individual frames up to depth 4
// `gunzip(in, out, sizeHint)` inflates gzipped Multi payloads and returns true on success
template <class Gunzip>
inline void cm_flatten(const std::string& frame, std::vector<std::string>& out, Gunzip&& gunzip, int depth = 0) {
    CmHeader h;
    if (!cm_parse_frame(frame, h)) { out.push_back(frame); return; }
    if (h.emsg != EMSG_Multi || depth > 4) { out.push_back(frame); return; }
    auto f = pb_parse(h.bodyBytes);
    auto sz = pb_get(f, 1), body = pb_get(f, 2);
    if (!body) return;
    std::string raw;
    if (sz && sz->u) {
        if (!gunzip(body->s, raw, static_cast<size_t>(sz->u))) return;
    } else {
        raw = body->s;
    }
    size_t i = 0;
    while (i + 4 <= raw.size()) {
        const uint32_t n = get_u32le(raw, i);
        i += 4;
        if (static_cast<size_t>(n) > raw.size() - i) break;
        cm_flatten(raw.substr(i, n), out, gunzip, depth + 1);
        i += n;
    }
}
