// SPDX-License-Identifier: GPL-3.0-or-later
// msvcrt.dll extension routes for PE32 guests: the 70 exports that neither Guest::register_all() nor
// x86_msvcrt_ext.h bind. The call register_msvcrt_ext2_routes(*this) goes inside Guest::register_all(), right after
// register_msvcrt_ext_routes(*this), so that it runs after the data table is cleared. A name that is already bound, as
// a route or as data, is left alone and counted as skipped, so a second call adds nothing.
// msvcrt_ext2::register_routes() does the same work and returns the added and skipped counts. The header includes
// x86_guest.h and x86_qt_and_misc_routes.h (the shared setjmp capture table); no other file is needed.
//
// Calling conventions: every route is cdecl and pops nothing. Routes that return double push the result on the guest
// x87 stack and leave EAX alone. A double argument takes two stack slots, low dword first. _ftol takes its operand in
// ST(0), pops it and returns the truncated 64-bit integer in EDX:EAX (0x8000000000000000 for NaN, out of range or an
// empty stack, as the hardware's integer indefinite). time_t is 32 bits wide, as in the VC6-era msvcrt.dll.
//
// Safety model:
//  - Every guest string read is bounded (paths 259 characters, sets 4096, general strings 1 MiB) and every guest
//    buffer is range checked before it is written. A bad pointer fails the call with EINVAL instead of faulting.
//  - Process and shell spawning (_popen, _pclose, _execlp, _execvp) is refused: 0 or -1 with errno EACCES.
//  - Every file or directory mutation (_open and _sopen with write intent, _mkdir, _rmdir, remove, _unlink, rename,
//    _chsize, _utime, freopen with a write mode) asks Host::destructive_file_guard first and fails closed: a denied
//    request or a missing guard gives -1 (or NULL) with errno EACCES. The guard sees the absolute path: a relative
//    path is resolved against the host current directory and "." and ".." are folded first, so a traversal cannot
//    hide from a policy written in absolute paths. File access itself goes through Host::file_call; with no file_call
//    the call fails with ENOSYS.
//
// Honest limits, each also stated at its route:
//  - The CRT file layer of Guest is a stub (fopen fails, _read, _write and _close only know descriptors 0 to 2). The
//    descriptors _open and _sopen return live in a private per-Guest table of 32 entries. _lseek and _chsize use it
//    directly. msvcrt_ext2_read, msvcrt_ext2_write and msvcrt_ext2_close (declared after the namespace) work on the
//    same table for the _read, _write and _close routes to call; each answers std::nullopt for a descriptor it does
//    not own. Until those calls are wired, descriptors are held until the process ends and the 33rd open fails with
//    EMFILE. Closing releases the slot. Reads and writes are binary (no text-mode translation). _findfirst handles
//    are held the same way (32 entries, released by _findclose).
//  - FILE-based stdio knows only stdin, stdout and stderr. stdin has no input (EOF), the others are write only, and
//    all three are unseekable (fseek fails, ftell answers 0, as fgetpos does). freopen reaches the guard for a write
//    mode and then fails with ENOENT, the same answer fopen gives.
//  - The x87 and libm routes compute in host double. errno is set to EDOM or ERANGE for domain and range errors; NaN
//    inputs propagate silently.
//  - There is no time zone database: localtime and mktime treat local time as UTC, ctime uses it too. gmtime,
//    localtime and ctime reject negative times, and mktime answers -1 outside [0, 2^31 - 1]. The result structures
//    are single static buffers, as in the real CRT.
//  - _ftime and _utime (with a NULL time) read the guest clock, the same source as GetLocalTime and _strdate.
//  - strtok keeps one save pointer for the process; the real CRT keeps one per thread.
//  - strtol examines at most 65535 characters. _stricmp style comparisons are ASCII only (the C locale).
//  - _except_handler3 does not run __except filters or unwind: it always declines (ExceptionContinueSearch).
//  - _setjmp stores the same jmp_buf words as the _setjmp3 route (Ebp, Ebx, Edi, Esi, Esp, Eip, registration, trylevel,
//    cookie) and records the capture in the same table, so longjmp applies the same callback-frame check to both.
//    Without registered qt routes nothing is recorded and longjmp relies on its stack floor check alone.
//  - raise: signal() installs no handlers in this guest, so every valid signal takes its default action (exit code 3).
//  - __p__environ returns a char** snapshot rebuilt when the guest environment changes; at most 4096 entries and 1 MiB
//    of text are exposed. The previous snapshot is released on rebuild.
//  - _pctype points at a C locale table (ASCII classified, the rest unclassified). _acmdln holds the command line
//    pointer taken at registration time.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>
// Delay x86_msvcrt_ext3.h until namespace x86::msvcrt_ext2 below is defined.
#define X86_DELAY_EXT3_INCLUDE
#include "x86_guest.h"
#include "x86_qt_and_misc_routes.h"

namespace x86 {
namespace msvcrt_ext2 {

constexpr const char* kDll = "msvcrt.dll";
constexpr uint32_t kEnoent = 2u, kEbadf = 9u, kEnomem = 12u, kEacces = 13u, kEexist = 17u, kExdev = 18u, kEinval = 22u,
    kEmfile = 24u, kEnospc = 28u, kEdom = 33u, kErange = 34u, kEnosys = 40u, kEnotempty = 41u;
constexpr uint32_t kEof = 0xffffffffu, kCmpError = 0x7fffffffu;
constexpr uint32_t kPathLimit = 260u, kSetLimit = 4096u, kStringLimit = 1u << 20, kNumberLimit = 65536u;
constexpr uint32_t kEnvEntries = 4096u, kEnvBytes = 1u << 20, kEnvVarLimit = 32767u, kAllocLimit = 65536u;
constexpr uint32_t kMaxFds = 32u, kFirstFd = 3u, kMaxFinds = 32u, kCwdCapacity = 1024u;
constexpr int64_t kUnixToFiletime = 11644473600ll;

struct Report {
    uint32_t added = 0, skipped = 0;
};

// ---- guest memory ----

inline bool readable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_R);
}
inline bool writable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_W);
}

enum class Text { ok, truncated, unreadable };

// Reads up to `max` characters of a NUL-terminated string. `truncated` means the limit came first.
inline Text read_narrow(Memory& mem, uint32_t p, uint32_t max, std::string& out) {
    out.clear();
    for (uint32_t i = 0; i < max; ++i) {
        if (uint64_t(p) + i > 0xffffffffull || !readable(mem, p + i, 1)) return Text::unreadable;
        const char ch = static_cast<char>(mem.r(p + i, 1));
        if (ch == '\0') return Text::ok;
        out.push_back(ch);
    }
    return Text::truncated;
}

