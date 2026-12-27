// SPDX-License-Identifier: GPL-3.0-or-later
// Wave 5B PE32 x86 kernel32.dll tail routes (74 exports).
// Portable, host-testable implementations with no desktop-only headers.
// Pure and guest-stateful APIs implement real Win32 semantics; unsupported OS
// facilities validate inputs and handles and fail honestly.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include "x86_guest.h"

namespace x86 {

struct K32TailState {
    struct ActCtx { uint32_t refs = 1; };
    std::map<uint32_t, ActCtx> actctx;
    uint32_t actctx_serial = 0;
    uint32_t active_actctx = 0;
    std::map<uint32_t, uint32_t> actctx_cookies;
    uint32_t actctx_cookie_serial = 0;

    std::set<uint32_t> init_once_owned;

    struct JobObject {
        std::u16string name;
        bool assigned = false;
        std::map<uint32_t, std::vector<uint8_t>> info;
    };
    std::map<uint32_t, JobObject> jobs;
    std::map<std::u16string, uint32_t> job_names;
    uint32_t job_serial = 0;
    uint32_t assigned_job = 0;

    struct AtomEntry { std::u16string key; uint32_t refs = 0; uint16_t id = 0; };
    std::map<std::u16string, uint16_t> atoms;
    std::map<uint16_t, AtomEntry> atom_by_id;

    std::map<uint32_t, uint32_t> heap_locks;
    std::map<uint32_t, bool> thread_priority_boost_disabled;

