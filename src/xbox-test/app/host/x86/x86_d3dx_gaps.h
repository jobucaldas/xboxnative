// SPDX-License-Identifier: GPL-3.0-or-later
// PE32 x86 routes required by Wine's d3dx9_43.dll donor (issue #505):
// ole32 HGLOBAL-backed IStream and gdi32 font/layout queries.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

namespace x86 {

struct Guest;

namespace d3dx_gaps {

struct StreamBacking {
    uint32_t hglobal = 0;
    bool delete_on_release = false;
    uint32_t size = 0;
    std::vector<uint8_t> data;
};

struct MemStream {
    uint32_t obj = 0;
    uint32_t refs = 1;
    uint32_t pos = 0;
    std::shared_ptr<StreamBacking> backing;
};

struct State {
    std::map<uint32_t, MemStream> streams;
    std::map<const ThunkTable*, uint32_t> vtables;
};

inline void sync_hglobal(Guest& g, StreamBacking& b) {
    if (!b.hglobal) return;
    if (g.heap.size_of(b.hglobal) < b.size) {
        uint32_t next = g.heap.alloc(std::max<uint32_t>(b.size, 16u));
        if (b.size) g.mem.write_bytes(next, b.data.data(), b.size);
        g.heap.release(b.hglobal);
        b.hglobal = next;
    } else if (b.size) {
        g.mem.write_bytes(b.hglobal, b.data.data(), b.size);
    }
}

inline void pull_hglobal(Guest& g, StreamBacking& b) {
    if (!b.hglobal) return;
    uint32_t cap = g.heap.size_of(b.hglobal);
    if (cap > b.data.size()) {
        b.data.resize(cap);
        b.size = cap;
    }
    if (cap) {
        auto bytes = g.mem.read_bytes(b.hglobal, cap);
        std::memcpy(b.data.data(), bytes.data(), cap);
    }
}

inline bool is_stream_iid(Guest& g, uint32_t riid) {
    if (!riid) return false;
    // IID_IUnknown or IID_IStream
    static const uint8_t kIUnknown[16] = {
        0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xC0,0x00,0x00,0x00,0x00,0x00,0x00,0x46};
    static const uint8_t kIStream[16] = {
        0x0C,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xC0,0x00,0x00,0x00,0x00,0x00,0x00,0x46};
    static const uint8_t kISeqStream[16] = {
        0x30,0x3A,0x73,0x0C,0x1C,0x2A,0xCE,0x11,0xAD,0xE5,0x00,0xAA,0x00,0x44,0x77,0x3D};
    auto id = g.mem.read_bytes(riid, 16);
    return !std::memcmp(id.data(), kIUnknown, 16) || !std::memcmp(id.data(), kIStream, 16) || !std::memcmp(id.data(), kISeqStream, 16);
}

inline uint32_t stream_vtable(Guest& g, State& st, Cpu& caller) {
    auto found = st.vtables.find(&caller.thunks);
    if (found != st.vtables.end()) return found->second;
    const size_t before = caller.thunks.entries.size();
    uint32_t slots[14]{};
    auto add_slot = [&](unsigned argc, std::function<uint32_t(Cpu&, MemStream&)> fn) -> uint32_t {
        Thunk t{};
        t.dll = "ole32.dll";
        t.name = "IStream";
        t.conv = Conv::Stdcall;
        t.argc = argc;
        t.fn = [&st, fn](Cpu& c) -> uint32_t {
            auto it = st.streams.find(c.arg(0));
            if (it == st.streams.end()) return 0x80070057u; // E_INVALIDARG
            return fn(c, it->second);
        };
        return caller.thunks.add(std::move(t));
    };
    try {
        // 0: QueryInterface(this, riid, ppv)
        slots[0] = add_slot(3, [&g](Cpu& c, MemStream& s) -> uint32_t {
            uint32_t riid = c.arg(1), ppv = c.arg(2);
            if (!ppv) return 0x80004003u; // E_POINTER
            if (is_stream_iid(g, riid)) {
                ++s.refs;
                g.mem.w32(ppv, s.obj);
                return 0u;
            }
            g.mem.w32(ppv, 0u);
            return 0x80004002u; // E_NOINTERFACE
        });
        // 1: AddRef(this)
        slots[1] = add_slot(1, [](Cpu&, MemStream& s) -> uint32_t { return ++s.refs; });
        // 2: Release(this)
        slots[2] = add_slot(1, [&g, &st](Cpu&, MemStream& s) -> uint32_t {
            if (--s.refs > 0) return s.refs;
            uint32_t obj = s.obj;
            if (s.backing && s.backing->delete_on_release && s.backing->hglobal && s.backing.use_count() == 1) {
                g.heap.release(s.backing->hglobal);
                s.backing->hglobal = 0;
            }
            st.streams.erase(obj);
            g.heap.release(obj);
            return 0u;
        });
        // 3: Read(this, pv, cb, pcbRead)
        slots[3] = add_slot(4, [&g](Cpu& c, MemStream& s) -> uint32_t {
            uint32_t pv = c.arg(1), cb = c.arg(2), pcb = c.arg(3);
            if (cb && !pv) return 0x80004003u;
            StreamBacking& b = *s.backing;
            uint32_t avail = s.pos < b.size ? (b.size - s.pos) : 0u;
            uint32_t n = std::min(cb, avail);
            if (n) g.mem.write_bytes(pv, b.data.data() + s.pos, n);
            s.pos += n;
            if (pcb) g.mem.w32(pcb, n);
            return n == cb ? 0u : 1u; // S_OK or S_FALSE
        });
        // 4: Write(this, pv, cb, pcbWritten)
        slots[4] = add_slot(4, [&g](Cpu& c, MemStream& s) -> uint32_t {
            uint32_t pv = c.arg(1), cb = c.arg(2), pcb = c.arg(3);
            if (cb && !pv) return 0x80004003u;
            StreamBacking& b = *s.backing;
            uint64_t end = uint64_t(s.pos) + cb;
            if (end > 64u * 1024u * 1024u) return 0x80030070u; // STG_E_MEDIUMFULL
            if (end > b.data.size()) b.data.resize(size_t(end), 0);
            if (cb) {
                auto bytes = g.mem.read_bytes(pv, cb);
                std::memcpy(b.data.data() + s.pos, bytes.data(), cb);
            }
            s.pos = uint32_t(end);
            if (s.pos > b.size) b.size = s.pos;
            sync_hglobal(g, b);
            if (pcb) g.mem.w32(pcb, cb);
            return 0u;
        });
        // 5: Seek(this, dlibMove(lo,hi), dwOrigin, plibNewPosition)
        slots[5] = add_slot(5, [&g](Cpu& c, MemStream& s) -> uint32_t {
            int64_t move = int64_t(uint64_t(c.arg(1)) | (uint64_t(c.arg(2)) << 32));
            uint32_t origin = c.arg(3), out = c.arg(4);
            StreamBacking& b = *s.backing;
            int64_t base = origin == 0 ? 0 : origin == 1 ? int64_t(s.pos) : origin == 2 ? int64_t(b.size) : -1;
            if (base < 0) return 0x80030001u; // STG_E_INVALIDFUNCTION
            int64_t next = base + move;
            if (next < 0 || next > 64ll * 1024ll * 1024ll) return 0x80030001u;
            s.pos = uint32_t(next);
            if (out) g.mem.w64(out, uint64_t(s.pos));
            return 0u;
        });
        // 6: SetSize(this, libNewSize(lo,hi))
        slots[6] = add_slot(3, [&g](Cpu& c, MemStream& s) -> uint32_t {
            uint64_t next = uint64_t(c.arg(1)) | (uint64_t(c.arg(2)) << 32);
            if (next > 64u * 1024u * 1024u) return 0x80030070u;
            StreamBacking& b = *s.backing;
            b.data.resize(size_t(next), 0);
            b.size = uint32_t(next);
            sync_hglobal(g, b);
            return 0u;
        });
        // 7: CopyTo(this, pstm, cb(lo,hi), pcbRead, pcbWritten)
        slots[7] = add_slot(6, [&g, &st](Cpu& c, MemStream& s) -> uint32_t {
            uint32_t dst_ptr = c.arg(1);
            uint64_t cb = uint64_t(c.arg(2)) | (uint64_t(c.arg(3)) << 32);
            uint32_t pcb_read = c.arg(4), pcb_written = c.arg(5);
            auto it = st.streams.find(dst_ptr);
            if (it == st.streams.end()) return 0x80070057u;
            StreamBacking& sb = *s.backing;
            uint32_t avail = s.pos < sb.size ? (sb.size - s.pos) : 0u;
            uint32_t n = uint32_t(std::min<uint64_t>(cb, avail));
            if (n) {
                MemStream& d = it->second;
                StreamBacking& db = *d.backing;
                uint64_t end = uint64_t(d.pos) + n;
                if (end > db.data.size()) db.data.resize(size_t(end), 0);
                std::vector<uint8_t> tmp(sb.data.begin() + s.pos, sb.data.begin() + s.pos + n);
                std::memcpy(db.data.data() + d.pos, tmp.data(), n);
                s.pos += n;
                d.pos = uint32_t(end);
                if (d.pos > db.size) db.size = d.pos;
                sync_hglobal(g, db);
            }
            if (pcb_read) g.mem.w64(pcb_read, n);
            if (pcb_written) g.mem.w64(pcb_written, n);
            return 0u;
        });
        // 8: Commit, 9: Revert, 10: LockRegion, 11: UnlockRegion
        slots[8] = add_slot(2, [](Cpu&, MemStream&) -> uint32_t { return 0u; });
        slots[9] = add_slot(1, [](Cpu&, MemStream&) -> uint32_t { return 0u; });
        slots[10] = add_slot(6, [](Cpu&, MemStream&) -> uint32_t { return 0x80030001u; });
        slots[11] = add_slot(6, [](Cpu&, MemStream&) -> uint32_t { return 0x80030001u; });
        // 12: Stat(this, pstatstg, grfStatFlag)
        slots[12] = add_slot(3, [&g](Cpu& c, MemStream& s) -> uint32_t {
            uint32_t p = c.arg(1);
            if (!p) return 0x80004003u;
            std::vector<uint8_t> z(72, 0);
            g.mem.write_bytes(p, z.data(), 72);
            g.mem.w32(p + 4, 2u); // STGTY_STREAM
            g.mem.w64(p + 8, uint64_t(s.backing->size));
            return 0u;
        });
        // 13: Clone(this, ppstm)
        slots[13] = add_slot(2, [&g, &st](Cpu& c, MemStream& s) -> uint32_t {
            uint32_t out = c.arg(1);
            if (!out) return 0x80004003u;
            uint32_t vtable = stream_vtable(g, st, c);
            MemStream clone;
            clone.obj = g.heap.alloc(4);
            clone.pos = s.pos;
            clone.backing = s.backing;
            g.mem.w32(clone.obj, vtable);
            uint32_t clone_obj = clone.obj;
            st.streams.emplace(clone_obj, std::move(clone));
            g.mem.w32(out, clone_obj);
            return 0u;
        });
    } catch (...) {
        caller.thunks.truncate(before);
        throw;
    }
    uint32_t vtable = g.heap.alloc(sizeof(slots));
    for (size_t i = 0; i < 14; ++i) g.mem.w32(vtable + uint32_t(i * 4), slots[i]);
    st.vtables[&caller.thunks] = vtable;
    return vtable;
}

inline uint32_t make_stream(Guest& g, State& st, Cpu& caller, uint32_t hglobal, bool delete_on_release) {
    uint32_t vtable = stream_vtable(g, st, caller);
    auto backing = std::make_shared<StreamBacking>();
    backing->hglobal = hglobal ? hglobal : g.heap.alloc(16u);
    backing->delete_on_release = delete_on_release;
    if (hglobal) pull_hglobal(g, *backing);
    MemStream s;
    s.obj = g.heap.alloc(4);
    g.mem.w32(s.obj, vtable);
    s.backing = std::move(backing);
    uint32_t obj = s.obj;
    st.streams.emplace(obj, std::move(s));
    return obj;
}

} // namespace d3dx_gaps

inline void register_d3dx_gaps(Guest& g) {
    auto st = std::make_shared<d3dx_gaps::State>();

    // ole32.dll!CreateStreamOnHGlobal(HGLOBAL, BOOL, LPSTREAM*)
    g.reg.add("ole32.dll", "CreateStreamOnHGlobal", Conv::Stdcall, 3, [&g, st](Cpu& c) -> uint32_t {
        uint32_t hglobal = c.arg(0), del = c.arg(1), ppstm = c.arg(2);
        if (!ppstm) return 0x80070057u; // E_INVALIDARG
        uint32_t obj = d3dx_gaps::make_stream(g, *st, c, hglobal, del != 0);
        g.mem.w32(ppstm, obj);
        return 0u;
    });

    // ole32.dll!GetHGlobalFromStream(LPSTREAM, HGLOBAL*)
    g.reg.add("ole32.dll", "GetHGlobalFromStream", Conv::Stdcall, 2, [&g, st](Cpu& c) -> uint32_t {
        uint32_t pstm = c.arg(0), out = c.arg(1);
        if (!out) return 0x80070057u;
        auto it = st->streams.find(pstm);
        if (it == st->streams.end()) { g.mem.w32(out, 0u); return 0x80070057u; }
        g.mem.w32(out, it->second.backing->hglobal);
        return 0u;
    });

    // gdi32.dll!GetTextExtentExPointW(HDC, LPCWSTR, int, int, LPINT, LPINT, LPSIZE)
    g.reg.add("gdi32.dll", "GetTextExtentExPointW", Conv::Stdcall, 7, [&g](Cpu& c) -> uint32_t {
        uint32_t hdc = c.arg(0), text = c.arg(1), len = c.arg(2);
        int max_extent = int(c.arg(3));
        uint32_t fit_ptr = c.arg(4), dx_ptr = c.arg(5), size_ptr = c.arg(6);
        if (!hdc || !size_ptr || int(len) < 0) return 0u;
        int count = int(len);
        int fit = 0;
        for (int i = 0; i < count; ++i) {
            (void)text;
            int w = (i + 1) * 8;
            if (dx_ptr) g.mem.w32(dx_ptr + uint32_t(i * 4), uint32_t(w));
            if (w <= max_extent) fit = i + 1;
        }
        if (fit_ptr) g.mem.w32(fit_ptr, uint32_t(fit));
        g.mem.w32(size_ptr, uint32_t(count * 8));
        g.mem.w32(size_ptr + 4, 16u);
        return 1u;
    });

    // gdi32.dll!GetGlyphIndicesW(HDC, LPCWSTR, int, LPWORD, DWORD)
    g.reg.add("gdi32.dll", "GetGlyphIndicesW", Conv::Stdcall, 5, [&g](Cpu& c) -> uint32_t {
        uint32_t hdc = c.arg(0), text = c.arg(1), pgi = c.arg(3);
        int count = int(c.arg(2));
        if (!hdc || !text || !pgi || count < 0) return 0xffffffffu; // GDI_ERROR
        for (int i = 0; i < count; ++i) {
            uint16_t ch = uint16_t(g.mem.r(text + uint32_t(i * 2), 2));
            g.mem.w(pgi + uint32_t(i * 2), ch, 2);
        }
        return uint32_t(count);
    });

    // Glyph widths are fixed at 8 pixels with no side bearings. Ranges are checked as 64-bit sums before any write:
    // out holds cgi entries of `stride` bytes, and pgi, when given, is read as cgi WORD glyph indices.
    auto glyph_buffers_ok = [&g](uint32_t cgi, uint32_t pgi, uint32_t out, uint32_t stride) -> bool {
        const uint64_t out_len = uint64_t(cgi) * stride;
        if (out_len && (uint64_t(out) + out_len > (1ull << 32) || !g.mem.range_accessible(out, uint32_t(out_len), PROT_W))) return false;
        const uint64_t gi_len = uint64_t(cgi) * 2;
        if (pgi && gi_len && (uint64_t(pgi) + gi_len > (1ull << 32) || !g.mem.range_accessible(pgi, uint32_t(gi_len), PROT_R))) return false;
        return true;
    };
    // gdi32.dll!GetCharABCWidthsI(HDC, UINT, UINT, LPWORD, LPABC)
    g.reg.add("gdi32.dll", "GetCharABCWidthsI", Conv::Stdcall, 5, [&g, glyph_buffers_ok](Cpu& c) -> uint32_t {
        const uint32_t hdc = c.arg(0), cgi = c.arg(2), pgi = c.arg(3), out = c.arg(4);
        if (!hdc || !out || !glyph_buffers_ok(cgi, pgi, out, 12)) return 0u;
        for (uint32_t i = 0; i < cgi; ++i) {
            g.mem.w32(out + 12u * i, 0u);      // abcA
            g.mem.w32(out + 12u * i + 4, 8u);  // abcB
            g.mem.w32(out + 12u * i + 8, 0u);  // abcC
        }
        return 1u;
    });

    // gdi32.dll!GetCharWidthI(HDC, UINT, UINT, LPWORD, LPINT)
    g.reg.add("gdi32.dll", "GetCharWidthI", Conv::Stdcall, 5, [&g, glyph_buffers_ok](Cpu& c) -> uint32_t {
        const uint32_t hdc = c.arg(0), cgi = c.arg(2), pgi = c.arg(3), out = c.arg(4);
        if (!hdc || !out || !glyph_buffers_ok(cgi, pgi, out, 4)) return 0u;
        for (uint32_t i = 0; i < cgi; ++i) g.mem.w32(out + 4u * i, 8u);
        return 1u;
    });

    // gdi32.dll!GetCharacterPlacementW(HDC, LPCWSTR, int, int, LPGCP_RESULTSW, DWORD)
    g.reg.add("gdi32.dll", "GetCharacterPlacementW", Conv::Stdcall, 6, [&g](Cpu& c) -> uint32_t {
        uint32_t hdc = c.arg(0), text = c.arg(1), results = c.arg(4);
        int count = int(c.arg(2));
        if (!hdc || !text || !results || count < 0) return 0u;
        uint32_t struct_size = g.mem.r32(results);
        if (struct_size < 36u) return 0u;
        uint32_t lp_out = g.mem.r32(results + 4);
        uint32_t lp_order = g.mem.r32(results + 8);
        uint32_t lp_dx = g.mem.r32(results + 12);
        uint32_t lp_caret = g.mem.r32(results + 16);
        uint32_t lp_class = g.mem.r32(results + 20);
        uint32_t lp_glyphs = g.mem.r32(results + 24);
        for (int i = 0; i < count; ++i) {
            uint16_t ch = uint16_t(g.mem.r(text + uint32_t(i * 2), 2));
            if (lp_out) g.mem.w(lp_out + uint32_t(i * 2), ch, 2);
            if (lp_order) g.mem.w32(lp_order + uint32_t(i * 4), uint32_t(i));
            if (lp_dx) g.mem.w32(lp_dx + uint32_t(i * 4), 8u);
            if (lp_caret) g.mem.w32(lp_caret + uint32_t(i * 4), uint32_t(i * 8));
            if (lp_class) g.mem.w8(lp_class + uint32_t(i), 0u);
            if (lp_glyphs) g.mem.w(lp_glyphs + uint32_t(i * 2), ch, 2);
        }
        g.mem.w32(results + 28, uint32_t(count)); // nGlyphs
        g.mem.w32(results + 32, uint32_t(count)); // nMaxFit
        return (16u << 16) | uint32_t(count * 8);
    });

    // gdi32.dll!GetOutlineTextMetricsW(HDC, UINT, LPOUTLINETEXTMETRICW)
    g.reg.add("gdi32.dll", "GetOutlineTextMetricsW", Conv::Stdcall, 3, [&g](Cpu& c) -> uint32_t {
        constexpr uint32_t kSize = 216u; // sizeof(OUTLINETEXTMETRICW) on PE32 x86
        uint32_t hdc = c.arg(0), cb = c.arg(1), out = c.arg(2);
        if (!hdc) return 0u;
        if (!out || cb == 0u) return kSize;
        if (cb < kSize) return 0u;
        std::vector<uint8_t> z(kSize, 0);
        g.mem.write_bytes(out, z.data(), kSize);
        g.mem.w32(out, kSize);              // otmSize
        // TEXTMETRICW at +4: tmHeight=16, tmAscent=12, tmDescent=4, tmAveCharWidth=8, tmMaxCharWidth=8, tmWeight=400
        g.mem.w32(out + 4, 16u);
        g.mem.w32(out + 8, 12u);
        g.mem.w32(out + 12, 4u);
        g.mem.w32(out + 24, 8u);
        g.mem.w32(out + 28, 8u);
        g.mem.w32(out + 32, 400u);
        g.mem.w32(out + 96, 16u);           // otmEMSquare
        g.mem.w32(out + 100, 12u);          // otmAscent
        g.mem.w32(out + 104, uint32_t(-4)); // otmDescent
        g.mem.w32(out + 136, 12u);          // otmMacAscent
        g.mem.w32(out + 140, uint32_t(-4)); // otmMacDescent
        return kSize;
    });

    // gdi32.dll!ScriptBreak(const WCHAR*, int, const SCRIPT_ANALYSIS*, SCRIPT_LOGATTR*)
    g.reg.add("gdi32.dll", "ScriptBreak", Conv::Stdcall, 4, [&g](Cpu& c) -> uint32_t {
        uint32_t chars = c.arg(0), psa = c.arg(2), logattr = c.arg(3);
        int count = int(c.arg(1));
        if (!chars || count <= 0 || !psa || !logattr) return 0x80070057u; // E_INVALIDARG
        auto is_ws = [](uint16_t ch) { return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n'; };
        bool prev_ws = true;
        for (int i = 0; i < count; ++i) {
            uint16_t ch = uint16_t(g.mem.r(chars + uint32_t(i * 2), 2));
            bool ws = is_ws(ch);
            uint8_t attr = 0x04u; // fCharStop
            if (ws) attr |= 0x02u; // fWhiteSpace
            if (i > 0 && prev_ws && !ws) attr |= 0x09u; // fSoftBreak | fWordStop
            else if (i == 0 && !ws) attr |= 0x08u;      // fWordStop
            g.mem.w8(logattr + uint32_t(i), attr);
            prev_ws = ws;
        }
        return 0u; // S_OK
    });
}

} // namespace x86