inline uint8_t byte_of(char ch) { return static_cast<uint8_t>(ch); }
inline char lower_of(char ch) { return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch; }
inline char upper_of(char ch) { return (ch >= 'a' && ch <= 'z') ? static_cast<char>(ch - 'a' + 'A') : ch; }
inline bool is_blank(char ch) { return ch == ' ' || (ch >= '\t' && ch <= '\r'); }
inline bool is_alpha(char ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'); }

inline void set_errno(Guest& g, uint32_t value) {
    if (g.errno_ptr && writable(g.mem, g.errno_ptr, 4)) g.mem.w32(g.errno_ptr, value);
}

// ---- arguments and results ----

inline double arg_double(const Cpu& c, unsigned index) {
    const uint64_t bits = (uint64_t(c.arg(index + 1u)) << 32) | c.arg(index);
    double v = 0.0;
    std::memcpy(&v, &bits, sizeof v);
    return v;
}
// cdecl double results travel in ST(0); EAX is not part of the result.
inline uint32_t return_double(Cpu& c, double v) {
    c.fpu.push(static_cast<Wide>(v));
    return c.reg[EAX];
}
inline uint32_t as_u32(int32_t v) { return static_cast<uint32_t>(v); }
inline int32_t as_i32(uint32_t v) { return static_cast<int32_t>(v); }
constexpr uint32_t kFail = 0xffffffffu;  // -1

// ---- state shared by the routes of one registration ----

struct FdEntry {
    uint64_t host = 0;
    std::string path;  // absolute, as the guard saw it
    bool read = false, write = false, append = false;
};

struct State {
    std::map<uint32_t, FdEntry> fds;
    std::map<uint32_t, uint64_t> finds;
    uint32_t find_serial = 0;
    uint32_t doserrno = 0;  // guest address of the dword __doserrno returns
    uint32_t strtok_next = 0;
    uint32_t tm_buf = 0, ctime_buf = 0;
    uint32_t environ_slot = 0, environ_array = 0;
    std::string environ_snapshot;
    std::vector<uint32_t> environ_strings;
};

// The State of the routes registered for a Guest, so the helpers declared after this namespace reach the same fd table.
inline std::map<const Guest*, std::weak_ptr<State>>& shared_states() {
    static std::map<const Guest*, std::weak_ptr<State>> states;
    return states;
}
inline std::mutex& shared_states_mutex() {
    static std::mutex m;
    return m;
}
inline std::shared_ptr<State> find_state(const Guest& g) {
    std::lock_guard<std::mutex> lock(shared_states_mutex());
    const auto it = shared_states().find(&g);
    return it == shared_states().end() ? nullptr : it->second.lock();
}
// The live State of a Guest, created on the first registration; later registrations reuse it.
inline std::shared_ptr<State> state_for(const Guest& g) {
    std::lock_guard<std::mutex> lock(shared_states_mutex());
    auto& states = shared_states();
    for (auto it = states.begin(); it != states.end();) it = it->second.expired() ? states.erase(it) : std::next(it);
    std::weak_ptr<State>& slot = states[&g];
    std::shared_ptr<State> live = slot.lock();
    if (!live) {
        live = std::make_shared<State>();
        slot = live;
    }
    return live;
}

inline void fail(Guest& g, State& st, uint32_t err, uint32_t dos = 0u) {
    set_errno(g, err);
    if (st.doserrno && writable(g.mem, st.doserrno, 4)) g.mem.w32(st.doserrno, dos);
}

// The msvcrt mapping of Win32 error codes to errno values for the codes the file layer can answer.
inline uint32_t win_errno(uint32_t code) {
    switch (code) {
    case 2: case 3: case 15: case 18: case 206: return kEnoent;
    case 4: return kEmfile;
    case 5: case 19: case 32: case 33: case 65: case 82: case 108: return kEacces;
    case 6: return kEbadf;
    case 8: case 14: return kEnomem;
    case 17: return kExdev;
    case 80: case 183: return kEexist;
    case 112: return kEnospc;
    case 120: return kEnosys;
    case 145: return kEnotempty;
    default: return kEinval;
    }
}

// One host file operation. False sets errno and _doserrno from the host error.
inline bool host_file(Guest& g, State& st, Host::FileCall& q) {
    if (g.call_file(q)) return true;
    const uint32_t code = q.error ? q.error : 120u;
    fail(g, st, win_errno(code), code);
    return false;
}

inline bool absolute_path(Guest& g, State& st, std::string rel, std::string& out);

// The destructive operation guard: a missing guard fails closed. The guard is handed the absolute path (relative paths
// are resolved and "." and ".." folded first); a path that cannot be resolved fails with the host's error.
inline bool allowed(Guest& g, State& st, const char* operation, const std::string& path) {
    if (!g.host.destructive_file_guard) { fail(g, st, kEacces, 5u); return false; }
    std::string full;
    if (!absolute_path(g, st, path, full)) return false;
    std::u16string wide;
    wide.reserve(full.size());
    for (char ch : full) wide.push_back(static_cast<char16_t>(byte_of(ch)));
    if (g.host.destructive_file_guard(operation, wide)) return true;
    fail(g, st, kEacces, 5u);
    return false;
}

inline bool read_path(Guest& g, State& st, uint32_t ptr, std::string& out) {
    if (ptr == 0u) { fail(g, st, kEinval, 87u); return false; }
    const Text t = read_narrow(g.mem, ptr, kPathLimit, out);
    if (t == Text::unreadable) { fail(g, st, kEinval, 87u); return false; }
    if (t == Text::truncated) { fail(g, st, kEnoent, 206u); return false; }
    if (out.empty()) { fail(g, st, kEnoent, 2u); return false; }
    return true;
}

inline uint32_t le32(const std::vector<uint8_t>& b, size_t at) {
    return uint32_t(b[at]) | (uint32_t(b[at + 1]) << 8) | (uint32_t(b[at + 2]) << 16) | (uint32_t(b[at + 3]) << 24);
}
inline void put32(std::vector<uint8_t>& b, size_t at, uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) b[at + i] = static_cast<uint8_t>((v >> (8u * i)) & 0xffu);
}
inline void put16(std::vector<uint8_t>& b, size_t at, uint32_t v) {
    b[at] = static_cast<uint8_t>(v & 0xffu);
    b[at + 1] = static_cast<uint8_t>((v >> 8) & 0xffu);
}

// ---- time ----