    uint32_t priority_class = 0x20u;  // NORMAL_PRIORITY_CLASS
    uint32_t stack_guarantee = 0;
    uint64_t peak_working_set = 0;
    uint64_t start_tick_ms = 0;
    uint64_t creation_filetime = 0x01D0000080000000ull;
};

namespace k32_tail_detail {

constexpr uint32_t kInvalidHandle = 0xFFFFFFFFu;
constexpr uint32_t kCurrentProcess = 0xFFFFFFFFu;
constexpr uint32_t kCurrentThread = 0xFFFFFFFEu;
constexpr uint32_t kProcessHeap = 0x50000000u;

constexpr uint32_t kErrFileNotFound = 2u;
constexpr uint32_t kErrPathNotFound = 3u;
constexpr uint32_t kErrAccessDenied = 5u;
constexpr uint32_t kErrInvalidHandle = 6u;
constexpr uint32_t kErrNotEnoughMemory = 8u;
constexpr uint32_t kErrGenFailure = 31u;
constexpr uint32_t kErrNotSupported = 50u;
constexpr uint32_t kErrInvalidParameter = 87u;
constexpr uint32_t kErrBufferOverflow = 111u;
constexpr uint32_t kErrCallNotImplemented = 120u;
constexpr uint32_t kErrInsufficientBuffer = 122u;
constexpr uint32_t kErrNotLocked = 158u;
constexpr uint32_t kErrAlreadyExists = 183u;
constexpr uint32_t kErrNoAccess = 998u;
constexpr uint32_t kErrInvalidFlags = 1004u;
constexpr uint32_t kErrInvalidFunction = 1u;

inline bool is_valid_process(const Guest& g, uint32_t h) {
    return h == kCurrentProcess || g.process_handles.count(h) != 0;
}

inline bool is_valid_thread(const Guest& g, uint32_t h) {
    return h == kCurrentThread || g.thread_ids.count(h) != 0 || g.thread_exit_codes.count(h) != 0;
}

inline bool is_valid_heap(const Guest& g, uint32_t h) {
    return h == kProcessHeap || g.heap_handles.count(h) != 0;
}

inline bool is_valid_io_handle(const Guest& g, uint32_t h) {
    return h == Host::H_STDIN || h == Host::H_STDOUT || h == Host::H_STDERR || g.file_handles.count(h) != 0;
}

inline bool is_valid_handle(const Guest& g, const K32TailState& s, uint32_t h) {
    return is_valid_io_handle(g, h) || h == kCurrentProcess || h == kCurrentThread ||
           g.find_handles.count(h) != 0 || g.mapping_handles.count(h) != 0 ||
           g.sync_handles.count(h) != 0 || g.process_handles.count(h) != 0 ||
           g.thread_ids.count(h) != 0 || g.thread_exit_codes.count(h) != 0 ||
           g.sections.count(h) != 0 || s.jobs.count(h) != 0 || s.actctx.count(h) != 0;
}

inline size_t find_live_heap_block(const GuestHeap& heap, uint32_t addr) {
    for (size_t i = 0; i < heap.blocks.size(); ++i) {
        if (heap.blocks[i].addr == addr && !heap.blocks[i].free) return i;
    }
    return heap.blocks.size();
}

inline void zero_guest(Memory& mem, uint32_t addr, uint32_t size) {
    uint8_t zeros[256]{};
    uint32_t done = 0;
    while (done < size) {
        const uint32_t chunk = std::min<uint32_t>(size - done, uint32_t(sizeof(zeros)));
        mem.write_bytes(addr + done, zeros, chunk);
        done += chunk;
    }
}

inline uint32_t realloc_guest_mem(Guest& g, uint32_t h, uint32_t bytes, uint32_t flags) {
    constexpr uint32_t kMoveable = 0x0002u;
    constexpr uint32_t kZeroInit = 0x0040u;
    constexpr uint32_t kModify = 0x0080u;
    constexpr uint32_t kMaxAlloc = 0x08000000u;

    if (!h) { g.set_last_error(kErrInvalidHandle); return 0; }
    const size_t idx = find_live_heap_block(g.heap, h);
    if (idx == g.heap.blocks.size()) { g.set_last_error(kErrInvalidHandle); return 0; }
    if (flags & kModify) { g.set_last_error(0); return h; }
    if (bytes == 0) {
        if (flags & kMoveable) {
            g.heap.release(h);
            g.set_last_error(0);
            return 0;
        }
        g.set_last_error(0);
        return h;
    }
    if (bytes > kMaxAlloc) { g.set_last_error(kErrNotEnoughMemory); return 0; }

    const uint32_t old_size = g.heap.blocks[idx].size;
    const uint32_t old_req = g.heap.blocks[idx].req_size;  // zeroing starts here so the alignment slack is cleared too
    const uint32_t need = (bytes + 7u) & ~7u;
    if (need <= old_size) {
        if (bytes < old_size) zero_guest(g.mem, h + bytes, old_size - bytes);
        if ((flags & kZeroInit) && bytes > old_req) zero_guest(g.mem, h + old_req, bytes - old_req);
        g.heap.blocks[idx].req_size = bytes;
        g.set_last_error(0);
        return h;
    }

    const uint32_t extra = need - old_size;
    // Try in-place expansion into a following free block.
    if (idx + 1 < g.heap.blocks.size() && g.heap.blocks[idx + 1].free && h + old_size == g.heap.blocks[idx + 1].addr &&
        uint64_t(old_size) + g.heap.blocks[idx + 1].size >= need) {
        const uint32_t next_size = g.heap.blocks[idx + 1].size;
        const uint32_t remain = next_size - extra;
        g.heap.blocks[idx].size = need;
        if (remain >= 16u) {
            g.heap.blocks[idx + 1].addr += extra;
            g.heap.blocks[idx + 1].size = remain;
        } else {
            g.heap.blocks[idx].size += remain;
            g.heap.blocks.erase(g.heap.blocks.begin() + static_cast<long>(idx + 1));
        }
        g.heap.blocks[idx].req_size = bytes;
        if (flags & kZeroInit) zero_guest(g.mem, h + old_req, g.heap.blocks[idx].size - old_req);
        g.set_last_error(0);
        return h;
    }
    // Try in-place expansion at the end of the arena.
    if (idx + 1 == g.heap.blocks.size() && g.heap.top == h + old_size &&
        uint64_t(g.heap.top) + extra <= g.heap.limit && g.heap.room_to(uint64_t(g.heap.top) + extra)) {
        g.heap.map_upto(g.heap.top + extra);
        g.heap.blocks[idx].size = need;
        g.heap.top += extra;
        g.heap.blocks[idx].req_size = bytes;
        if (flags & kZeroInit) zero_guest(g.mem, h + old_req, need - old_req);
        g.set_last_error(0);
        return h;
    }
    // Relocate only when MOVEABLE is allowed.
    if (!(flags & kMoveable)) { g.set_last_error(kErrNotEnoughMemory); return 0; }
    if (uint64_t(g.heap.top) + need > g.heap.limit) {
        bool fits_free = false;
        for (const auto& b : g.heap.blocks) if (b.free && b.size >= need) { fits_free = true; break; }
        if (!fits_free) { g.set_last_error(kErrNotEnoughMemory); return 0; }
    }
    const uint32_t p = g.heap.try_realloc(h, bytes);
    if (!p) { g.set_last_error(kErrNotEnoughMemory); return 0; }
    const uint32_t new_size = g.heap.size_of(p);
    if ((flags & kZeroInit) && new_size > old_req) zero_guest(g.mem, p + old_req, new_size - old_req);
    g.set_last_error(0);
    return p;
}

inline char16_t ascii_upper16(char16_t ch) {
    return (ch >= u'a' && ch <= u'z') ? char16_t(ch - (u'a' - u'A')) : ch;
}

inline char16_t fold_upper16(char16_t ch) {
    // ASCII
    if (ch >= 0x0061u && ch <= 0x007Au) return char16_t(ch - 0x0020u);
    // Latin-1 Supplement (skip division sign 0x00F7)
    if (ch >= 0x00E0u && ch <= 0x00F6u) return char16_t(ch - 0x0020u);
    if (ch >= 0x00F8u && ch <= 0x00FEu) return char16_t(ch - 0x0020u);
    if (ch == 0x00FFu) return 0x0178u;
    // Latin Extended-A
    if (ch >= 0x0101u && ch <= 0x012Fu && (ch & 1u)) return char16_t(ch - 1u);
    if (ch >= 0x0133u && ch <= 0x0137u && (ch & 1u)) return char16_t(ch - 1u);
    if (ch >= 0x013Au && ch <= 0x0148u && !(ch & 1u)) return char16_t(ch - 1u);
    if (ch >= 0x014Bu && ch <= 0x0177u && (ch & 1u)) return char16_t(ch - 1u);
    if (ch >= 0x017Au && ch <= 0x017Eu && !(ch & 1u)) return char16_t(ch - 1u);
    if (ch == 0x017Fu) return 0x0053u;
    // Greek and Coptic
    if (ch == 0x03ACu) return 0x0386u;
    if (ch >= 0x03ADu && ch <= 0x03AFu) return char16_t(ch - 0x0025u);
    if (ch >= 0x03B1u && ch <= 0x03C1u) return char16_t(ch - 0x0020u);
    if (ch == 0x03C2u) return 0x03A3u;
    if (ch >= 0x03C3u && ch <= 0x03CBu) return char16_t(ch - 0x0020u);
    if (ch == 0x03CCu) return 0x038Cu;
    if (ch == 0x03CDu) return 0x038Eu;
    if (ch == 0x03CEu) return 0x038Fu;
    // Cyrillic
    if (ch >= 0x0430u && ch <= 0x044Fu) return char16_t(ch - 0x0020u);
    if (ch >= 0x0450u && ch <= 0x045Fu) return char16_t(ch - 0x0050u);
    if (ch >= 0x0461u && ch <= 0x0481u && (ch & 1u)) return char16_t(ch - 1u);
    if (ch >= 0x048Bu && ch <= 0x04BFu && (ch & 1u)) return char16_t(ch - 1u);
    if (ch >= 0x04C2u && ch <= 0x04CEu && !(ch & 1u)) return char16_t(ch - 1u);
    if (ch >= 0x04D1u && ch <= 0x04FFu && (ch & 1u)) return char16_t(ch - 1u);
    return ch;
}

inline std::u16string fold_atom_key(const std::u16string& s) {
    std::u16string out;
    out.reserve(s.size());
    for (char16_t ch : s) out.push_back(fold_upper16(ch));
    return out;
}

inline bool read_wstr_bounded(Memory& mem, uint32_t p, size_t max_chars, std::u16string& out) {
    out.clear();
    for (size_t i = 0; i <= max_chars; ++i) {
        const uint16_t w = uint16_t(mem.r(p + uint32_t(i * 2), 2));
        if (!w) return true;
        if (i == max_chars) return false;
        out.push_back(char16_t(w));
    }
    return false;
}

inline bool parse_int_atom_string(const std::u16string& s, uint16_t& atom_out) {
    if (s.size() < 2 || s[0] != u'#') return false;
    uint32_t v = 0;
    for (size_t i = 1; i < s.size(); ++i) {
        if (s[i] < u'0' || s[i] > u'9') return false;
        v = v * 10u + uint32_t(s[i] - u'0');
        if (v > 0xBFFFu) return false;
    }
    if (v == 0) return false;
    atom_out = uint16_t(v);
    return true;
}

inline bool write_wstr_buf(Memory& mem, uint32_t dst, uint32_t cap, const std::u16string& s, uint32_t& needed_out) {
    needed_out = uint32_t(s.size() + 1);
    if (!cap) return false;
    if (!dst || cap < needed_out) return false;
    for (size_t i = 0; i < s.size(); ++i) mem.w(dst + uint32_t(i * 2), uint32_t(s[i]), 2);
    mem.w(dst + uint32_t(s.size() * 2), 0, 2);
    return true;
}

inline bool read_wstr_count(Memory& mem, uint32_t p, int32_t count, std::u16string& out) {
    constexpr int32_t kMaxUnits = 0x01000000;
    out.clear();
    if (count < -1 || count > kMaxUnits) return false;
    if (count == -1) {
        for (uint32_t i = 0;; ++i) {
            if (i >= uint32_t(kMaxUnits)) return false;
            const uint16_t w = uint16_t(mem.r(p + i * 2, 2));
            if (!w) break;
            out.push_back(char16_t(w));
        }
        return true;
    }
    const uint64_t end = uint64_t(p) + uint64_t(count) * 2ull;
    if (end > 0x100000000ull) return false;
    out.reserve(size_t(count));
    for (int32_t i = 0; i < count; ++i) {
        out.push_back(char16_t(uint16_t(mem.r(p + uint32_t(i * 2), 2))));
    }
    return true;
}

inline bool is_leap_year(int64_t y) {
    return (y % 4 == 0) && (y % 100 != 0 || y % 400 == 0);
}

inline uint16_t days_in_month(int64_t y, uint16_t m) {
    static constexpr uint16_t kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 0;
    if (m == 2 && is_leap_year(y)) return 29;
    return kDays[m - 1];
}

// Howard Hinnant's civil calendar conversions: days since 1970-01-01.
inline int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = unsigned(y - era * 400);
    const unsigned doy = (153u * (m > 2 ? m - 3u : m + 9u) + 2u) / 5u + d - 1u;
    const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097 + int64_t(doe) - 719468;
}

inline void civil_from_days(int64_t z, int64_t& y, unsigned& m, unsigned& d) {
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = unsigned(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    y = int64_t(yoe) + era * 400;
    const unsigned doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    const unsigned mp = (5u * doy + 2u) / 153u;
    d = doy - (153u * mp + 2u) / 5u + 1u;
    m = mp + (mp < 10u ? 3u : -9u);
    y += (m <= 2u);
}

inline bool tz_transition_minutes(const uint16_t rule[8], int64_t year, int64_t& out_min) {
    const uint16_t month = rule[1];
    if (month < 1 || month > 12 || rule[4] > 23 || rule[5] > 59 || rule[6] > 59 || rule[7] > 999) {
        return false;
    }
    int64_t ty = year;
    uint16_t day = 0;
    if (rule[0] != 0) {
        ty = rule[0];
        if (ty < 1601 || ty > 30827) return false;
        day = rule[3];
        if (day < 1 || day > days_in_month(ty, month)) return false;
    } else {
        const uint16_t nth = rule[3];
        const uint16_t target_dow = rule[2];
        if (nth < 1 || nth > 5 || target_dow > 6) return false;
        const int64_t first_z = days_from_civil(year, month, 1);
        int64_t first_dow = (first_z + 4) % 7;
        if (first_dow < 0) first_dow += 7;
        const int64_t delta = (int64_t(target_dow) - first_dow + 7) % 7;
        int64_t d = 1 + delta + int64_t(nth - 1) * 7;
        const int64_t dim = days_in_month(year, month);
        if (nth == 5) {
            while (d > dim) d -= 7;
        } else if (d > dim) {
            return false;
        }
        day = uint16_t(d);
    }
    out_min = days_from_civil(ty, month, day) * 1440 + int64_t(rule[4]) * 60 + int64_t(rule[5]);
    return true;
}

inline bool format_currency_w(const std::u16string& value, uint32_t num_digits, bool leading_zero,
                              uint32_t grouping, const std::u16string& dec_sep,
                              const std::u16string& thou_sep, uint32_t neg_order,
                              uint32_t pos_order, const std::u16string& symbol,
                              std::u16string& out) {
    if (value.empty() || num_digits > 9u || neg_order > 15u || pos_order > 3u) return false;
    size_t i = 0;
    bool neg = false;
    if (value[i] == u'-') { neg = true; ++i; }
    else if (value[i] == u'+') { ++i; }

    std::u16string int_part, frac_part;
    bool seen_dot = false, seen_digit = false;
    for (; i < value.size(); ++i) {
        const char16_t ch = value[i];
        if (ch >= u'0' && ch <= u'9') {
            seen_digit = true;
            if (seen_dot) frac_part.push_back(ch);
            else int_part.push_back(ch);
        } else if (ch == u'.' && !seen_dot) {
            seen_dot = true;
        } else {
            return false;
        }
    }
    if (!seen_digit) return false;

    // Strip leading zeros on integer part.
    size_t nz = 0;
    while (nz < int_part.size() && int_part[nz] == u'0') ++nz;
    int_part.erase(0, nz);

    // Round fractional part half-up to num_digits.
    if (frac_part.size() > num_digits) {
        const bool round_up = frac_part[num_digits] >= u'5';
        frac_part.resize(num_digits);
        if (round_up) {
            bool carry = true;
            for (size_t k = frac_part.size(); k-- > 0 && carry;) {
                if (frac_part[k] < u'9') { frac_part[k] = char16_t(frac_part[k] + 1); carry = false; }
                else frac_part[k] = u'0';
            }
            for (size_t k = int_part.size(); k-- > 0 && carry;) {
                if (int_part[k] < u'9') { int_part[k] = char16_t(int_part[k] + 1); carry = false; }
                else int_part[k] = u'0';
            }
            if (carry) int_part.insert(int_part.begin(), u'1');
        }
    } else {
        while (frac_part.size() < num_digits) frac_part.push_back(u'0');
    }

    if (int_part.empty()) {
        if (leading_zero || num_digits == 0) int_part = u"0";
    }

    // Apply digit grouping (supports 0 = none, 1..9 = fixed, 32 = 3 then 2 repeating).
    std::u16string grouped;
    if (grouping == 0 || int_part.size() <= 1 || thou_sep.empty()) {
        grouped = int_part;
    } else {
        uint32_t first_g = grouping <= 9u ? grouping : (grouping / 10u);
        uint32_t next_g = grouping <= 9u ? grouping : (grouping % 10u);
        if (!first_g) first_g = 3u;
        if (!next_g) next_g = first_g;
        uint32_t cur_g = first_g;
        uint32_t run = 0;
        for (size_t k = int_part.size(); k-- > 0;) {
            if (run == cur_g) {
                for (size_t s = thou_sep.size(); s-- > 0;) grouped.push_back(thou_sep[s]);
                run = 0;
                cur_g = next_g;
            }
            grouped.push_back(int_part[k]);
            ++run;
        }
        std::reverse(grouped.begin(), grouped.end());
    }

    std::u16string num = grouped;
    if (num_digits > 0) {
        num += dec_sep;
        num += frac_part;
    }

    if (!neg) {
        switch (pos_order) {
            case 0: out = symbol + num; break;
            case 1: out = num + symbol; break;
            case 2: out = symbol + u" " + num; break;
            case 3: out = num + u" " + symbol; break;
            default: out = symbol + num; break;
        }
    } else {
        switch (neg_order) {
            case 0: out = u"(" + symbol + num + u")"; break;
            case 1: out = u"-" + symbol + num; break;
            case 2: out = symbol + u"-" + num; break;
            case 3: out = symbol + num + u"-"; break;
            case 4: out = u"(" + num + symbol + u")"; break;
            case 5: out = u"-" + num + symbol; break;
            case 6: out = num + u"-" + symbol; break;
            case 7: out = num + symbol + u"-"; break;
            case 8: out = u"-" + num + u" " + symbol; break;
            case 9: out = u"-" + symbol + u" " + num; break;
            case 10: out = num + u" " + symbol + u"-"; break;
            case 11: out = symbol + u" " + num + u"-"; break;
            case 12: out = symbol + u" -" + num; break;
            case 13: out = num + u"- " + symbol; break;
            case 14: out = u"(" + symbol + u" " + num + u")"; break;
            case 15: out = u"(" + num + u" " + symbol + u")"; break;
            default: out = u"(" + symbol + num + u")"; break;
        }
    }
    return true;
}

}  // namespace k32_tail_detail

inline void register_k32_tail(Guest& g) {
    using namespace k32_tail_detail;
    auto state = std::make_shared<K32TailState>();
    state->start_tick_ms = g.tick_now();
    Registry& reg = g.reg;

    // --- Activation contexts ---
    reg.add("kernel32.dll", "CreateActCtxW", Conv::Stdcall, 1, [&g, state](Cpu& c) -> uint32_t {
        const uint32_t p = c.arg(0);
        if (!p || g.mem.r32(p) < 32u) { g.set_last_error(kErrInvalidParameter); return kInvalidHandle; }
        const uint32_t h = 0x7A200000u + (++state->actctx_serial);
        state->actctx[h] = K32TailState::ActCtx{1};
        g.set_last_error(0);
        return h;
    });
    reg.add("kernel32.dll", "ActivateActCtx", Conv::Stdcall, 2, [&g, state](Cpu& c) -> uint32_t {
        const uint32_t h = c.arg(0), cookie_out = c.arg(1);
        if (!cookie_out) { g.set_last_error(kErrInvalidParameter); return 0; }
        if (h == kInvalidHandle || (h != 0 && !state->actctx.count(h))) {
            g.set_last_error(kErrInvalidHandle);
            return 0;
        }
        const uint32_t cookie = ++state->actctx_cookie_serial;
        state->actctx_cookies[cookie] = state->active_actctx;
        state->active_actctx = h;
        g.mem.w32(cookie_out, cookie);
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "DeactivateActCtx", Conv::Stdcall, 2, [&g, state](Cpu& c) -> uint32_t {
        const uint32_t flags = c.arg(0), cookie = c.arg(1);
        if (flags & ~1u) { g.set_last_error(kErrInvalidParameter); return 0; }
        if (cookie == 0 && state->actctx_cookies.empty()) { g.set_last_error(0); return 1; }
        auto it = state->actctx_cookies.find(cookie);
        if (it == state->actctx_cookies.end()) { g.set_last_error(kErrInvalidParameter); return 0; }
        state->active_actctx = it->second;
        state->actctx_cookies.erase(it);
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "ReleaseActCtx", Conv::Stdcall, 1, [state](Cpu& c) -> uint32_t {
        const uint32_t h = c.arg(0);
        if (!h || h == kInvalidHandle) return 0;
        auto it = state->actctx.find(h);
        if (it != state->actctx.end() && --it->second.refs == 0) state->actctx.erase(it);
        return 0;
    });

    // --- Vectored exception handlers (unsupported, fail closed) ---
    reg.add("kernel32.dll", "AddVectoredExceptionHandler", Conv::Stdcall, 2, [&g](Cpu&) -> uint32_t {
        g.set_last_error(kErrCallNotImplemented);
        return 0;
    });
    reg.add("kernel32.dll", "RemoveVectoredExceptionHandler", Conv::Stdcall, 1, [&g](Cpu&) -> uint32_t {
        g.set_last_error(kErrInvalidHandle);
        return 0;
    });

    // --- Job objects ---
    reg.add("kernel32.dll", "CreateJobObjectW", Conv::Stdcall, 2, [&g, state](Cpu& c) -> uint32_t {
        const std::u16string name = c.arg(1) ? g.wstr(c.arg(1)) : std::u16string();
        if (!name.empty()) {
            auto it = state->job_names.find(name);
            if (it != state->job_names.end()) {
                g.set_last_error(kErrAlreadyExists);
                return it->second;
            }
        }
        const uint32_t h = 0x7A300000u + (++state->job_serial);
        state->jobs[h] = K32TailState::JobObject{name, false, {}};
        if (!name.empty()) state->job_names[name] = h;
        g.set_last_error(0);
        return h;
    });
    reg.add("kernel32.dll", "AssignProcessToJobObject", Conv::Stdcall, 2, [&g, state](Cpu& c) -> uint32_t {
        const uint32_t job_h = c.arg(0), proc_h = c.arg(1);
        auto it = state->jobs.find(job_h);
        if (it == state->jobs.end() || !is_valid_process(g, proc_h)) {
            g.set_last_error(kErrInvalidHandle);
            return 0;
        }
        if (state->assigned_job && state->assigned_job != job_h) {
            g.set_last_error(kErrAccessDenied);
            return 0;
        }
        it->second.assigned = true;
        state->assigned_job = job_h;
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "SetInformationJobObject", Conv::Stdcall, 4, [&g, state](Cpu& c) -> uint32_t {
        const uint32_t job_h = c.arg(0), info_class = c.arg(1), buf = c.arg(2), len = c.arg(3);
        auto it = state->jobs.find(job_h);
        if (it == state->jobs.end()) { g.set_last_error(kErrInvalidHandle); return 0; }
        if (!buf || !len || len > 4096u) { g.set_last_error(kErrInvalidParameter); return 0; }
        it->second.info[info_class] = g.mem.read_bytes(buf, len);
        g.set_last_error(0);
        return 1;
    });

    // --- InitOnce state machine (interoperates with Guest's init_once_context) ---
    reg.add("kernel32.dll", "InitOnceBeginInitialize", Conv::Stdcall, 4, [&g, state](Cpu& c) -> uint32_t {
        constexpr uint32_t kCheckOnly = 0x1u;
        constexpr uint32_t kAsync = 0x2u;
        const uint32_t once = c.arg(0), flags = c.arg(1), pending_out = c.arg(2), ctx_out = c.arg(3);
        if (!once || !pending_out || (flags & ~(kCheckOnly | kAsync)) ||
            ((flags & kCheckOnly) && (flags & kAsync))) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        const uint32_t word = g.mem.r32(once);
        if (word == 0u && state->init_once_owned.erase(once)) {
            g.init_once_context.erase(once);
        }
        auto done = g.init_once_context.find(once);
        if (done != g.init_once_context.end() || (word & 3u) == 2u) {
            g.mem.w32(pending_out, 0u);
            if (ctx_out) g.mem.w32(ctx_out, done != g.init_once_context.end() ? done->second : (word & ~3u));
            g.set_last_error(0);
            return 1;
        }
        if (flags & kCheckOnly) {
            g.set_last_error(kErrGenFailure);
            return 0;
        }
        if (word == 1u) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        if (word == 3u) {
            if (!(flags & kAsync)) { g.set_last_error(kErrInvalidParameter); return 0; }
            g.mem.w32(pending_out, 1u);
            g.set_last_error(0);
            return 1;
        }
        if (word != 0u) { g.set_last_error(kErrInvalidParameter); return 0; }
        g.mem.w32(once, (flags & kAsync) ? 3u : 1u);
        g.mem.w32(pending_out, 1u);
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "InitOnceComplete", Conv::Stdcall, 3, [&g, state](Cpu& c) -> uint32_t {
        constexpr uint32_t kAsync = 0x2u;
        constexpr uint32_t kInitFailed = 0x4u;
        const uint32_t once = c.arg(0), flags = c.arg(1), ctx = c.arg(2);
        if (!once || (flags & ~(kAsync | kInitFailed)) ||
            ((flags & kAsync) && (flags & kInitFailed))) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        const uint32_t word = g.mem.r32(once);
        if (flags & kInitFailed) {
            if (word != 1u || ctx != 0u) { g.set_last_error(kErrInvalidParameter); return 0; }
            g.mem.w32(once, 0u);
            g.set_last_error(0);
            return 1;
        }
        if (ctx & 3u) { g.set_last_error(kErrInvalidParameter); return 0; }
        if (flags & kAsync) {
            if (word != 3u) {
                g.set_last_error((word & 3u) == 2u ? kErrGenFailure : kErrInvalidParameter);
                return 0;
            }
        } else if (word != 1u) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        g.mem.w32(once, (ctx & ~3u) | 2u);
        g.init_once_context[once] = ctx;
        state->init_once_owned.insert(once);
        g.set_last_error(0);
        return 1;
    });

    // --- Global atom table ---
    reg.add("kernel32.dll", "GlobalAddAtomW", Conv::Stdcall, 1, [&g, state](Cpu& c) -> uint32_t {
        const uint32_t p = c.arg(0);
        if (!p) { g.set_last_error(kErrInvalidParameter); return 0; }
        if ((p & 0xFFFF0000u) == 0u) {
            if (p >= 0xC000u) { g.set_last_error(kErrInvalidParameter); return 0; }
            g.set_last_error(0);
            return p & 0xFFFFu;
        }
        const std::u16string s = g.wstr(p);
        if (s.empty() || s.size() > 255u) { g.set_last_error(kErrInvalidParameter); return 0; }
        uint16_t int_atom = 0;
        if (parse_int_atom_string(s, int_atom)) { g.set_last_error(0); return int_atom; }
        const std::u16string key = fold_atom_key(s);
        auto it = state->atoms.find(key);
        if (it != state->atoms.end()) {
            ++state->atom_by_id[it->second].refs;
            g.set_last_error(0);
            return it->second;
        }
        for (uint32_t id = 0xC000u; id <= 0xFFFFu; ++id) {
            if (!state->atom_by_id.count(uint16_t(id))) {
                state->atoms[key] = uint16_t(id);
                state->atom_by_id[uint16_t(id)] = K32TailState::AtomEntry{key, 1u, uint16_t(id)};
                g.set_last_error(0);
                return id;
            }
        }
        g.set_last_error(kErrNotEnoughMemory);
        return 0;
    });
    reg.add("kernel32.dll", "GlobalFindAtomW", Conv::Stdcall, 1, [&g, state](Cpu& c) -> uint32_t {
        const uint32_t p = c.arg(0);
        if (!p) { g.set_last_error(kErrFileNotFound); return 0; }
        if ((p & 0xFFFF0000u) == 0u) {
            if (p >= 0xC000u) { g.set_last_error(kErrInvalidParameter); return 0; }
            g.set_last_error(0);
            return p & 0xFFFFu;
        }
        const std::u16string s = g.wstr(p);
        if (s.empty() || s.size() > 255u) { g.set_last_error(kErrInvalidParameter); return 0; }
        uint16_t int_atom = 0;
        if (parse_int_atom_string(s, int_atom)) { g.set_last_error(0); return int_atom; }
        auto it = state->atoms.find(fold_atom_key(s));
        if (it == state->atoms.end()) { g.set_last_error(kErrFileNotFound); return 0; }
        g.set_last_error(0);
        return it->second;
    });
    reg.add("kernel32.dll", "GlobalDeleteAtom", Conv::Stdcall, 1, [&g, state](Cpu& c) -> uint32_t {
        const uint16_t atom = uint16_t(c.arg(0) & 0xFFFFu);
        if (atom < 0xC000u) { g.set_last_error(0); return 0; }
        auto it = state->atom_by_id.find(atom);
        if (it == state->atom_by_id.end()) { g.set_last_error(kErrFileNotFound); return atom; }
        if (--it->second.refs == 0) {
            state->atoms.erase(it->second.key);
            state->atom_by_id.erase(it);
        }
        g.set_last_error(0);
        return 0;
    });

    // --- Global/Local/Heap memory ---
    reg.add("kernel32.dll", "GlobalHandle", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t {
        const uint32_t p = c.arg(0);
        if (!p) { g.set_last_error(kErrInvalidParameter); return 0; }
        if (find_live_heap_block(g.heap, p) == g.heap.blocks.size()) {
            g.set_last_error(kErrInvalidHandle);
            return 0;
        }
        g.set_last_error(0);
        return p;
    });
    reg.add("kernel32.dll", "GlobalSize", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t {
        const uint32_t h = c.arg(0);
        const size_t idx = find_live_heap_block(g.heap, h);
        if (!h || idx == g.heap.blocks.size()) { g.set_last_error(kErrInvalidHandle); return 0; }
        g.set_last_error(0);
        return g.heap.blocks[idx].size;
    });
    reg.add("kernel32.dll", "GlobalReAlloc", Conv::Stdcall, 3, [&g](Cpu& c) -> uint32_t {
        return realloc_guest_mem(g, c.arg(0), c.arg(1), c.arg(2));
    });
    reg.add("kernel32.dll", "LocalReAlloc", Conv::Stdcall, 3, [&g](Cpu& c) -> uint32_t {
        return realloc_guest_mem(g, c.arg(0), c.arg(1), c.arg(2));
    });
    reg.add("kernel32.dll", "HeapLock", Conv::Stdcall, 1, [&g, state](Cpu& c) -> uint32_t {
        const uint32_t h = c.arg(0);
        if (!is_valid_heap(g, h)) { g.set_last_error(kErrInvalidHandle); return 0; }
        ++state->heap_locks[h];
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "HeapUnlock", Conv::Stdcall, 1, [&g, state](Cpu& c) -> uint32_t {
        const uint32_t h = c.arg(0);
        if (!is_valid_heap(g, h)) { g.set_last_error(kErrInvalidHandle); return 0; }
        auto it = state->heap_locks.find(h);
        if (it == state->heap_locks.end() || it->second == 0) {
            g.set_last_error(kErrNotLocked);
            return 0;
        }
        --it->second;
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "IsBadWritePtr", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        const uint32_t addr = c.arg(0), size = c.arg(1);
        if (!size) return 0;
        return g.mem.range_accessible(addr, size, PROT_W) ? 0u : 1u;
    });

    // --- ANSI string helpers ---
    reg.add("kernel32.dll", "lstrcmpA", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        const uint32_t p1 = c.arg(0), p2 = c.arg(1);
        if (!p1 && !p2) return 0;
        if (!p1) return 0xFFFFFFFFu;
        if (!p2) return 1u;
        if (g.host.nls_call) {
            Host::NlsRequest req{};
            req.operation = Host::NlsOperation::CompareStringA;
            req.locale = 0x400u;
            req.flags = 0u;
            req.input_null = false;
            req.input_length = -1;
            const std::string s1 = g.str(p1);
            req.input.assign(s1.begin(), s1.end());
            req.input.push_back(0);
            req.input2_null = false;
            req.input2_length = -1;
            const std::string s2 = g.str(p2);
            req.input2.assign(s2.begin(), s2.end());
            req.input2.push_back(0);
            const Host::NlsResponse resp = g.host.nls_call(req);
            if (!resp.result) { g.set_last_error(resp.last_error); return 0; }
            return uint32_t(int32_t(resp.result) - 2);
        }
        const std::string s1 = g.str(p1), s2 = g.str(p2);
        const size_t n = std::min(s1.size(), s2.size());
        // Linguistic fallback: primary folded comparison first, then length, then case tie-break.
        for (size_t i = 0; i < n; ++i) {
            const char16_t a = fold_upper16(static_cast<unsigned char>(s1[i]));
            const char16_t b = fold_upper16(static_cast<unsigned char>(s2[i]));
            if (a != b) return a < b ? 0xFFFFFFFFu : 1u;
        }
        if (s1.size() != s2.size()) return s1.size() < s2.size() ? 0xFFFFFFFFu : 1u;
        for (size_t i = 0; i < n; ++i) {
            const unsigned char a = static_cast<unsigned char>(s1[i]);
            const unsigned char b = static_cast<unsigned char>(s2[i]);
            if (a == b) continue;
            const bool a_upper = (a >= 'A' && a <= 'Z');
            const bool b_upper = (b >= 'A' && b <= 'Z');
            if (a_upper != b_upper) return a_upper ? 1u : 0xFFFFFFFFu;
            return a < b ? 0xFFFFFFFFu : 1u;
        }
        return 0;
    });
    reg.add("kernel32.dll", "lstrcpyA", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        const uint32_t dst = c.arg(0), src = c.arg(1);
        if (!dst || !src) return 0;
        const std::string s = g.str(src);
        const uint32_t total = uint32_t(s.size() + 1);
        if (!g.mem.range_accessible(dst, total, PROT_W)) return 0;
        g.mem.write_bytes(dst, s.c_str(), total);
        return dst;
    });
    reg.add("kernel32.dll", "lstrlenA", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t {
        // A defensive guard in the manner of lstrlenW's wide_length: an unreadable byte ends the walk with 0, never a host fault.
        const uint32_t p = c.arg(0);
        if (!p) return 0;
        for (uint64_t n = 0; uint64_t(p) + n < 0x100000000ull; ++n) {
            if (!g.mem.range_accessible(uint32_t(p + n), 1, PROT_R)) return 0;
            if (g.mem.r8(uint32_t(p + n)) == 0) return uint32_t(n);
        }
        return 0;
    });

    // --- Time & timezone ---
    reg.add("kernel32.dll", "CompareFileTime", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        const uint32_t p1 = c.arg(0), p2 = c.arg(1);
        if (!p1 || !p2) { g.set_last_error(kErrInvalidParameter); return 0; }
        const uint64_t t1 = g.mem.r64(p1), t2 = g.mem.r64(p2);
        if (t1 < t2) return 0xFFFFFFFFu;
        if (t1 > t2) return 1u;
        return 0;
    });
    reg.add("kernel32.dll", "LocalFileTimeToFileTime", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        const uint32_t src = c.arg(0), dst = c.arg(1);
        if (!src || !dst) { g.set_last_error(kErrInvalidParameter); return 0; }
        const uint64_t ft = g.mem.r64(src);
        g.mem.w64(dst, ft);
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "TzSpecificLocalTimeToSystemTime", Conv::Stdcall, 3, [&g](Cpu& c) -> uint32_t {
        const uint32_t tz_ptr = c.arg(0), local_ptr = c.arg(1), utc_ptr = c.arg(2);
        if (!local_ptr || !utc_ptr) { g.set_last_error(kErrInvalidParameter); return 0; }
        uint16_t st[8]{};
        for (uint32_t i = 0; i < 8; ++i) st[i] = uint16_t(g.mem.r(local_ptr + i * 2, 2));
        const int64_t year = st[0];
        if (year < 1601 || year > 30827 || st[1] < 1 || st[1] > 12 ||
            st[3] < 1 || st[3] > days_in_month(year, st[1]) ||
            st[4] > 23 || st[5] > 59 || st[6] > 59 || st[7] > 999) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        const int64_t days = days_from_civil(year, st[1], st[3]);
        const int64_t local_min = days * 1440 + int64_t(st[4]) * 60 + int64_t(st[5]);
        int64_t bias = 0;
        if (tz_ptr) {
            const int64_t base_bias = int32_t(g.mem.r32(tz_ptr + 0));
            uint16_t std_date[8]{}, dst_date[8]{};
            for (uint32_t i = 0; i < 8; ++i) {
                std_date[i] = uint16_t(g.mem.r(tz_ptr + 68 + i * 2, 2));
                dst_date[i] = uint16_t(g.mem.r(tz_ptr + 152 + i * 2, 2));
            }
            const int64_t std_bias = int32_t(g.mem.r32(tz_ptr + 84));
            const int64_t dst_bias = int32_t(g.mem.r32(tz_ptr + 168));
            if (std_date[1] == 0 || dst_date[1] == 0) {
                bias = base_bias;
            } else {
                int64_t std_start = 0, dst_start = 0;
                if (!tz_transition_minutes(std_date, year, std_start) ||
                    !tz_transition_minutes(dst_date, year, dst_start)) {
                    g.set_last_error(kErrInvalidParameter);
                    return 0;
                }
                // Match Win32 ambiguous fall-back rule: assume standard time during the overlap.
                const int64_t std_eff = std_start + (dst_bias - std_bias);
                bool is_dst = false;
                if (dst_start < std_start) {
                    is_dst = (local_min >= dst_start && local_min < std_eff);
                } else {
                    is_dst = (local_min >= dst_start || local_min < std_eff);
                }
                bias = base_bias + (is_dst ? dst_bias : std_bias);
            }
        }
        const int64_t total_min = local_min + bias;
        int64_t utc_days = total_min / 1440;
        int64_t mod_min = total_min % 1440;
        if (mod_min < 0) { mod_min += 1440; --utc_days; }
        int64_t uy = 0;
        unsigned um = 0, ud = 0;
        civil_from_days(utc_days, uy, um, ud);
        if (uy < 1601 || uy > 30827) { g.set_last_error(kErrInvalidParameter); return 0; }
        int64_t dow = (utc_days + 4) % 7;
        if (dow < 0) dow += 7;
        const uint16_t out[8] = {
            uint16_t(uy), uint16_t(um), uint16_t(dow), uint16_t(ud),
            uint16_t(mod_min / 60), uint16_t(mod_min % 60), st[6], st[7]
        };
        for (uint32_t i = 0; i < 8; ++i) g.mem.w(utc_ptr + i * 2, out[i], 2);
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "GetProcessTimes", Conv::Stdcall, 5, [&g, state](Cpu& c) -> uint32_t {
        if (!is_valid_process(g, c.arg(0))) { g.set_last_error(kErrInvalidHandle); return 0; }
        const uint64_t now = g.tick_now();
        const uint64_t elapsed_100ns = (now >= state->start_tick_ms ? now - state->start_tick_ms : 0u) * 10000ull;
        if (c.arg(1)) g.mem.w64(c.arg(1), state->creation_filetime);
        if (c.arg(2)) g.mem.w64(c.arg(2), 0u);
        if (c.arg(3)) g.mem.w64(c.arg(3), 0u);
        if (c.arg(4)) g.mem.w64(c.arg(4), elapsed_100ns);
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "GetSystemTimes", Conv::Stdcall, 3, [&g, state](Cpu& c) -> uint32_t {
        const uint64_t now = g.tick_now();
        const uint64_t elapsed_100ns = (now >= state->start_tick_ms ? now - state->start_tick_ms : 0u) * 10000ull;
        if (c.arg(0)) g.mem.w64(c.arg(0), 0u);
        if (c.arg(1)) g.mem.w64(c.arg(1), 0u);
        if (c.arg(2)) g.mem.w64(c.arg(2), elapsed_100ns);
        g.set_last_error(0);
        return 1;
    });

    // --- NLS / locale / geo / UI language ---
    reg.add("kernel32.dll", "CompareStringOrdinal", Conv::Stdcall, 5, [&g](Cpu& c) -> uint32_t {
        const uint32_t p1 = c.arg(0), p2 = c.arg(2);
        const int32_t n1 = int32_t(c.arg(1)), n2 = int32_t(c.arg(3));
        const bool ignore_case = c.arg(4) != 0;
        if (!p1 || !p2) { g.set_last_error(kErrInvalidParameter); return 0; }
        std::u16string s1, s2;
        if (!read_wstr_count(g.mem, p1, n1, s1) || !read_wstr_count(g.mem, p2, n2, s2)) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        const size_t min_len = std::min(s1.size(), s2.size());
        for (size_t i = 0; i < min_len; ++i) {
            const char16_t a = ignore_case ? fold_upper16(s1[i]) : s1[i];
            const char16_t b = ignore_case ? fold_upper16(s2[i]) : s2[i];
            if (a != b) { g.set_last_error(0); return a < b ? 1u : 3u; }
        }
        g.set_last_error(0);
        if (s1.size() == s2.size()) return 2u;
        return s1.size() < s2.size() ? 1u : 3u;
    });
    reg.add("kernel32.dll", "ConvertDefaultLocale", Conv::Stdcall, 1, [](Cpu& c) -> uint32_t {
        const uint32_t lcid = c.arg(0);
        const uint32_t sort = lcid & 0x000F0000u;
        const uint32_t lang = lcid & 0xFFFFu;
        if (lang == 0u || lang == 0x0400u || lang == 0x0800u ||
            lang == 0x0C00u || lang == 0x1000u || lang == 0x1400u) {
            return sort | 0x0409u;
        }
        if (lang == 0x007Fu) return sort | 0x007Fu;  // LOCALE_INVARIANT
        if ((lang & 0xFC00u) == 0u) {
            if (lang == 0x0004u) return sort | 0x0804u;  // zh-CN
            return sort | 0x0400u | lang;
        }
        return lcid;
    });
    reg.add("kernel32.dll", "GetCPInfoExA", Conv::Stdcall, 3, [&g](Cpu& c) -> uint32_t {
        uint32_t cp = c.arg(0);
        const uint32_t flags = c.arg(1), out = c.arg(2);
        if (!out || flags != 0) { g.set_last_error(kErrInvalidParameter); return 0; }
        if (cp == 0u || cp == 3u) cp = 1252u;
        else if (cp == 1u) cp = 437u;
        else if (cp == 2u) cp = 10000u;

        uint32_t max_char = 1u;
        const char* name = nullptr;
        switch (cp) {
            case 1252u:  name = "1252  (ANSI - Latin I)"; break;
            case 437u:   name = "437   (OEM - United States)"; break;
            case 65001u: max_char = 4u; name = "65001 (UTF-8)"; break;
            case 20127u: name = "20127 (US-ASCII)"; break;
            case 28591u: name = "28591 (ISO 8859-1 Latin I)"; break;
            case 10000u: name = "10000 (MAC - Roman)"; break;
            case 42u:    name = "42    (Symbol)"; break;
            default:     g.set_last_error(kErrInvalidParameter); return 0;
        }
        // CPINFOEXA on x86-32 is 284 bytes.
        zero_guest(g.mem, out, 284u);
        g.mem.w32(out + 0, max_char);
        g.mem.w8(out + 4, uint8_t('?'));
        g.mem.w(out + 18, uint32_t('?'), 2);
        g.mem.w32(out + 20, cp);
        const uint32_t nlen = uint32_t(std::strlen(name));
        g.mem.write_bytes(out + 24, name, nlen + 1);
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "GetCurrencyFormatW", Conv::Stdcall, 6, [&g](Cpu& c) -> uint32_t {
        const uint32_t flags = c.arg(1), val_ptr = c.arg(2), fmt_ptr = c.arg(3);
        const uint32_t out_ptr = c.arg(4);
        const int32_t cap = int32_t(c.arg(5));
        if (!val_ptr || cap < 0 || (cap > 0 && !out_ptr)) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        if (fmt_ptr && flags) { g.set_last_error(kErrInvalidFlags); return 0; }
        constexpr size_t kMaxCurrencySepLen = 64u;
        constexpr size_t kMaxCurrencyValueLen = 1024u;
        uint32_t num_digits = 2u, grouping = 3u, neg_order = 0u, pos_order = 0u;
        bool leading_zero = true;
        std::u16string dec_sep = u".", thou_sep = u",", symbol = u"$", value;
        if (fmt_ptr) {
            num_digits = g.mem.r32(fmt_ptr + 0);
            leading_zero = g.mem.r32(fmt_ptr + 4) != 0;
            grouping = g.mem.r32(fmt_ptr + 8);
            const uint32_t dec_p = g.mem.r32(fmt_ptr + 12);
            const uint32_t thou_p = g.mem.r32(fmt_ptr + 16);
            neg_order = g.mem.r32(fmt_ptr + 20);
            pos_order = g.mem.r32(fmt_ptr + 24);
            const uint32_t sym_p = g.mem.r32(fmt_ptr + 28);
            if (!dec_p || !thou_p || !sym_p || neg_order > 15u || pos_order > 3u) {
                g.set_last_error(kErrInvalidParameter);
                return 0;
            }
            if (!read_wstr_bounded(g.mem, dec_p, kMaxCurrencySepLen, dec_sep) ||
                !read_wstr_bounded(g.mem, thou_p, kMaxCurrencySepLen, thou_sep) ||
                !read_wstr_bounded(g.mem, sym_p, kMaxCurrencySepLen, symbol)) {
                g.set_last_error(kErrInvalidParameter);
                return 0;
            }
        }
        if (!read_wstr_bounded(g.mem, val_ptr, kMaxCurrencyValueLen, value)) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        std::u16string formatted;
        if (!format_currency_w(value, num_digits, leading_zero, grouping,
                               dec_sep, thou_sep, neg_order, pos_order, symbol, formatted)) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        const uint32_t need = uint32_t(formatted.size() + 1);
        if (cap == 0) { g.set_last_error(0); return need; }
        if (uint32_t(cap) < need) { g.set_last_error(kErrInsufficientBuffer); return 0; }
        uint32_t dummy = 0;
        write_wstr_buf(g.mem, out_ptr, uint32_t(cap), formatted, dummy);
        g.set_last_error(0);
        return need;
    });
    reg.add("kernel32.dll", "GetGeoInfoW", Conv::Stdcall, 5, [&g](Cpu& c) -> uint32_t {
        const uint32_t location = c.arg(0), geotype = c.arg(1), out = c.arg(2);
        const int32_t cap = int32_t(c.arg(3));
        if (cap < 0 || (cap > 0 && !out)) { g.set_last_error(kErrInvalidParameter); return 0; }
        if (location != 244u) { g.set_last_error(kErrInvalidParameter); return 0; }  // United States only
        const char16_t* text = nullptr;
        switch (geotype) {
            case 1u:  text = u"244"; break;            // GEO_NATION
            case 2u:  text = u"39.833"; break;         // GEO_LATITUDE
            case 3u:  text = u"-98.583"; break;        // GEO_LONGITUDE
            case 4u:  text = u"US"; break;             // GEO_ISO2
            case 5u:  text = u"USA"; break;            // GEO_ISO3
            case 6u:  text = u"en-US"; break;          // GEO_RFC1766
            case 7u:  text = u"0409"; break;           // GEO_LCID
            case 8u:  text = u"United States"; break;  // GEO_FRIENDLYNAME
            case 9u:  text = u"United States"; break;  // GEO_OFFICIALNAME
            case 11u: text = u"USD"; break;            // GEO_CURRENCYCODE
            case 12u: text = u"$"; break;              // GEO_CURRENCYSYMBOL
            case 13u: text = u"US"; break;             // GEO_NAME
            case 14u: text = u"244"; break;            // GEO_ID
            default:  g.set_last_error(kErrInvalidParameter); return 0;
        }
        const std::u16string s(text);
        const uint32_t need = uint32_t(s.size() + 1);
        if (cap == 0) { g.set_last_error(0); return need; }
        if (uint32_t(cap) < need) { g.set_last_error(kErrInsufficientBuffer); return 0; }
        uint32_t dummy = 0;
        write_wstr_buf(g.mem, out, uint32_t(cap), s, dummy);
        g.set_last_error(0);
        return need;
    });
    reg.add("kernel32.dll", "GetSystemDefaultUILanguage", Conv::Stdcall, 0, [](Cpu&) -> uint32_t {
        return 0x0409u;
    });
    reg.add("kernel32.dll", "GetUserPreferredUILanguages", Conv::Stdcall, 4, [&g](Cpu& c) -> uint32_t {
        constexpr uint32_t kMuiLangId = 0x4u;
        constexpr uint32_t kMuiLangName = 0x8u;
        const uint32_t flags = c.arg(0), num_out = c.arg(1), buf = c.arg(2), cap_ptr = c.arg(3);
        if (!num_out || !cap_ptr || (flags & ~(kMuiLangId | kMuiLangName)) ||
            ((flags & kMuiLangId) && (flags & kMuiLangName))) {
            g.set_last_error(kErrInvalidParameter);
            return 0;
        }
        const bool by_id = (flags & kMuiLangId) != 0;
        const std::u16string entry = by_id ? u"0409" : u"en-US";
        const uint32_t need = uint32_t(entry.size() + 2);  // double NUL terminated
        g.mem.w32(num_out, 1u);
        const uint32_t cap = g.mem.r32(cap_ptr);
        if (!buf) {
            g.mem.w32(cap_ptr, need);
            g.set_last_error(0);
            return 1;
        }
        if (cap < need) {
            g.mem.w32(cap_ptr, need);
            g.set_last_error(kErrInsufficientBuffer);
            return 0;
        }
        for (size_t i = 0; i < entry.size(); ++i) g.mem.w(buf + uint32_t(i * 2), uint32_t(entry[i]), 2);
        g.mem.w(buf + uint32_t(entry.size() * 2), 0u, 2);
        g.mem.w(buf + uint32_t((entry.size() + 1) * 2), 0u, 2);
        g.mem.w32(cap_ptr, need);
        g.set_last_error(0);
        return 1;
    });

    // --- Process / module / thread / system info ---
    reg.add("kernel32.dll", "CheckRemoteDebuggerPresent", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        if (!c.arg(1)) { g.set_last_error(kErrInvalidParameter); return 0; }
        if (!is_valid_process(g, c.arg(0))) { g.set_last_error(kErrInvalidHandle); return 0; }
        g.mem.w32(c.arg(1), 0u);
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "IsWow64Process", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        if (!c.arg(1)) { g.set_last_error(kErrInvalidParameter); return 0; }
        if (!is_valid_process(g, c.arg(0))) { g.set_last_error(kErrInvalidHandle); return 0; }
        g.mem.w32(c.arg(1), 0u);
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "K32GetModuleInformation", Conv::Stdcall, 4, [&g](Cpu& c) -> uint32_t {
        const uint32_t proc = c.arg(0), mod = c.arg(1), out = c.arg(2), cb = c.arg(3);
        if (!is_valid_process(g, proc)) { g.set_last_error(kErrInvalidHandle); return 0; }
        if (!out) { g.set_last_error(kErrInvalidParameter); return 0; }
        if (cb < 12u) { g.set_last_error(kErrInsufficientBuffer); return 0; }
        if (!g.mem.range_accessible(out, 12u, PROT_W)) { g.set_last_error(kErrNoAccess); return 0; }
        uint32_t base = 0, size = 0, entry = 0;
        bool found = false;
        if (!mod || mod == g.image_base) {
            if (g.image_base) { base = g.image_base; size = g.image_size; entry = g.image_entry; found = true; }
        } else {
            for (const auto& kv : g.dlls) {
                if (kv.second.image.base == mod) {
                    base = kv.second.image.base;
                    size = kv.second.image.size;
                    entry = kv.second.image.entry_rva ? kv.second.image.entry : 0u;
                    found = true;
                    break;
                }
            }
            if (!found) {
                for (const auto& kv : g.os_modules) {
                    if (kv.second == mod) {
                        base = kv.second;
                        size = Guest::kOsModuleStride;
                        entry = 0u;
                        found = true;
                        break;
                    }
                }
            }
        }
        if (!found) { g.set_last_error(kErrInvalidHandle); return 0; }
        g.mem.w32(out + 0, base);
        g.mem.w32(out + 4, size);
        g.mem.w32(out + 8, entry);
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "K32GetProcessMemoryInfo", Conv::Stdcall, 3, [&g, state](Cpu& c) -> uint32_t {
        const uint32_t proc = c.arg(0), out = c.arg(1), cb = c.arg(2);
        if (!is_valid_process(g, proc)) { g.set_last_error(kErrInvalidHandle); return 0; }
        if (!out) { g.set_last_error(kErrInvalidParameter); return 0; }
        if (cb < 40u) { g.set_last_error(kErrInsufficientBuffer); return 0; }
        uint64_t ws = 0;
        for (uint8_t* page_ptr : g.mem.page) {
            if (page_ptr) ws += Memory::PAGE;
        }
        if (ws > state->peak_working_set) state->peak_working_set = ws;
        const uint32_t ws32 = uint32_t(std::min<uint64_t>(ws, 0xFFFFFFFFull));
        const uint32_t peak32 = uint32_t(std::min<uint64_t>(state->peak_working_set, 0xFFFFFFFFull));
        zero_guest(g.mem, out, 40u);
        g.mem.w32(out + 0, 40u);
        g.mem.w32(out + 8, peak32);
        g.mem.w32(out + 12, ws32);
        g.mem.w32(out + 32, ws32);
        g.mem.w32(out + 36, peak32);
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "GetComputerNameA", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        const uint32_t buf = c.arg(0), size_ptr = c.arg(1);
        if (!size_ptr) { g.set_last_error(kErrInvalidParameter); return 0; }
        static constexpr const char kName[] = "XBOXNATIVE";
        static constexpr uint32_t kLen = uint32_t(sizeof(kName) - 1);
        const uint32_t cap = g.mem.r32(size_ptr);
        if (!buf || cap < kLen + 1u) {
            g.mem.w32(size_ptr, kLen + 1u);
            g.set_last_error(kErrBufferOverflow);
            return 0;
        }
        g.mem.write_bytes(buf, kName, kLen + 1u);
        g.mem.w32(size_ptr, kLen);
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "GetLogicalDriveStringsW", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        const uint32_t cap = c.arg(0), buf = c.arg(1);
        static constexpr char16_t kDrives[] = u"C:\\\0";
        static constexpr uint32_t kTotalUnits = 5u;  // "C:\\" + NUL + trailing NUL
        if (!buf || cap < kTotalUnits) return kTotalUnits;
        for (uint32_t i = 0; i < kTotalUnits; ++i) g.mem.w(buf + i * 2, uint32_t(kDrives[i]), 2);
        g.set_last_error(0);
        return kTotalUnits - 1u;
    });
    reg.add("kernel32.dll", "GetVolumePathNameW", Conv::Stdcall, 3, [&g](Cpu& c) -> uint32_t {
        const uint32_t file_ptr = c.arg(0), out = c.arg(1), cap = c.arg(2);
        if (!file_ptr || !out || !cap) { g.set_last_error(kErrInvalidParameter); return 0; }
        const std::u16string path = g.wstr(file_ptr);
        if (path.empty()) { g.set_last_error(kErrInvalidParameter); return 0; }
        std::u16string root = u"C:\\";
        if (path.size() >= 2 && path[1] == u':' &&
            ((path[0] >= u'a' && path[0] <= u'z') || (path[0] >= u'A' && path[0] <= u'Z'))) {
            root[0] = ascii_upper16(path[0]);
        } else if (path.size() >= 2 && path[0] == u'\\' && path[1] == u'\\') {
            const size_t server = path.find(u'\\', 2);
            const size_t share = server == std::u16string::npos ? std::u16string::npos : path.find(u'\\', server + 1);
            root = (share == std::u16string::npos ? path : path.substr(0, share)) + u"\\";
        }
        uint32_t need = 0;
        if (!write_wstr_buf(g.mem, out, cap, root, need)) {
            g.set_last_error(kErrInsufficientBuffer);
            return 0;
        }
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "GetHandleInformation", Conv::Stdcall, 2, [&g, state](Cpu& c) -> uint32_t {
        if (!c.arg(1)) { g.set_last_error(kErrInvalidParameter); return 0; }
        if (!is_valid_handle(g, *state, c.arg(0))) { g.set_last_error(kErrInvalidHandle); return 0; }
        g.mem.w32(c.arg(1), 0u);
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "GetProcessHandleCount", Conv::Stdcall, 2, [&g, state](Cpu& c) -> uint32_t {
        if (!c.arg(1)) { g.set_last_error(kErrInvalidParameter); return 0; }
        if (!is_valid_process(g, c.arg(0))) { g.set_last_error(kErrInvalidHandle); return 0; }
        const size_t count = 3u + g.file_handles.size() + g.find_handles.size() +
                             g.mapping_handles.size() + g.sync_handles.size() +
                             g.process_handles.size() + g.thread_ids.size() +
                             g.sections.size() + state->jobs.size() + state->actctx.size();
        g.mem.w32(c.arg(1), uint32_t(count));
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "SetPriorityClass", Conv::Stdcall, 2, [&g, state](Cpu& c) -> uint32_t {
        const uint32_t proc = c.arg(0), cls = c.arg(1);
        if (!is_valid_process(g, proc)) { g.set_last_error(kErrInvalidHandle); return 0; }
        switch (cls) {
            case 0x20u: case 0x40u: case 0x80u: case 0x100u:
            case 0x4000u: case 0x8000u: case 0x100000u: case 0x200000u:
                state->priority_class = cls;
                g.set_last_error(0);
                return 1;
            default:
                g.set_last_error(kErrInvalidParameter);
                return 0;
        }
    });
    reg.add("kernel32.dll", "SetProcessAffinityMask", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        if (!is_valid_process(g, c.arg(0))) { g.set_last_error(kErrInvalidHandle); return 0; }
        if (c.arg(1) != 1u) { g.set_last_error(kErrInvalidParameter); return 0; }
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "SetThreadIdealProcessor", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        if (!is_valid_thread(g, c.arg(0))) { g.set_last_error(kErrInvalidHandle); return 0xFFFFFFFFu; }
        const uint32_t ideal = c.arg(1);
        if (ideal != 0u && ideal != 32u) { g.set_last_error(kErrInvalidParameter); return 0xFFFFFFFFu; }
        g.set_last_error(0);
        return 0u;
    });
    reg.add("kernel32.dll", "SetThreadPriorityBoost", Conv::Stdcall, 2, [&g, state](Cpu& c) -> uint32_t {
        const uint32_t h = c.arg(0);
        if (!is_valid_thread(g, h)) { g.set_last_error(kErrInvalidHandle); return 0; }
        state->thread_priority_boost_disabled[h] = c.arg(1) != 0;
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "SetThreadStackGuarantee", Conv::Stdcall, 1, [&g, state](Cpu& c) -> uint32_t {
        const uint32_t p = c.arg(0);
        if (!p) { g.set_last_error(kErrInvalidParameter); return 0; }
        const uint32_t req = g.mem.r32(p);
        g.mem.w32(p, state->stack_guarantee);
        if (req > 0x00100000u) { g.set_last_error(kErrInvalidParameter); return 0; }
        if (req > 0u) state->stack_guarantee = (req + 0xFFFu) & ~0xFFFu;
        g.set_last_error(0);
        return 1;
    });

    // --- Synchronization & thread helpers ---
    reg.add("kernel32.dll", "OpenMutexW", Conv::Stdcall, 3, [&g](Cpu& c) -> uint32_t {
        if (!c.arg(2)) { g.set_last_error(kErrInvalidParameter); return 0; }
        return g.open_sync(Guest::SyncKind::Mutex, c.arg(2), true);
    });
    reg.add("kernel32.dll", "TerminateThread", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        const uint32_t h = c.arg(0), code = c.arg(1);
        const uint32_t cur_tid = c.fs_base ? g.mem.r32(c.fs_base + 0x24) : 0u;
        auto id_it = g.thread_ids.find(h);
        if (h == kCurrentThread || (cur_tid != 0u && id_it != g.thread_ids.end() && id_it->second == cur_tid)) {
            g.set_last_error(kErrNotSupported);
            return 0;
        }
        if (!is_valid_thread(g, h) || g.thread_exit_codes.count(h) != 0) {
            g.set_last_error(kErrInvalidHandle);
            return 0;
        }
        g.thread_exit_codes[h] = code;
        g.pending_threads.erase(
            std::remove_if(g.pending_threads.begin(), g.pending_threads.end(),
                           [h](const auto& t) { return std::get<0>(t) == h; }),
            g.pending_threads.end());
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "QueueUserAPC", Conv::Stdcall, 3, [&g](Cpu& c) -> uint32_t {
        if (!c.arg(0)) { g.set_last_error(kErrInvalidParameter); return 0; }
        if (!is_valid_thread(g, c.arg(1))) { g.set_last_error(kErrInvalidHandle); return 0; }
        // Only the running thread's queue exists: its APC runs at its next alertable wait.
        if (c.arg(1) == kCurrentThread || (g.current_worker_handle != 0 && c.arg(1) == g.current_worker_handle)) {
            if (!g.queue_apc(c.arg(0), {c.arg(2)})) { g.set_last_error(kErrNotEnoughMemory); return 0; }
            g.set_last_error(0);
            return 1;
        }
        g.set_last_error(kErrCallNotImplemented);
        return 0;
    });

    // --- Honest failures for unsupported OS facilities ---
    reg.add("kernel32.dll", "CreateFile2", Conv::Stdcall, 5, [&g](Cpu& c) -> uint32_t {
        if (!c.arg(0)) { g.set_last_error(kErrInvalidParameter); return kInvalidHandle; }
        if (c.arg(4) && g.mem.r32(c.arg(4)) < 24u) {
            g.set_last_error(kErrInvalidParameter);
            return kInvalidHandle;
        }
        g.set_last_error(kErrCallNotImplemented);
        return kInvalidHandle;
    });
    reg.add("kernel32.dll", "CreateProcessA", Conv::Stdcall, 10, [&g](Cpu& c) -> uint32_t {
        const uint32_t proc_info = c.arg(9);
        if (!proc_info || (!c.arg(0) && !c.arg(1))) { g.set_last_error(kErrInvalidParameter); return 0; }
        zero_guest(g.mem, proc_info, 16u);
        g.set_last_error(kErrNotSupported);
        return 0;
    });
    reg.add("kernel32.dll", "CreateWaitableTimerA", Conv::Stdcall, 3, [&g](Cpu&) -> uint32_t {
        g.set_last_error(kErrCallNotImplemented);
        return 0;
    });
    reg.add("kernel32.dll", "SetWaitableTimer", Conv::Stdcall, 6, [&g](Cpu& c) -> uint32_t {
        const uint32_t due_ptr = c.arg(1);
        const int32_t period = int32_t(c.arg(2));
        if (!due_ptr || period < 0) { g.set_last_error(kErrInvalidParameter); return 0; }
        g.set_last_error(kErrInvalidHandle);
        return 0;
    });
    // Win32 EnumDateFormatsExA(DATEFMT_ENUMPROCEXA, LCID, DWORD) takes 3 stdcall arguments.
    reg.add("kernel32.dll", "EnumDateFormatsExA", Conv::Stdcall, 3, [&g](Cpu& c) -> uint32_t {
        if (!c.arg(0)) { g.set_last_error(kErrInvalidParameter); return 0; }
        g.set_last_error(kErrCallNotImplemented);
        return 0;
    });
    reg.add("kernel32.dll", "EnumSystemLocalesA", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        if (!c.arg(0)) { g.set_last_error(kErrInvalidParameter); return 0; }
        g.set_last_error(kErrCallNotImplemented);
        return 0;
    });
    reg.add("kernel32.dll", "GetNamedPipeServerProcessId", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        if (!c.arg(1)) { g.set_last_error(kErrInvalidParameter); return 0; }
        g.set_last_error(is_valid_io_handle(g, c.arg(0)) ? kErrInvalidFunction : kErrInvalidHandle);
        return 0;
    });
    reg.add("kernel32.dll", "GetShortPathNameA", Conv::Stdcall, 3, [&g](Cpu& c) -> uint32_t {
        if (!c.arg(0)) { g.set_last_error(kErrInvalidParameter); return 0; }
        if (g.str(c.arg(0)).empty()) { g.set_last_error(kErrPathNotFound); return 0; }
        g.set_last_error(kErrCallNotImplemented);
        return 0;
    });
    reg.add("kernel32.dll", "GetVolumeNameForVolumeMountPointW", Conv::Stdcall, 3, [&g](Cpu& c) -> uint32_t {
        if (!c.arg(0) || !c.arg(1) || !c.arg(2)) { g.set_last_error(kErrInvalidParameter); return 0; }
        g.set_last_error(kErrCallNotImplemented);
        return 0;
    });
    reg.add("kernel32.dll", "GetVolumePathNamesForVolumeNameW", Conv::Stdcall, 4, [&g](Cpu& c) -> uint32_t {
        if (!c.arg(0) || !c.arg(3)) { g.set_last_error(kErrInvalidParameter); return 0; }
        g.mem.w32(c.arg(3), 0u);
        g.set_last_error(kErrCallNotImplemented);
        return 0;
    });
    reg.add("kernel32.dll", "Module32FirstW", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        if (!c.arg(1) || g.mem.r32(c.arg(1)) < 1064u) { g.set_last_error(kErrInvalidParameter); return 0; }
        g.set_last_error(kErrInvalidHandle);
        return 0;
    });
    reg.add("kernel32.dll", "Module32NextW", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        if (!c.arg(1) || g.mem.r32(c.arg(1)) < 1064u) { g.set_last_error(kErrInvalidParameter); return 0; }
        g.set_last_error(kErrInvalidHandle);
        return 0;
    });
    reg.add("kernel32.dll", "Thread32First", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        if (!c.arg(1) || g.mem.r32(c.arg(1)) < 28u) { g.set_last_error(kErrInvalidParameter); return 0; }
        g.set_last_error(kErrInvalidHandle);
        return 0;
    });
    reg.add("kernel32.dll", "Thread32Next", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        if (!c.arg(1) || g.mem.r32(c.arg(1)) < 28u) { g.set_last_error(kErrInvalidParameter); return 0; }
        g.set_last_error(kErrInvalidHandle);
        return 0;
    });
    reg.add("kernel32.dll", "ReadDirectoryChangesW", Conv::Stdcall, 8, [&g](Cpu& c) -> uint32_t {
        if (!g.file_handles.count(c.arg(0))) { g.set_last_error(kErrInvalidHandle); return 0; }
        g.set_last_error(kErrCallNotImplemented);
        return 0;
    });
    // ReadFileEx/WriteFileEx transfer at once at the OVERLAPPED offset and queue the completion routine as an APC
    // (error, bytes, OVERLAPPED*) for the calling thread's next alertable wait. OVERLAPPED: Internal +0, InternalHigh +4,
    // Offset +8, OffsetHigh +12, hEvent +16.
    reg.add("kernel32.dll", "ReadFileEx", Conv::Stdcall, 5, [&g](Cpu& c) -> uint32_t {
        const uint32_t h = c.arg(0), buf = c.arg(1), n = c.arg(2), ov = c.arg(3), routine = c.arg(4);
        auto f = g.file_handles.find(h);
        if (f == g.file_handles.end() && h != Host::H_STDIN) { g.set_last_error(kErrInvalidHandle); return 0; }
        if (!ov) { g.set_last_error(kErrInvalidParameter); return 0; }
        if (f == g.file_handles.end()) { g.set_last_error(kErrCallNotImplemented); return 0; }
        if (!g.mem.range_accessible(ov, 20, PROT_R) || !g.mem.range_accessible(ov, 20, PROT_W) ||
            (n && !g.mem.range_accessible(buf, n, PROT_W))) { g.set_last_error(kErrNoAccess); return 0; }
        if (routine && g.apcs.size() >= Guest::kMaxQueuedApcs) { g.set_last_error(kErrNotEnoughMemory); return 0; }
        const uint64_t pos = uint64_t(g.mem.r32(ov + 8)) | (uint64_t(g.mem.r32(ov + 12)) << 32);
        std::vector<uint8_t> data(n);
        uint32_t got = 0, error = 0;
        if (!g.file_read_at(f->second, pos, n, data.data(), got, error)) { g.set_last_error(error ? error : kErrGenFailure); return 0; }
        if (got == 0 && n > 0) { g.set_last_error(38u); return 0; }  // ERROR_HANDLE_EOF: no completion is queued
        if (got) g.mem.write_bytes(buf, data.data(), got);
        g.mem.w32(ov, 0u); g.mem.w32(ov + 4, got);
        if (routine) g.queue_apc(routine, {0u, got, ov});
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "WriteFileEx", Conv::Stdcall, 5, [&g](Cpu& c) -> uint32_t {
        const uint32_t h = c.arg(0), buf = c.arg(1), n = c.arg(2), ov = c.arg(3), routine = c.arg(4);
        auto f = g.file_handles.find(h);
        if (f == g.file_handles.end() && h != Host::H_STDOUT && h != Host::H_STDERR) {
            g.set_last_error(kErrInvalidHandle);
            return 0;
        }
        if (!ov) { g.set_last_error(kErrInvalidParameter); return 0; }
        if (f == g.file_handles.end()) { g.set_last_error(kErrCallNotImplemented); return 0; }
        if (!g.writable_file_handles.count(h)) { g.set_last_error(kErrAccessDenied); return 0; }
        if (!g.mem.range_accessible(ov, 20, PROT_R) || !g.mem.range_accessible(ov, 20, PROT_W) ||
            (n && !g.mem.range_accessible(buf, n, PROT_R))) { g.set_last_error(kErrNoAccess); return 0; }
        if (routine && g.apcs.size() >= Guest::kMaxQueuedApcs) { g.set_last_error(kErrNotEnoughMemory); return 0; }
        const uint64_t pos = uint64_t(g.mem.r32(ov + 8)) | (uint64_t(g.mem.r32(ov + 12)) << 32);
        const std::vector<uint8_t> data = n ? g.mem.read_bytes(buf, n) : std::vector<uint8_t>{};
        uint32_t error = 0;
        if (!g.file_write_at(f->second, pos, data.data(), n, error)) { g.set_last_error(error ? error : kErrGenFailure); return 0; }
        g.mem.w32(ov, 0u); g.mem.w32(ov + 4, n);
        if (routine) g.queue_apc(routine, {0u, n, ov});
        g.set_last_error(0);
        return 1;
    });
    reg.add("kernel32.dll", "RegisterWaitForSingleObject", Conv::Stdcall, 6, [&g](Cpu& c) -> uint32_t {
        const uint32_t out = c.arg(0), cb = c.arg(2);
        if (!out || !cb) { g.set_last_error(kErrInvalidParameter); return 0; }
        g.mem.w32(out, 0u);
        g.set_last_error(kErrCallNotImplemented);
        return 0;
    });
    reg.add("kernel32.dll", "UnregisterWaitEx", Conv::Stdcall, 2, [&g](Cpu&) -> uint32_t {
        g.set_last_error(kErrInvalidHandle);
        return 0;
    });
    reg.add("kernel32.dll", "SetFileInformationByHandle", Conv::Stdcall, 4, [&g](Cpu& c) -> uint32_t {
        if (!g.file_handles.count(c.arg(0))) { g.set_last_error(kErrInvalidHandle); return 0; }
        if (!c.arg(2)) { g.set_last_error(kErrInvalidParameter); return 0; }
        g.set_last_error(kErrCallNotImplemented);
        return 0;
    });
    reg.add("kernel32.dll", "WaitNamedPipeW", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t {
        if (!c.arg(0)) { g.set_last_error(kErrInvalidParameter); return 0; }
        g.set_last_error(kErrFileNotFound);
        return 0;
    });

    // Wrap CloseHandle so job and activation-context handles owned by K32TailState are cleaned up.
    const auto close_key = std::make_pair(std::string("kernel32.dll"), Registry::key_sym("CloseHandle"));
    auto close_it = reg.map.find(close_key);
    if (close_it != reg.map.end()) {
        auto prev_close = close_it->second.fn;
        close_it->second.fn = [&g, state, prev_close](Cpu& c) -> uint32_t {
            const uint32_t h = c.arg(0);
            auto jit = state->jobs.find(h);
            if (jit != state->jobs.end()) {
                if (!jit->second.name.empty()) {
                    auto nit = state->job_names.find(jit->second.name);
                    if (nit != state->job_names.end() && nit->second == h) {
                        state->job_names.erase(nit);
                    }
                }
                if (state->assigned_job == h) state->assigned_job = 0u;
                state->jobs.erase(jit);
                g.set_last_error(0);
                return 1;
            }
            auto ait = state->actctx.find(h);
            if (ait != state->actctx.end()) {
                if (state->active_actctx == h) state->active_actctx = 0u;
                state->actctx.erase(ait);
                g.set_last_error(0);
                return 1;
            }
            return prev_close(c);
        };
    }
}

}  // namespace x86
