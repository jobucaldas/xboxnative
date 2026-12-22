// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Portable Steam wire helpers shared by the launcher and its native tests:
// minimal protobuf encode/parse and the PICS appinfo VDF text parser.
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

// ---------------------------------------------------------------- Steam client protocol
constexpr uint32_t SteamClientProtocolVersion = 65580;

// ---------------------------------------------------------------- minimal protobuf
inline void pb_varint(std::string& o, uint64_t v) {
    while (v >= 0x80u) { o.push_back(static_cast<char>((v & 0x7Fu) | 0x80u)); v >>= 7; }
    o.push_back(static_cast<char>(v));
}
inline void pb_u(std::string& o, int f, uint64_t v) { pb_varint(o, static_cast<uint64_t>(f) << 3); pb_varint(o, v); }
inline void pb_s(std::string& o, int f, const std::string& s) {
    pb_varint(o, (static_cast<uint64_t>(f) << 3) | 2u);
    pb_varint(o, static_cast<uint64_t>(s.size()));
    o.append(s);
}
inline void pb_fixed64(std::string& o, int f, uint64_t v) {
    pb_varint(o, (static_cast<uint64_t>(f) << 3) | 1u);
    for (int i = 0; i < 8; i++) o.push_back(static_cast<char>((v >> (8 * i)) & 0xFFu));
}
struct PBField { int f, wt; uint64_t u; std::string s; };
inline std::vector<PBField> pb_parse(const std::string& d) {
    std::vector<PBField> out; size_t i = 0;
    auto rv = [&](uint64_t& v) {
        v = 0; unsigned sh = 0;
        while (i < d.size()) {
            if (sh >= 64u) return false;
            const uint8_t b = static_cast<uint8_t>(d[i++]);
            v |= static_cast<uint64_t>(b & 0x7Fu) << sh;
            if ((b & 0x80u) == 0u) return true;
            sh += 7u;
        }
        return false;
    };
    while (i < d.size()) {
        uint64_t tag = 0; if (!rv(tag)) break;
        PBField p{static_cast<int>(tag >> 3), static_cast<int>(tag & 7u), 0, {}};
        if (p.wt == 0) { if (!rv(p.u)) break; }
        else if (p.wt == 2) {
            uint64_t n = 0;
            if (!rv(n) || n > d.size() - i) break;
            p.s.assign(d, i, static_cast<size_t>(n));
            i += static_cast<size_t>(n);
        }
        else if (p.wt == 1) { if (d.size() - i < 8u) break; std::memcpy(&p.u, d.data() + i, 8u); i += 8u; }
        else if (p.wt == 5) { if (d.size() - i < 4u) break; uint32_t v32 = 0; std::memcpy(&v32, d.data() + i, 4u); p.u = v32; i += 4u; }
        else break;
        out.push_back(std::move(p));
    }
    return out;
}
inline const PBField* pb_get(const std::vector<PBField>& v, int f) { for (const auto& x : v) if (x.f == f) return &x; return nullptr; }

// ---------------------------------------------------------------- VDF text parser (PICS appinfo buffer)
struct Vdf {
    std::string val; bool obj = false; std::vector<std::string> keys; std::vector<Vdf> kids;
    const Vdf* get(const std::string& k) const { for (size_t i = 0; i < keys.size(); i++) if (keys[i] == k) return &kids[i]; return nullptr; }
    const Vdf* at(std::initializer_list<const char*> p) const { const Vdf* c = this; for (auto k : p) { if (!c) return nullptr; c = c->get(k); } return c; }
    std::string str(std::initializer_list<const char*> p, const std::string& d = "") const { const Vdf* c = at(p); return c && !c->obj ? c->val : d; }
};
inline bool vdf_tok(const std::string& s, size_t& i, std::string& tok, int& kind) {   // kind: 0 string, 1 '{', 2 '}'
    if (i == 0 && s.size() >= 3 &&
        static_cast<unsigned char>(s[0]) == 0xEF &&
        static_cast<unsigned char>(s[1]) == 0xBB &&
        static_cast<unsigned char>(s[2]) == 0xBF) {
        i = 3;
    }
    for (;;) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n' || s[i] == 0)) i++;
        if (i + 1 < s.size() && s[i] == '/' && s[i + 1] == '/') { while (i < s.size() && s[i] != '\n') i++; continue; }
        break;
    }
    if (i >= s.size()) return false;
    if (s[i] == '{') { kind = 1; i++; return true; }
    if (s[i] == '}') { kind = 2; i++; return true; }
    kind = 0; tok.clear();
    if (s[i] == '"') {
        i++;
        while (i < s.size() && s[i] != '"') { if (s[i] == '\\' && i + 1 < s.size()) { i++; char c = s[i]; tok += c == 'n' ? '\n' : c == 't' ? '\t' : c; } else tok += s[i]; i++; }
        i++; return true;
    }
    while (i < s.size() && !strchr(" \t\r\n{}\"", s[i])) tok += s[i++];
    return true;
}
inline bool vdf_block(const std::string& s, size_t& i, Vdf& out, int depth) {   // parses until '}' or EOF
    if (depth > 64) return false;
    out.obj = true;
    for (;;) {
        std::string k; int kind; if (!vdf_tok(s, i, k, kind)) return true;
        if (kind == 2) return true;
        if (kind == 1) return false;
        std::string v; if (!vdf_tok(s, i, v, kind)) return false;
        out.keys.push_back(k); out.kids.emplace_back();
        if (kind == 1) { if (!vdf_block(s, i, out.kids.back(), depth + 1)) return false; }
        else if (kind == 0) { out.kids.back().val = v; }
        else return false;
    }
}
inline bool vdf_parse(const std::string& s, Vdf& root) { size_t i = 0; return vdf_block(s, i, root, 0); }