inline int64_t days_from_civil(int64_t y, int64_t m, int64_t d) {  // m is 1..12
    y -= m <= 2 ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int64_t yoe = y - era * 400;
    const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

struct Tm {
    int32_t sec = 0, min = 0, hour = 0, mday = 0, mon = 0, year = 0, wday = 0, yday = 0;
};

inline Tm break_time(int64_t t) {  // t >= 0
    Tm tm;
    const int64_t days = t / 86400, rem = t % 86400;
    tm.hour = static_cast<int32_t>(rem / 3600);
    tm.min = static_cast<int32_t>((rem % 3600) / 60);
    tm.sec = static_cast<int32_t>(rem % 60);
    tm.wday = static_cast<int32_t>((days + 4) % 7);
    const int64_t z = days + 719468;
    const int64_t era = z / 146097, doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int64_t d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
    const int64_t y = yoe + era * 400 + (m <= 2 ? 1 : 0);
    tm.year = static_cast<int32_t>(y - 1900);
    tm.mon = static_cast<int32_t>(m - 1);
    tm.mday = static_cast<int32_t>(d);
    tm.yday = static_cast<int32_t>(days_from_civil(y, m, d) - days_from_civil(y, 1, 1));
    return tm;
}

inline void store_tm(Memory& mem, uint32_t at, const Tm& tm) {
    const int32_t words[9] = {tm.sec, tm.min, tm.hour, tm.mday, tm.mon, tm.year, tm.wday, tm.yday, 0};
    for (uint32_t i = 0; i < 9u; ++i) mem.w32(at + 4u * i, as_u32(words[i]));
}

// Guest clock as unix seconds and milliseconds (SYSTEMTIME fields read as UTC).
inline bool guest_clock(Guest& g, int64_t& seconds, uint32_t& millis) {
    const uint32_t scratch = g.heap.try_alloc(16);
    if (scratch == 0u) return false;
    g.fill_system_time(scratch);
    uint32_t t[8];
    for (uint32_t i = 0; i < 8u; ++i) t[i] = g.mem.r(scratch + 2u * i, 2);
    g.heap.release(scratch);
    const int64_t days = t[0] >= 1970u ? days_from_civil(t[0], t[1] ? t[1] : 1u, t[3] ? t[3] : 1u) : 0;
    seconds = t[0] >= 1970u ? days * 86400 + int64_t(t[4]) * 3600 + int64_t(t[5]) * 60 + int64_t(t[6]) : 0;
    millis = t[7] % 1000u;
    return true;
}

inline uint32_t static_buffer(Guest& g, uint32_t& slot, uint32_t size) {
    if (slot == 0u) slot = g.heap.try_alloc(size);
    return slot;
}

inline uint32_t gmtime_route(Guest& g, State& st, Cpu& c) {
    const uint32_t src = c.arg(0);
    if (!readable(g.mem, src, 4)) { fail(g, st, kEinval); return 0u; }
    const int32_t t = as_i32(g.mem.r32(src));
    if (t < 0) { fail(g, st, kEinval); return 0u; }
    const uint32_t out = static_buffer(g, st.tm_buf, 40u);
    if (out == 0u) { fail(g, st, kEnomem); return 0u; }
    store_tm(g.mem, out, break_time(t));
    return out;
}

inline uint32_t ctime_route(Guest& g, State& st, Cpu& c) {
    const uint32_t src = c.arg(0);
    if (!readable(g.mem, src, 4)) { fail(g, st, kEinval); return 0u; }
    const int32_t t = as_i32(g.mem.r32(src));
    if (t < 0) { fail(g, st, kEinval); return 0u; }
    const uint32_t out = static_buffer(g, st.ctime_buf, 32u);
    if (out == 0u) { fail(g, st, kEnomem); return 0u; }
    static const char* const days[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char* const months[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const Tm tm = break_time(t);
    char text[32];
    std::snprintf(text, sizeof text, "%s %s %2d %02d:%02d:%02d %d\n", days[tm.wday], months[tm.mon], tm.mday, tm.hour,
                  tm.min, tm.sec, tm.year + 1900);
    g.mem.write_bytes(out, text, static_cast<uint32_t>(std::strlen(text) + 1u));
    return out;
}

inline uint32_t mktime_route(Guest& g, State& st, Cpu& c) {
    const uint32_t at = c.arg(0);
    if (!readable(g.mem, at, 36) || !writable(g.mem, at, 36)) { fail(g, st, kEinval); return kFail; }
    int64_t v[6];
    for (uint32_t i = 0; i < 6u; ++i) v[i] = as_i32(g.mem.r32(at + 4u * i));  // sec, min, hour, mday, mon, year
    const int64_t months = (v[5] + 1900) * 12 + v[4];
    const int64_t year = months >= 0 ? months / 12 : -((11 - months) / 12);
    const int64_t month = months - year * 12;
    const int64_t days = days_from_civil(year, month + 1, 1) + (v[3] - 1);
    const int64_t t = days * 86400 + v[2] * 3600 + v[1] * 60 + v[0];
    if (t < 0 || t > 0x7fffffffll) { fail(g, st, kErange); return kFail; }
    store_tm(g.mem, at, break_time(t));
    return static_cast<uint32_t>(t);
}

inline uint32_t ftime_route(Guest& g, State& st, Cpu& c) {
    const uint32_t out = c.arg(0);
    int64_t seconds = 0;
    uint32_t millis = 0;
    if (!writable(g.mem, out, 10)) { fail(g, st, kEinval); return 0u; }
    if (!guest_clock(g, seconds, millis)) { fail(g, st, kEnomem, 8u); return 0u; }
    std::vector<uint8_t> b(10, 0);
    put32(b, 0, static_cast<uint32_t>(seconds & 0x7fffffffll));
    put16(b, 4, millis);  // millitm; timezone and dstflag stay 0 (UTC)
    g.mem.write_bytes(out, b.data(), 10);
    return 0u;
}

// ---- math ----

inline uint32_t math_result(Guest& g, Cpu& c, double r, bool domain, bool range) {
    if (domain) set_errno(g, kEdom);
    else if (range) set_errno(g, kErange);
    return return_double(c, r);
}

inline uint32_t ftol_route(Cpu& c) {
    uint64_t bits = 0x8000000000000000ull;  // integer indefinite
    if (!c.fpu.is_empty(0)) {
        const Wide v = c.fpu.get(0);
        c.fpu.pop();
        if (!std::isnan(v)) {
            const Wide t = std::trunc(v);
            if (t >= static_cast<Wide>(-9223372036854775808.0L) && t < static_cast<Wide>(9223372036854775808.0L)) {
                bits = static_cast<uint64_t>(static_cast<int64_t>(t));
            }
        }
    }
    c.reg[EDX] = static_cast<uint32_t>(bits >> 32);
    return static_cast<uint32_t>(bits & 0xffffffffull);
}

// ---- character classes (C locale tables of msvcrt.dll) ----

constexpr uint32_t kCtUpper = 0x01u, kCtLower = 0x02u, kCtDigit = 0x04u, kCtSpace = 0x08u, kCtPunct = 0x10u,
    kCtControl = 0x20u, kCtBlank = 0x40u, kCtHex = 0x80u, kCtAlphaBit = 0x100u;

inline uint32_t ctype_bits(int32_t ch) {
    if (ch < 0 || ch > 127) return 0u;
    if (ch >= 'A' && ch <= 'Z') return kCtUpper | kCtAlphaBit | (ch <= 'F' ? kCtHex : 0u);
    if (ch >= 'a' && ch <= 'z') return kCtLower | kCtAlphaBit | (ch <= 'f' ? kCtHex : 0u);
    if (ch >= '0' && ch <= '9') return kCtDigit | kCtHex;
    if (ch == ' ') return kCtSpace | kCtBlank;
    if (ch == '\t') return kCtControl | kCtSpace | kCtBlank;
    if (ch >= 10 && ch <= 13) return kCtControl | kCtSpace;
    if (ch < 32 || ch == 127) return kCtControl;
    return kCtPunct;
}

// ---- strings ----

// Length of the NUL-terminated string at p, or false when it is unreadable or longer than the limit.
inline bool string_length(Memory& mem, uint32_t p, uint32_t& length) {
    for (uint32_t i = 0; i < kStringLimit; ++i) {
        if (uint64_t(p) + i > 0xffffffffull || !readable(mem, p + i, 1)) return false;
        if (mem.r(p + i, 1) == 0u) { length = i; return true; }
    }
    return false;
}

inline uint32_t case_route(Guest& g, State& st, Cpu& c, bool to_upper) {
    const uint32_t p = c.arg(0);
    uint32_t length = 0;
    if (p == 0u || !string_length(g.mem, p, length) || !writable(g.mem, p, length + 1u)) {
        fail(g, st, kEinval);
        return 0u;
    }
    for (uint32_t i = 0; i < length; ++i) {
        const char ch = static_cast<char>(g.mem.r(p + i, 1));
        g.mem.w8(p + i, byte_of(to_upper ? upper_of(ch) : lower_of(ch)));
    }
    return p;
}

// Case-insensitive comparison of at most `limit` characters; kCmpError for a bad pointer.
inline uint32_t compare_nocase(Guest& g, State& st, uint32_t a, uint32_t b, uint32_t limit) {
    if (a == 0u || b == 0u) { fail(g, st, kEinval); return kCmpError; }
    for (uint32_t i = 0; i < limit; ++i) {
        if (i >= kStringLimit || uint64_t(a) + i > 0xffffffffull || uint64_t(b) + i > 0xffffffffull ||
            !readable(g.mem, a + i, 1) || !readable(g.mem, b + i, 1)) {
            fail(g, st, kEinval);
            return kCmpError;
        }
        const int32_t x = byte_of(lower_of(static_cast<char>(g.mem.r(a + i, 1))));
        const int32_t y = byte_of(lower_of(static_cast<char>(g.mem.r(b + i, 1))));
        if (x != y || x == 0) return as_u32(x - y);
    }
    return 0u;
}

enum class SetOp { spn, cspn, pbrk };

inline uint32_t set_route(Guest& g, State& st, Cpu& c, SetOp op) {
    const uint32_t text_ptr = c.arg(0), set_ptr = c.arg(1);
    std::string text, members;
    const bool bad = !text_ptr || !set_ptr || read_narrow(g.mem, text_ptr, kStringLimit, text) != Text::ok ||
                     read_narrow(g.mem, set_ptr, kSetLimit, members) != Text::ok;
    if (bad) { fail(g, st, kEinval); return 0u; }
    size_t i = 0;
    for (; i < text.size(); ++i) {
        const bool member = members.find(text[i]) != std::string::npos;
        if (op == SetOp::spn ? !member : member) break;
    }
    if (op == SetOp::pbrk) return i < text.size() ? text_ptr + static_cast<uint32_t>(i) : 0u;
    return static_cast<uint32_t>(i);
}

inline uint32_t strncat_route(Guest& g, State& st, Cpu& c) {
    const uint32_t dst = c.arg(0), src = c.arg(1), count = c.arg(2);
    uint32_t dst_len = 0;
    std::string text;
    if (!dst || !src || !string_length(g.mem, dst, dst_len)) { fail(g, st, kEinval); return 0u; }
    const uint32_t limit = std::min(count, kStringLimit);
    const Text t = limit == 0u ? Text::truncated : read_narrow(g.mem, src, limit, text);
    if (t == Text::unreadable || (t == Text::truncated && count > kStringLimit)) { fail(g, st, kEinval); return 0u; }
    const uint32_t copy = static_cast<uint32_t>(text.size());
    if (!writable(g.mem, dst + dst_len, copy + 1u)) { fail(g, st, kEinval); return 0u; }
    if (copy != 0u) g.mem.write_bytes(dst + dst_len, text.data(), copy);
    g.mem.w8(dst + dst_len + copy, 0);
    return dst;
}

inline uint32_t strtok_route(Guest& g, State& st, Cpu& c) {
    const uint32_t first = c.arg(0), delim_ptr = c.arg(1);
    std::string delims;
    if (!delim_ptr || read_narrow(g.mem, delim_ptr, kSetLimit, delims) != Text::ok) { fail(g, st, kEinval); return 0u; }
    uint32_t p = first ? first : st.strtok_next;
    if (p == 0u) return 0u;
    auto is_delim = [&delims](char ch) { return ch != '\0' && delims.find(ch) != std::string::npos; };
    uint32_t scanned = 0;
    for (;; ++p, ++scanned) {
        if (scanned > kStringLimit || !readable(g.mem, p, 1)) { st.strtok_next = 0u; fail(g, st, kEinval); return 0u; }
        const char ch = static_cast<char>(g.mem.r(p, 1));
        if (ch == '\0') { st.strtok_next = p; return 0u; }
        if (!is_delim(ch)) break;
    }
    const uint32_t token = p;
    for (;; ++p, ++scanned) {
        if (scanned > kStringLimit || !readable(g.mem, p, 1)) { st.strtok_next = 0u; fail(g, st, kEinval); return 0u; }
        const char ch = static_cast<char>(g.mem.r(p, 1));
        if (ch == '\0') { st.strtok_next = p; return token; }
        if (is_delim(ch)) {
            if (!writable(g.mem, p, 1)) { st.strtok_next = 0u; fail(g, st, kEinval); return 0u; }
            g.mem.w8(p, 0);
            st.strtok_next = p + 1u;
            return token;
        }
    }
}

inline uint32_t digit_value(char ch) {
    if (ch >= '0' && ch <= '9') return static_cast<uint32_t>(ch - '0');
    if (ch >= 'a' && ch <= 'z') return static_cast<uint32_t>(ch - 'a') + 10u;
    if (ch >= 'A' && ch <= 'Z') return static_cast<uint32_t>(ch - 'A') + 10u;
    return 99u;
}

inline uint32_t strtol_route(Guest& g, Cpu& c) {
    const uint32_t text_ptr = c.arg(0), end_ptr = c.arg(1);
    const int32_t base_arg = as_i32(c.arg(2));
    auto set_end = [&](uint32_t value) { if (end_ptr && writable(g.mem, end_ptr, 4)) g.mem.w32(end_ptr, value); };
    std::string in;
    if (!text_ptr || read_narrow(g.mem, text_ptr, kNumberLimit - 1u, in) == Text::unreadable ||
        base_arg == 1 || base_arg < 0 || base_arg > 36) {
        set_errno(g, kEinval);
        set_end(text_ptr);
        return 0u;
    }
    const size_t n = in.size();
    uint32_t base = static_cast<uint32_t>(base_arg);
    size_t pos = 0;
    while (pos < n && is_blank(in[pos])) ++pos;
    bool negative = false;
    if (pos < n && (in[pos] == '+' || in[pos] == '-')) negative = in[pos++] == '-';
    const bool hex_prefix = pos + 2 < n && in[pos] == '0' && (in[pos + 1] == 'x' || in[pos + 1] == 'X') &&
                            digit_value(in[pos + 2]) < 16u;
    if ((base == 0u || base == 16u) && hex_prefix) { pos += 2; base = 16u; }
    else if (base == 0u) base = (pos < n && in[pos] == '0') ? 8u : 10u;
    const uint64_t limit = negative ? 0x80000000ull : 0x7fffffffull;
    uint64_t value = 0;
    size_t digits = 0;
    bool overflow = false;
    while (pos < n && digit_value(in[pos]) < base) {
        if (!overflow) {
            value = value * base + digit_value(in[pos]);
            if (value > limit) overflow = true;
        }
        ++pos;
        ++digits;
    }
    if (digits == 0u) { set_end(text_ptr); return 0u; }
    set_end(text_ptr + static_cast<uint32_t>(pos));
    if (overflow) {
        set_errno(g, kErange);
        return negative ? 0x80000000u : 0x7fffffffu;
    }
    return negative ? static_cast<uint32_t>(0ull - value) : static_cast<uint32_t>(value);
}

inline uint32_t splitpath_route(Guest& g, State& st, Cpu& c) {
    std::string path;
    const uint32_t p = c.arg(0);
    if (!p || read_narrow(g.mem, p, kPathLimit * 4u, path) == Text::unreadable) { fail(g, st, kEinval); return 0u; }
    auto slash = [](char ch) { return ch == '\\' || ch == '/'; };
    size_t at = 0;
    const std::string drive = (path.size() >= 2 && path[1] == ':') ? path.substr(0, 2) : std::string();
    at = drive.size();
    size_t last_slash = std::string::npos;
    for (size_t i = at; i < path.size(); ++i) if (slash(path[i])) last_slash = i;
    const size_t file_start = last_slash == std::string::npos ? at : last_slash + 1;
    const std::string dir = path.substr(at, file_start - at);
    const size_t dot = path.rfind('.');
    const bool has_ext = dot != std::string::npos && dot >= file_start;
    const std::string name = path.substr(file_start, (has_ext ? dot : path.size()) - file_start);
    const std::string ext = has_ext ? path.substr(dot) : std::string();
    const struct { uint32_t out; const std::string* text; size_t max; } parts[4] = {
        {c.arg(1), &drive, 2u}, {c.arg(2), &dir, 255u}, {c.arg(3), &name, 255u}, {c.arg(4), &ext, 255u}};
    for (const auto& part : parts) {
        if (part.out == 0u) continue;
        const uint32_t length = static_cast<uint32_t>(std::min(part.text->size(), part.max));
        if (!writable(g.mem, part.out, length + 1u)) { fail(g, st, kEinval); return 0u; }
        if (length != 0u) g.mem.write_bytes(part.out, part.text->data(), length);
        g.mem.w8(part.out + length, 0);
    }
    return 0u;
}

// ---- environment ----

inline uint32_t put_text(Guest& g, const std::string& text) {
    const uint32_t at = g.heap.try_alloc(static_cast<uint32_t>(text.size() + 1u));
    if (at != 0u) g.mem.write_bytes(at, text.c_str(), static_cast<uint32_t>(text.size() + 1u));
    return at;
}

inline uint32_t environ_route(Guest& g, State& st) {
    std::vector<std::string> entries;
    std::string snapshot;
    uint64_t bytes = 0;
    for (const auto& item : g.guest_environment) {
        const auto name = g.guest_environment_names.find(item.first);
        std::string line = (name != g.guest_environment_names.end() ? name->second : item.first) + "=" + item.second;
        bytes += line.size() + 1u;
        if (entries.size() >= kEnvEntries || bytes > kEnvBytes) break;
        snapshot += line;
        snapshot.push_back('\0');
        entries.push_back(std::move(line));
    }
    if (st.environ_slot == 0u) {
        st.environ_slot = g.heap.try_alloc(4);
        if (st.environ_slot == 0u) { set_errno(g, kEnomem); return 0u; }
        g.mem.w32(st.environ_slot, 0u);
    }
    if (st.environ_array != 0u && snapshot == st.environ_snapshot) return st.environ_slot;
    std::vector<uint32_t> strings;
    uint32_t array = 0;
    bool ok = true;
    for (const std::string& line : entries) {
        const uint32_t at = put_text(g, line);
        if (at == 0u) { ok = false; break; }
        strings.push_back(at);
    }
    if (ok) {
        array = g.heap.try_alloc(static_cast<uint32_t>((strings.size() + 1u) * 4u));
        ok = array != 0u;
    }
    if (!ok) {
        for (uint32_t at : strings) g.heap.release(at);
        set_errno(g, kEnomem);
        return 0u;
    }
    for (size_t i = 0; i < strings.size(); ++i) g.mem.w32(array + static_cast<uint32_t>(i * 4u), strings[i]);
    g.mem.w32(array + static_cast<uint32_t>(strings.size() * 4u), 0u);
    for (uint32_t at : st.environ_strings) g.heap.release(at);
    if (st.environ_array != 0u) g.heap.release(st.environ_array);
    st.environ_strings = std::move(strings);
    st.environ_array = array;
    st.environ_snapshot = snapshot;
    g.mem.w32(st.environ_slot, array);
    return st.environ_slot;
}

inline uint32_t putenv_route(Guest& g, State& st, Cpu& c) {
    std::string text;
    const uint32_t p = c.arg(0);
    if (!p || read_narrow(g.mem, p, kEnvVarLimit, text) != Text::ok) { fail(g, st, kEinval); return kFail; }
    const size_t eq = text.find('=');
    if (eq == std::string::npos || eq == 0u) { fail(g, st, kEinval); return kFail; }
    const std::string name = text.substr(0, eq), value = text.substr(eq + 1u), key = g.env_key(name);
    if (value.empty()) {
        g.guest_environment.erase(key);
        g.guest_environment_names.erase(key);
    } else {
        if (!g.guest_environment.count(key)) g.guest_environment_names[key] = name;
        g.guest_environment[key] = value;
    }
    try { g.rebuild_environment(); } catch (const std::exception&) { fail(g, st, kEnomem); return kFail; }
    return 0u;
}

// ---- process termination ----

inline uint32_t stop_process(Guest& g, Cpu& c, const std::string& message) {
    if (!message.empty()) g.emit(2, message);
    c.exited = true;
    c.exit_code = 3u;
    return 0u;
}

inline uint32_t assert_route(Guest& g, Cpu& c) {
    std::string expr, file;
    const uint32_t e = c.arg(0), f = c.arg(1);
    if (!e || read_narrow(g.mem, e, 512u, expr) == Text::unreadable) expr = "?";
    if (!f || read_narrow(g.mem, f, 512u, file) == Text::unreadable) file = "?";
    return stop_process(g, c, "Assertion failed: " + expr + ", file " + file + ", line " + std::to_string(c.arg(2)) + "\n");
}

inline uint32_t raise_route(Guest& g, State& st, Cpu& c) {
    const int32_t sig = as_i32(c.arg(0));
    const bool valid = sig == 2 || sig == 4 || sig == 8 || sig == 11 || sig == 15 || sig == 21 || sig == 22;
    if (!valid) { fail(g, st, kEinval); return kFail; }
    return stop_process(g, c, std::string());
}

// ---- SEH and setjmp ----

inline uint32_t setjmp_route(Guest& g, State& st, Cpu& c) {
    const uint32_t buf = c.arg(0), esp = c.reg[ESP];
    if (!writable(g.mem, buf, 36)) { fail(g, st, kEinval); return 0u; }
    const uint32_t words[9] = {c.reg[EBP], c.reg[EBX], c.reg[EDI], c.reg[ESI], esp, c.mem.r32(esp),
                               c.fs_base ? c.mem.r32(c.fs_base) : 0xffffffffu, 0xffffffffu, 0x56433230u};
    for (uint32_t i = 0; i < 9u; ++i) g.mem.w32(buf + i * 4u, words[i]);
    qtmisc::record_jump(g, buf, esp, words[5], c.call_entry_esps.size());
    return 0u;
}

// ---- FILE-based stdio on the three standard streams ----

inline uint32_t fgets_route(Guest& g, State& st, Cpu& c) {
    const uint32_t buf = c.arg(0), stream = c.arg(2);
    const int32_t n = as_i32(c.arg(1));
    const int index = g.file_index(stream);
    if (index < 0) { fail(g, st, kEbadf, 6u); return 0u; }
    if (!buf || n <= 0) { fail(g, st, kEinval); return 0u; }
    if (index != 0) { fail(g, st, kEbadf, 6u); return 0u; }
    return 0u;  // stdin has no input: end of file before any character, whatever the buffer size, and buf is untouched
}

// ---- files, directories and descriptors ----

inline bool current_directory(Guest& g, State& st, std::string& out) {
    Host::FileCall q{Host::FileCall::Kind::GetCurrentDirectoryA};
    q.args[0] = kCwdCapacity;
    if (!host_file(g, st, q)) return false;
    if (q.value == 0u || q.value >= kCwdCapacity || q.data.size() < q.value + 1u) { fail(g, st, kErange, 111u); return false; }
    out.assign(reinterpret_cast<const char*>(q.data.data()), static_cast<size_t>(q.value));
    return true;
}

// Resolves `rel` against the current directory: separators become backslashes, "." and ".." are folded.
inline bool absolute_path(Guest& g, State& st, std::string rel, std::string& out) {
    for (char& ch : rel) if (ch == '/') ch = '\\';
    const bool unc = rel.size() >= 2 && rel[0] == '\\' && rel[1] == '\\';
    const bool drive = rel.size() >= 2 && rel[1] == ':' && is_alpha(rel[0]);
    std::string full;
    if (unc || (drive && rel.size() >= 3 && rel[2] == '\\')) {
        full = rel;
    } else {
        std::string cwd;
        if (!current_directory(g, st, cwd)) return false;
        const bool cwd_drive = cwd.size() >= 2 && cwd[1] == ':';
        if (drive) {
            const bool same = cwd_drive && lower_of(cwd[0]) == lower_of(rel[0]);
            full = same ? cwd + "\\" + rel.substr(2) : rel.substr(0, 2) + "\\" + rel.substr(2);
        } else if (!rel.empty() && rel[0] == '\\') {
            full = (cwd_drive ? cwd.substr(0, 2) : std::string()) + rel;
        } else {
            full = rel.empty() ? cwd : cwd + "\\" + rel;
        }
    }
    if (full.size() > kSetLimit) { fail(g, st, kErange, 111u); return false; }
    const bool full_unc = full.size() >= 2 && full[0] == '\\' && full[1] == '\\';
    const bool full_drive = full.size() >= 2 && full[1] == ':';
    const std::string prefix = full_unc ? "\\\\" : full_drive ? full.substr(0, 2) : std::string();
    std::vector<std::string> parts;
    const size_t lock = full_unc ? 2u : 0u;
    size_t i = prefix.size();
    while (i <= full.size()) {
        size_t end = full.find('\\', i);
        if (end == std::string::npos) end = full.size();
        const std::string part = full.substr(i, end - i);
        if (part == "..") { if (parts.size() > lock) parts.pop_back(); }
        else if (!part.empty() && part != ".") parts.push_back(part);
        i = end + 1u;
    }
    std::string joined;
    for (size_t k = 0; k < parts.size(); ++k) joined += (k ? "\\" : "") + parts[k];
    out = full_unc ? prefix + joined : prefix + "\\" + joined;
    if (!joined.empty() && full.back() == '\\' && out.back() != '\\') out.push_back('\\');
    return true;
}

inline uint32_t fullpath_route(Guest& g, State& st, Cpu& c) {
    const uint32_t dst = c.arg(0), rel_ptr = c.arg(1), max = c.arg(2);
    std::string rel, full;
    if (rel_ptr) {
        const Text t = read_narrow(g.mem, rel_ptr, kPathLimit, rel);
        if (t == Text::unreadable) { fail(g, st, kEinval, 87u); return 0u; }
        if (t == Text::truncated) { fail(g, st, kErange, 206u); return 0u; }
    }
    if (!absolute_path(g, st, rel, full)) return 0u;
    const uint64_t need = uint64_t(full.size()) + 1u;
    uint32_t out = dst;
    if (dst == 0u) {
        if (need > kAllocLimit) { fail(g, st, kErange); return 0u; }
        out = g.heap.try_alloc(static_cast<uint32_t>(need));
        if (out == 0u) { fail(g, st, kEnomem); return 0u; }
    } else if (need > max) {
        fail(g, st, kErange, 111u);
        return 0u;
    }
    if (!writable(g.mem, out, static_cast<uint32_t>(need))) { fail(g, st, kEinval, 87u); return 0u; }
    g.mem.write_bytes(out, full.c_str(), static_cast<uint32_t>(need));
    return out;
}

inline uint32_t getcwd_route(Guest& g, State& st, Cpu& c) {
    const uint32_t dst = c.arg(0);
    const int32_t max = as_i32(c.arg(1));
    std::string cwd;
    if (max < 0 || (dst != 0u && max == 0)) { fail(g, st, kEinval, 87u); return 0u; }
    if (!current_directory(g, st, cwd)) return 0u;
    const uint64_t need = uint64_t(cwd.size()) + 1u;
    uint32_t out = dst;
    if (dst == 0u) {
        const uint64_t size = max == 0 ? need : static_cast<uint64_t>(max);
        if (size < need) { fail(g, st, kErange, 111u); return 0u; }
        if (size > kAllocLimit) { fail(g, st, kEnomem, 8u); return 0u; }
        out = g.heap.try_alloc(static_cast<uint32_t>(size));
        if (out == 0u) { fail(g, st, kEnomem, 8u); return 0u; }
    } else if (need > static_cast<uint64_t>(max)) {
        fail(g, st, kErange, 111u);
        return 0u;
    }
    if (!writable(g.mem, out, static_cast<uint32_t>(need))) { fail(g, st, kEinval, 87u); return 0u; }
    g.mem.write_bytes(out, cwd.c_str(), static_cast<uint32_t>(need));
    return out;
}

inline uint32_t access_route(Guest& g, State& st, Cpu& c) {
    std::string path;
    if (!read_path(g, st, c.arg(0), path)) return kFail;
    if ((c.arg(1) & ~6u) != 0u) { fail(g, st, kEinval, 87u); return kFail; }
    Host::FileCall q{Host::FileCall::Kind::AttributesA};
    q.path_a = path;
    if (!host_file(g, st, q)) return kFail;
    const uint32_t attrs = static_cast<uint32_t>(q.value);
    if ((c.arg(1) & 2u) != 0u && (attrs & 0x01u) != 0u && (attrs & 0x10u) == 0u) { fail(g, st, kEacces, 5u); return kFail; }
    return 0u;
}

// One guarded path operation: `operation` selects the AttributesA sub-operation or the directory kind.
enum class PathOp { mkdir, rmdir, remove };

inline uint32_t path_route(Guest& g, State& st, Cpu& c, PathOp op, const char* name) {
    std::string path;
    if (!read_path(g, st, c.arg(0), path)) return kFail;
    if (!allowed(g, st, name, path)) return kFail;
    Host::FileCall q{op == PathOp::rmdir ? Host::FileCall::Kind::RemoveDirectoryA : Host::FileCall::Kind::AttributesA};
    q.path_a = path;
    if (op == PathOp::mkdir) q.operation = Host::FileCall::Operation::CreateDirectoryA;
    else if (op == PathOp::remove) q.operation = Host::FileCall::Operation::DeleteA;
    return host_file(g, st, q) ? 0u : kFail;
}

inline uint32_t rename_route(Guest& g, State& st, Cpu& c) {
    std::string from, to;
    if (!read_path(g, st, c.arg(0), from) || !read_path(g, st, c.arg(1), to)) return kFail;
    if (!allowed(g, st, "rename", from) || !allowed(g, st, "rename", to)) return kFail;
    Host::FileCall q{Host::FileCall::Kind::Move};
    q.operation = Host::FileCall::Operation::MoveFileA;
    q.path_a = from;
    q.path2_a = to;
    return host_file(g, st, q) ? 0u : kFail;
}

inline uint32_t filetime_to_unix(uint64_t ft) {
    const int64_t secs = static_cast<int64_t>(ft / 10000000ull) - kUnixToFiletime;
    return static_cast<uint32_t>(std::min<int64_t>(std::max<int64_t>(secs, 0), 0x7fffffffll));
}
inline uint64_t unix_to_filetime(uint32_t t) { return (uint64_t(t) + uint64_t(kUnixToFiletime)) * 10000000ull; }
inline uint64_t le64(const std::vector<uint8_t>& b, size_t at) { return uint64_t(le32(b, at)) | (uint64_t(le32(b, at + 4)) << 32); }

inline uint32_t stat_route(Guest& g, State& st, Cpu& c) {
    std::string path;
    const uint32_t dst = c.arg(1);
    if (!read_path(g, st, c.arg(0), path)) return kFail;
    if (!writable(g.mem, dst, 36)) { fail(g, st, kEinval, 87u); return kFail; }
    if (path.find_first_of("*?") != std::string::npos) { fail(g, st, kEnoent, 2u); return kFail; }
    Host::FileCall q{Host::FileCall::Kind::AttributesA};
    q.path_a = path;
    q.args[0] = 0;
    q.args[1] = 1;
    if (!host_file(g, st, q)) return kFail;
    if (q.data.size() < 36u) { fail(g, st, kEinval, 87u); return kFail; }
    const uint32_t attrs = le32(q.data, 0), size = le32(q.data, 32);
    const uint32_t created = filetime_to_unix(le64(q.data, 4)), accessed = filetime_to_unix(le64(q.data, 12)),
                   written = filetime_to_unix(le64(q.data, 20));
    const bool dir = (attrs & 0x10u) != 0u;
    uint32_t mode = dir ? 0x4000u | 0x40u : 0x8000u;
    mode |= 0x100u;                                  // S_IREAD
    if ((attrs & 0x01u) == 0u) mode |= 0x80u;        // S_IWRITE
    if (!dir && path.size() >= 4u) {
        std::string ext = path.substr(path.size() - 4u);
        for (char& ch : ext) ch = lower_of(ch);
        if (ext == ".exe" || ext == ".com" || ext == ".cmd" || ext == ".bat") mode |= 0x40u;  // S_IEXEC
    }
    const uint32_t drive = path.size() >= 2u && path[1] == ':' && is_alpha(path[0])
                               ? static_cast<uint32_t>(byte_of(lower_of(path[0])) - 'a') : 2u;
    std::vector<uint8_t> out(36, 0);
    put32(out, 0, drive);
    put16(out, 6, mode);
    put16(out, 8, 1u);  // st_nlink
    put32(out, 16, drive);
    put32(out, 20, size);
    put32(out, 24, accessed ? accessed : written);
    put32(out, 28, written);
    put32(out, 32, created ? created : written);
    g.mem.write_bytes(dst, out.data(), 36);
    return 0u;
}

inline uint32_t open_route(Guest& g, State& st, Cpu& c, bool with_share) {
    std::string path;
    if (!read_path(g, st, c.arg(0), path)) return kFail;
    const uint32_t oflag = c.arg(1), pmode = c.arg(with_share ? 3u : 2u);
    const uint32_t shflag = with_share ? c.arg(2) : 0x40u;
    constexpr uint32_t kAppend = 0x8u, kTemporary = 0x40u, kCreat = 0x100u, kTrunc = 0x200u, kExcl = 0x400u,
        kKnown = 0x3u | 0x8u | 0x10u | 0x20u | 0x40u | 0x80u | 0x100u | 0x200u | 0x400u | 0x1000u | 0x4000u | 0x8000u;
    const uint32_t rights = oflag & 3u;
    if ((oflag & ~kKnown) != 0u || rights == 3u || (shflag != 0x10u && shflag != 0x20u && shflag != 0x30u && shflag != 0x40u)) {
        fail(g, st, kEinval, 87u);
        return kFail;
    }
    const bool writes = rights != 0u || (oflag & (kAppend | kCreat | kTrunc | kTemporary)) != 0u;
    std::string full = path;
    if (writes && (!absolute_path(g, st, path, full) || !allowed(g, st, with_share ? "_sopen" : "_open", full))) return kFail;
    uint32_t fd = kFirstFd;
    while (fd < kFirstFd + kMaxFds && st.fds.count(fd)) ++fd;
    if (fd >= kFirstFd + kMaxFds) { fail(g, st, kEmfile, 4u); return kFail; }
    Host::FileCall q{Host::FileCall::Kind::CreateA};
    q.path_a = path;
    q.args[0] = (rights == 0u ? 0x80000000u : rights == 1u ? 0x40000000u : 0xc0000000u);
    q.args[1] = shflag == 0x10u ? 0u : shflag == 0x20u ? 1u : shflag == 0x30u ? 2u : 3u;
    q.args[2] = (oflag & kCreat) ? ((oflag & kExcl) ? 1u : (oflag & kTrunc) ? 2u : 4u) : (oflag & kTrunc) ? 5u : 3u;
    q.args[3] = (((oflag & kCreat) && (pmode & 0x80u) == 0u) ? 0x01u : 0x80u) | ((oflag & kTemporary) ? 0x04000000u : 0u);
    if (!g.call_file(q) || q.value == UINT64_MAX) {
        const uint32_t code = q.error ? q.error : 120u;
        fail(g, st, win_errno(code), code);
        return kFail;
    }
    FdEntry entry;
    entry.host = q.value;
    entry.path = full;
    entry.read = rights != 1u;
    entry.write = rights != 0u;
    entry.append = (oflag & kAppend) != 0u;
    if (oflag & kAppend) {
        Host::FileCall to_end{Host::FileCall::Kind::SeekEx};
        to_end.handle = entry.host;
        to_end.method = 2u;
        to_end.args[0] = 1;
        g.call_file(to_end);
    }
    st.fds[fd] = std::move(entry);
    return fd;
}

inline bool seek_to(Guest& g, State& st, uint64_t host, int64_t distance, uint32_t method, int64_t& position) {
    Host::FileCall q{Host::FileCall::Kind::SeekEx};
    q.handle = host;
    q.distance = distance;
    q.method = method;
    q.args[0] = 1;
    if (!host_file(g, st, q)) return false;
    position = q.position;
    return true;
}

inline uint32_t lseek_route(Guest& g, State& st, Cpu& c) {
    const auto it = st.fds.find(c.arg(0));
    if (it == st.fds.end()) { fail(g, st, kEbadf, 6u); return kFail; }
    const uint32_t origin = c.arg(2);
    if (origin > 2u) { fail(g, st, kEinval, 87u); return kFail; }
    int64_t position = 0;
    if (!seek_to(g, st, it->second.host, as_i32(c.arg(1)), origin, position)) return kFail;
    if (position < 0 || position > 0x7fffffffll) { fail(g, st, kEinval, 87u); return kFail; }
    return static_cast<uint32_t>(position);
}

inline uint32_t chsize_route(Guest& g, State& st, Cpu& c) {
    const auto it = st.fds.find(c.arg(0));
    if (it == st.fds.end()) { fail(g, st, kEbadf, 6u); return kFail; }
    const int32_t size = as_i32(c.arg(1));
    if (size < 0) { fail(g, st, kEinval, 87u); return kFail; }
    if (!it->second.write) { fail(g, st, kEacces, 5u); return kFail; }
    if (!allowed(g, st, "_chsize", it->second.path)) return kFail;
    const uint64_t host = it->second.host;
    int64_t saved = 0, ignored = 0;
    if (!seek_to(g, st, host, 0, 1u, saved)) return kFail;
    bool ok = seek_to(g, st, host, size, 0u, ignored);
    if (ok) {
        Host::FileCall resize{Host::FileCall::Kind::End};
        resize.handle = host;
        ok = host_file(g, st, resize);
    }
    seek_to(g, st, host, saved, 0u, ignored);
    return ok ? 0u : kFail;
}

// ---- descriptor I/O for the _read, _write and _close routes of Guest ----

constexpr uint32_t kIoChunk = 1u << 24;

inline std::optional<int32_t> fd_read(Guest& g, int32_t fd, uint32_t buf, uint32_t count) {
    const std::shared_ptr<State> st = find_state(g);
    if (!st || fd < 0) return std::nullopt;
    const auto it = st->fds.find(static_cast<uint32_t>(fd));
    if (it == st->fds.end()) return std::nullopt;
    if (!it->second.read) { fail(g, *st, kEbadf, 5u); return -1; }
    if (count > 0x7fffffffu) { fail(g, *st, kEinval, 87u); return -1; }
    if (count == 0u) return 0;
    if (!writable(g.mem, buf, count)) { fail(g, *st, kEinval, 87u); return -1; }
    uint32_t done = 0;
    while (done < count) {
        const uint32_t want = std::min(count - done, kIoChunk);
        Host::FileCall q{Host::FileCall::Kind::Read};
        q.handle = it->second.host;
        q.args[0] = want;
        if (!g.call_file(q)) {
            if (done != 0u) break;
            const uint32_t code = q.error ? q.error : 120u;
            fail(g, *st, code == 5u ? kEbadf : win_errno(code), code);
            return -1;
        }
        const uint32_t got = q.args[1];
        if (got > want || q.data.size() < got) { fail(g, *st, kEinval, 87u); return done != 0u ? static_cast<int32_t>(done) : -1; }
        if (got != 0u) g.mem.write_bytes(buf + done, q.data.data(), got);
        done += got;
        if (got < want) break;
    }
    return static_cast<int32_t>(done);
}

inline std::optional<int32_t> fd_write(Guest& g, int32_t fd, uint32_t buf, uint32_t count) {
    const std::shared_ptr<State> st = find_state(g);
    if (!st || fd < 0) return std::nullopt;
    const auto it = st->fds.find(static_cast<uint32_t>(fd));
    if (it == st->fds.end()) return std::nullopt;
    if (!it->second.write) { fail(g, *st, kEbadf, 5u); return -1; }
    if (count > 0x7fffffffu) { fail(g, *st, kEinval, 87u); return -1; }
    if (count == 0u) return 0;
    if (!readable(g.mem, buf, count)) { fail(g, *st, kEinval, 87u); return -1; }
    if (it->second.append) {
        int64_t end = 0;
        if (!seek_to(g, *st, it->second.host, 0, 2u, end)) return -1;
    }
    uint32_t done = 0;
    while (done < count) {
        const uint32_t want = std::min(count - done, kIoChunk);
        Host::FileCall q{Host::FileCall::Kind::Write};
        q.handle = it->second.host;
        q.data = g.mem.read_bytes(buf + done, want);
        if (!g.call_file(q)) {
            const uint32_t code = q.error ? q.error : 120u;
            fail(g, *st, code == 5u ? kEbadf : win_errno(code), code);
            return -1;
        }
        const uint32_t put = q.args[0];
        if (put > want) { fail(g, *st, kEinval, 87u); return -1; }
        done += put;
        if (put < want) break;
    }
    if (done < count) { fail(g, *st, kEnospc, 112u); return -1; }
    return static_cast<int32_t>(done);
}

inline std::optional<int32_t> fd_close(Guest& g, int32_t fd) {
    const std::shared_ptr<State> st = find_state(g);
    if (!st || fd < 0) return std::nullopt;
    const auto it = st->fds.find(static_cast<uint32_t>(fd));
    if (it == st->fds.end()) return std::nullopt;
    Host::FileCall q{Host::FileCall::Kind::Close};
    q.handle = it->second.host;
    const bool ok = host_file(g, *st, q);
    st->fds.erase(it);  // the slot is released even when the host close failed: the handle is gone either way
    return ok ? 0 : -1;
}

// The size of the file behind an owned descriptor, read through the host Size call. -1 with errno set on a host error.
inline std::optional<int64_t> fd_filelength(Guest& g, int32_t fd) {
    const std::shared_ptr<State> st = find_state(g);
    if (!st || fd < 0) return std::nullopt;
    const auto it = st->fds.find(static_cast<uint32_t>(fd));
    if (it == st->fds.end()) return std::nullopt;
    Host::FileCall q{Host::FileCall::Kind::Size};
    q.handle = it->second.host;
    q.args[0] = 1;  // the high dword comes back in args[1]
    if (!host_file(g, *st, q)) return -1;
    return static_cast<int64_t>((uint64_t(q.args[1]) << 32) | uint32_t(q.value));
}

inline uint32_t utime_route(Guest& g, State& st, Cpu& c) {
    std::string path;
    const uint32_t times = c.arg(1);
    if (!read_path(g, st, c.arg(0), path)) return kFail;
    uint32_t accessed = 0, modified = 0;
    if (times != 0u) {
        if (!readable(g.mem, times, 8)) { fail(g, st, kEinval, 87u); return kFail; }
        const int32_t a = as_i32(g.mem.r32(times)), m = as_i32(g.mem.r32(times + 4u));
        if (a < 0 || m < 0) { fail(g, st, kEinval, 87u); return kFail; }
        accessed = static_cast<uint32_t>(a);
        modified = static_cast<uint32_t>(m);
    } else {
        int64_t now = 0;
        uint32_t millis = 0;
        if (!guest_clock(g, now, millis)) { fail(g, st, kEnomem, 8u); return kFail; }
        accessed = modified = static_cast<uint32_t>(now & 0x7fffffffll);
    }
    if (!allowed(g, st, "_utime", path)) return kFail;
    Host::FileCall opened{Host::FileCall::Kind::CreateA};
    opened.path_a = path;
    opened.args[0] = 0x100u;       // FILE_WRITE_ATTRIBUTES
    opened.args[1] = 3u;           // FILE_SHARE_READ | FILE_SHARE_WRITE
    opened.args[2] = 3u;           // OPEN_EXISTING
    opened.args[3] = 0x02000000u;  // FILE_FLAG_BACKUP_SEMANTICS: directories too
    if (!g.call_file(opened) || opened.value == UINT64_MAX) {
        const uint32_t code = opened.error ? opened.error : 120u;
        fail(g, st, win_errno(code), code);
        return kFail;
    }
    Host::FileCall settime{Host::FileCall::Kind::SetTime};
    settime.handle = opened.value;
    settime.args[0] = 0;
    settime.args[1] = 1;
    settime.args[2] = 1;
    settime.data.assign(24, 0);
    const uint64_t at = unix_to_filetime(accessed), mt = unix_to_filetime(modified);
    for (unsigned i = 0; i < 8u; ++i) {
        settime.data[8u + i] = static_cast<uint8_t>((at >> (8u * i)) & 0xffu);
        settime.data[16u + i] = static_cast<uint8_t>((mt >> (8u * i)) & 0xffu);
    }
    const bool ok = host_file(g, st, settime);
    Host::FileCall closer{Host::FileCall::Kind::Close};
    closer.handle = opened.value;
    g.call_file(closer);
    return ok ? 0u : kFail;
}

// ---- directory enumeration ----

// _finddata_t (32-bit): attrib, time_create, time_access, time_write, size, name[260] = 280 bytes.
inline bool store_finddata(Guest& g, State& st, uint32_t dst, const std::vector<uint8_t>& data) {
    if (data.size() != 320u || !writable(g.mem, dst, 280)) { fail(g, st, kEinval, 87u); return false; }
    auto stamp = [&data](size_t at) -> uint32_t {
        const uint64_t ft = le64(data, at);
        return ft == 0u ? 0xffffffffu : filetime_to_unix(ft);
    };
    std::vector<uint8_t> out(280, 0);
    put32(out, 0, le32(data, 0));
    put32(out, 4, stamp(4));
    put32(out, 8, stamp(12));
    put32(out, 12, stamp(20));
    put32(out, 16, le32(data, 32));  // nFileSizeLow (the high dword does not fit _fsize_t)
    std::memcpy(out.data() + 20, data.data() + 44, 259);
    g.mem.write_bytes(dst, out.data(), 280);
    return true;
}

inline uint32_t findfirst_route(Guest& g, State& st, Cpu& c) {
    std::string spec;
    const uint32_t dst = c.arg(1);
    if (!read_path(g, st, c.arg(0), spec)) return kFail;
    if (!writable(g.mem, dst, 280)) { fail(g, st, kEinval, 87u); return kFail; }
    if (st.finds.size() >= kMaxFinds) { fail(g, st, kEmfile, 4u); return kFail; }
    Host::FileCall q{Host::FileCall::Kind::FindFirstA};
    q.path_a = spec;
    if (!host_file(g, st, q)) return kFail;
    if (!store_finddata(g, st, dst, q.data)) {
        Host::FileCall closer{Host::FileCall::Kind::FindClose};
        closer.handle = q.value;
        g.call_file(closer);
        return kFail;
    }
    const uint32_t id = 0x100u + ++st.find_serial;
    st.finds[id] = q.value;
    return id;
}

inline uint32_t findnext_route(Guest& g, State& st, Cpu& c) {
    const auto it = st.finds.find(c.arg(0));
    if (it == st.finds.end()) { fail(g, st, kEinval, 6u); return kFail; }
    if (!writable(g.mem, c.arg(1), 280)) { fail(g, st, kEinval, 87u); return kFail; }
    Host::FileCall q{Host::FileCall::Kind::FindNextA};
    q.handle = it->second;
    if (!host_file(g, st, q)) return kFail;
    return store_finddata(g, st, c.arg(1), q.data) ? 0u : kFail;
}

inline uint32_t findclose_route(Guest& g, State& st, Cpu& c) {
    const auto it = st.finds.find(c.arg(0));
    if (it == st.finds.end()) { fail(g, st, kEinval, 6u); return kFail; }
    Host::FileCall q{Host::FileCall::Kind::FindClose};
    q.handle = it->second;
    const bool ok = host_file(g, st, q);
    st.finds.erase(it);
    return ok ? 0u : kFail;
}

// ---- registration ----

inline uint32_t alloc_zeroed(Guest& g, uint32_t size) {
    const uint32_t at = g.heap.try_alloc(size);
    if (at == 0u) return 0u;
    const std::vector<uint8_t> zeros(size, 0);
    g.mem.write_bytes(at, zeros.data(), size);
    return at;
}

inline Report register_routes(Guest& g) {
    Report report;
    const std::shared_ptr<State> st = state_for(g);
    auto bound = [&g](const char* name) {
        const std::pair<std::string, std::string> key(kDll, Registry::key_sym(name));
        return g.reg.map.count(key) != 0 || g.reg.data.count(key) != 0;
    };
    auto route = [&g, &report, &bound](const char* name, unsigned argc, std::function<uint32_t(Cpu&)> body) {
        if (bound(name)) { ++report.skipped; return; }
        g.reg.add(kDll, name, Conv::Cdecl, argc, std::move(body));
        ++report.added;
    };
    auto refuse = [&g, &route, st](const char* name, unsigned argc, uint32_t result) {
        route(name, argc, [&g, st, result](Cpu&) -> uint32_t { fail(g, *st, kEacces, 5u); return result; });
    };

    // _doserrno lives in guest memory so every file route can keep it in step with errno.
    if (!bound("__doserrno")) st->doserrno = alloc_zeroed(g, 4);
    if (st->doserrno != 0u) {
        const uint32_t where = st->doserrno;
        route("__doserrno", 0, [where](Cpu&) -> uint32_t { return where; });
    } else {
        ++report.skipped;
    }

    // libm (13): double arguments, double results in ST(0)
    route("abs", 1, [](Cpu& c) -> uint32_t { return as_i32(c.arg(0)) < 0 ? 0u - c.arg(0) : c.arg(0); });
    route("acos", 2, [&g](Cpu& c) -> uint32_t {
        const double x = arg_double(c, 0);
        return math_result(g, c, std::acos(x), !std::isnan(x) && std::fabs(x) > 1.0, false);
    });
    route("atan", 2, [](Cpu& c) -> uint32_t { return return_double(c, std::atan(arg_double(c, 0))); });
    route("atan2", 4, [](Cpu& c) -> uint32_t { return return_double(c, std::atan2(arg_double(c, 0), arg_double(c, 2))); });
    route("cos", 2, [&g](Cpu& c) -> uint32_t {
        const double x = arg_double(c, 0);
        return math_result(g, c, std::cos(x), std::isinf(x), false);
    });
    route("difftime", 2, [](Cpu& c) -> uint32_t {
        return return_double(c, static_cast<double>(int64_t(as_i32(c.arg(0))) - int64_t(as_i32(c.arg(1)))));
    });
    route("exp", 2, [&g](Cpu& c) -> uint32_t {
        const double x = arg_double(c, 0), r = std::exp(x);
        return math_result(g, c, r, false, std::isinf(r) && !std::isinf(x));
    });
    route("fabs", 2, [](Cpu& c) -> uint32_t { return return_double(c, std::fabs(arg_double(c, 0))); });
    route("fmod", 4, [&g](Cpu& c) -> uint32_t {
        const double x = arg_double(c, 0), y = arg_double(c, 2);
        return math_result(g, c, std::fmod(x, y), !std::isnan(x) && !std::isnan(y) && (y == 0.0 || std::isinf(x)), false);
    });
    route("log", 2, [&g](Cpu& c) -> uint32_t {
        const double x = arg_double(c, 0);
        return math_result(g, c, std::log(x), x < 0.0, x == 0.0);
    });
    route("pow", 4, [&g](Cpu& c) -> uint32_t {
        const double x = arg_double(c, 0), y = arg_double(c, 2), r = std::pow(x, y);
        const bool domain = (x == 0.0 && y < 0.0) || (x < 0.0 && std::isfinite(y) && y != std::floor(y));
        return math_result(g, c, r, domain, std::isinf(r) && std::isfinite(x) && std::isfinite(y) && !domain);
    });
    route("sqrt", 2, [&g](Cpu& c) -> uint32_t {
        const double x = arg_double(c, 0);
        return math_result(g, c, std::sqrt(x), x < 0.0, false);
    });
    route("tan", 2, [&g](Cpu& c) -> uint32_t {
        const double x = arg_double(c, 0);
        return math_result(g, c, std::tan(x), std::isinf(x), false);
    });
    route("_ftol", 0, [](Cpu& c) -> uint32_t { return ftol_route(c); });

    // runtime services
    route("_assert", 3, [&g](Cpu& c) -> uint32_t { return assert_route(g, c); });
    route("raise", 1, [&g, st](Cpu& c) -> uint32_t { return raise_route(g, *st, c); });
    route("_except_handler3", 4, [](Cpu&) -> uint32_t { return 1u; });  // ExceptionContinueSearch
    route("_setjmp", 2, [&g, st](Cpu& c) -> uint32_t { return setjmp_route(g, *st, c); });
    route("_getpid", 0, [](Cpu&) -> uint32_t { return Guest::process_id; });
    route("__p__environ", 0, [&g, st](Cpu&) -> uint32_t { return environ_route(g, *st); });
    route("_putenv", 1, [&g, st](Cpu& c) -> uint32_t { return putenv_route(g, *st, c); });
    route("_isctype", 2, [](Cpu& c) -> uint32_t { return ctype_bits(as_i32(c.arg(0))) & c.arg(1) & 0xffffu; });

    // time
    route("ctime", 1, [&g, st](Cpu& c) -> uint32_t { return ctime_route(g, *st, c); });
    route("gmtime", 1, [&g, st](Cpu& c) -> uint32_t { return gmtime_route(g, *st, c); });
    route("localtime", 1, [&g, st](Cpu& c) -> uint32_t { return gmtime_route(g, *st, c); });  // local time is UTC
    route("mktime", 1, [&g, st](Cpu& c) -> uint32_t { return mktime_route(g, *st, c); });
    route("_ftime", 1, [&g, st](Cpu& c) -> uint32_t { return ftime_route(g, *st, c); });

    // strings
    route("_strcmpi", 2, [&g, st](Cpu& c) -> uint32_t { return compare_nocase(g, *st, c.arg(0), c.arg(1), kStringLimit); });
    route("_strnicmp", 3, [&g, st](Cpu& c) -> uint32_t { return compare_nocase(g, *st, c.arg(0), c.arg(1), c.arg(2)); });
    route("_strlwr", 1, [&g, st](Cpu& c) -> uint32_t { return case_route(g, *st, c, false); });
    route("_strupr", 1, [&g, st](Cpu& c) -> uint32_t { return case_route(g, *st, c, true); });
    route("strspn", 2, [&g, st](Cpu& c) -> uint32_t { return set_route(g, *st, c, SetOp::spn); });
    route("strcspn", 2, [&g, st](Cpu& c) -> uint32_t { return set_route(g, *st, c, SetOp::cspn); });
    route("strpbrk", 2, [&g, st](Cpu& c) -> uint32_t { return set_route(g, *st, c, SetOp::pbrk); });
    route("strncat", 3, [&g, st](Cpu& c) -> uint32_t { return strncat_route(g, *st, c); });
    route("strtok", 2, [&g, st](Cpu& c) -> uint32_t { return strtok_route(g, *st, c); });
    route("strtol", 3, [&g](Cpu& c) -> uint32_t { return strtol_route(g, c); });
    route("_splitpath", 5, [&g, st](Cpu& c) -> uint32_t { return splitpath_route(g, *st, c); });

    // FILE-based stdio: stdin, stdout and stderr only
    route("fgetc", 1, [&g, st](Cpu& c) -> uint32_t {
        const int index = g.file_index(c.arg(0));
        if (index != 0) fail(g, *st, kEbadf, 6u);
        return kEof;
    });
    route("_filbuf", 1, [&g, st](Cpu& c) -> uint32_t {
        const int index = g.file_index(c.arg(0));
        if (index != 0) fail(g, *st, kEbadf, 6u);
        return kEof;
    });
    route("fgets", 3, [&g, st](Cpu& c) -> uint32_t { return fgets_route(g, *st, c); });
    route("_flsbuf", 2, [&g, st](Cpu& c) -> uint32_t {
        const int index = g.file_index(c.arg(1));
        if (index < 1) { fail(g, *st, kEbadf, 6u); return kEof; }
        g.emit(index, std::string(1, static_cast<char>(c.arg(0) & 0xffu)));
        return c.arg(0) & 0xffu;
    });
    route("fseek", 3, [&g, st](Cpu& c) -> uint32_t {
        if (g.file_index(c.arg(0)) < 0) { fail(g, *st, kEbadf, 6u); return kFail; }
        fail(g, *st, c.arg(2) > 2u ? kEinval : kEbadf, 6u);
        return kFail;
    });
    route("ftell", 1, [&g, st](Cpu& c) -> uint32_t {
        if (g.file_index(c.arg(0)) < 0) { fail(g, *st, kEbadf, 6u); return kFail; }
        return 0u;
    });
    route("freopen", 3, [&g, st](Cpu& c) -> uint32_t {
        std::string path, mode;
        if (g.file_index(c.arg(2)) < 0) { fail(g, *st, kEbadf, 6u); return 0u; }
        if (!read_path(g, *st, c.arg(0), path)) return 0u;
        if (!c.arg(1) || read_narrow(g.mem, c.arg(1), 32u, mode) != Text::ok) { fail(g, *st, kEinval, 87u); return 0u; }
        if (mode.find_first_of("wa+") != std::string::npos && !allowed(g, *st, "freopen", path)) return 0u;
        fail(g, *st, kEnoent, 2u);  // no FILE layer: answers as fopen does
        return 0u;
    });

    // files, directories and descriptors
    route("_access", 2, [&g, st](Cpu& c) -> uint32_t { return access_route(g, *st, c); });
    route("_mkdir", 1, [&g, st](Cpu& c) -> uint32_t { return path_route(g, *st, c, PathOp::mkdir, "_mkdir"); });
    route("_rmdir", 1, [&g, st](Cpu& c) -> uint32_t { return path_route(g, *st, c, PathOp::rmdir, "_rmdir"); });
    route("remove", 1, [&g, st](Cpu& c) -> uint32_t { return path_route(g, *st, c, PathOp::remove, "remove"); });
    route("_unlink", 1, [&g, st](Cpu& c) -> uint32_t { return path_route(g, *st, c, PathOp::remove, "_unlink"); });
    route("rename", 2, [&g, st](Cpu& c) -> uint32_t { return rename_route(g, *st, c); });
    route("_stat", 2, [&g, st](Cpu& c) -> uint32_t { return stat_route(g, *st, c); });
    route("_utime", 2, [&g, st](Cpu& c) -> uint32_t { return utime_route(g, *st, c); });
    route("_fullpath", 3, [&g, st](Cpu& c) -> uint32_t { return fullpath_route(g, *st, c); });
    route("_getcwd", 2, [&g, st](Cpu& c) -> uint32_t { return getcwd_route(g, *st, c); });
    route("_open", 3, [&g, st](Cpu& c) -> uint32_t { return open_route(g, *st, c, false); });
    route("_sopen", 4, [&g, st](Cpu& c) -> uint32_t { return open_route(g, *st, c, true); });
    route("_lseek", 3, [&g, st](Cpu& c) -> uint32_t { return lseek_route(g, *st, c); });
    route("_chsize", 2, [&g, st](Cpu& c) -> uint32_t { return chsize_route(g, *st, c); });
    route("_findfirst", 2, [&g, st](Cpu& c) -> uint32_t { return findfirst_route(g, *st, c); });
    route("_findnext", 2, [&g, st](Cpu& c) -> uint32_t { return findnext_route(g, *st, c); });
    route("_findclose", 1, [&g, st](Cpu& c) -> uint32_t { return findclose_route(g, *st, c); });

    // process and shell spawning is refused
    refuse("_popen", 2, 0u);
    refuse("_pclose", 1, kFail);
    refuse("_execlp", 2, kFail);
    refuse("_execvp", 2, kFail);

    // data exports (3): memory is taken from the guest heap only when the name is free
    if (bound("_acmdln")) {
        ++report.skipped;
    } else {
        const uint32_t slot = alloc_zeroed(g, 4);
        if (slot == 0u) { ++report.skipped; } else {
            g.mem.w32(slot, g.cmdline_ptr);
            g.reg.add_data(kDll, "_acmdln", slot);
            ++report.added;
        }
    }
    if (bound("_adjust_fdiv")) {
        ++report.skipped;
    } else {
        const uint32_t slot = alloc_zeroed(g, 4);
        if (slot == 0u) { ++report.skipped; } else {
            g.reg.add_data(kDll, "_adjust_fdiv", slot);
            ++report.added;
        }
    }
    if (bound("_pctype")) {
        ++report.skipped;
    } else {
        const uint32_t slot = alloc_zeroed(g, 4), table = alloc_zeroed(g, 257u * 2u);
        if (slot == 0u || table == 0u) {
            if (slot != 0u) g.heap.release(slot);
            if (table != 0u) g.heap.release(table);
            ++report.skipped;
        } else {
            for (int32_t ch = 0; ch < 256; ++ch) g.mem.w(table + 2u + 2u * static_cast<uint32_t>(ch), ctype_bits(ch), 2);
            g.mem.w32(slot, table + 2u);  // _pctype[-1] is the EOF entry
            g.reg.add_data(kDll, "_pctype", slot);
            ++report.added;
        }
    }
    return report;
}

}  // namespace msvcrt_ext2

inline void register_msvcrt_ext2_routes(Guest& g) { static_cast<void>(msvcrt_ext2::register_routes(g)); }

// Descriptor I/O on the table _open and _sopen fill, for the _read, _write and _close routes to call first. Each
// returns std::nullopt for a descriptor this table does not own (0 to 2, or any other number), so the caller keeps its
// own handling there. For an owned descriptor the result is the route's return value, with errno set on failure:
// _read and _write answer the byte count or -1 (EBADF for a descriptor opened the other way round, EINVAL for a count
// above INT_MAX or a buffer that is not entirely accessible), _close answers 0 or -1 and frees the slot.
inline std::optional<int32_t> msvcrt_ext2_read(Guest& g, Cpu&, int32_t fd, uint32_t buf, uint32_t count) {
    return msvcrt_ext2::fd_read(g, fd, buf, count);
}
inline std::optional<int32_t> msvcrt_ext2_write(Guest& g, Cpu&, int32_t fd, uint32_t buf, uint32_t count) {
    return msvcrt_ext2::fd_write(g, fd, buf, count);
}
inline std::optional<int32_t> msvcrt_ext2_close(Guest& g, Cpu&, int32_t fd) {
    return msvcrt_ext2::fd_close(g, fd);
}
// The length for the _filelength and _filelengthi64 routes: std::nullopt for a descriptor this table does not own, else the
// size, or -1 with errno set when the host cannot answer.
inline std::optional<int64_t> msvcrt_ext2_filelength(Guest& g, int32_t fd) {
    return msvcrt_ext2::fd_filelength(g, fd);
}

}  // namespace x86

#ifdef X86_DELAY_EXT3_INCLUDE
#undef X86_DELAY_EXT3_INCLUDE
#include "x86_msvcrt_ext3.h"
#endif
