// SPDX-License-Identifier: GPL-3.0-or-later
// msvcrt.dll extension routes for PE32 guests, third batch: the 55 exports that Guest::register_all(),
// x86_msvcrt_ext.h and x86_msvcrt_ext2.h leave unbound (53 functions and 2 data cells). The call
// register_msvcrt_ext3_routes(*this) goes inside Guest::register_all(), right after register_msvcrt_ext2_routes(*this),
// so that it runs after the data table is cleared. A name that is already bound, as a route or as data, is left alone
// and counted as skipped, so a second call adds nothing. msvcrt_ext3::register_routes() does the same work and returns
// the added and skipped counts. The header includes x86_guest.h and x86_msvcrt_ext2.h; it shares the
// per-Guest State of x86_msvcrt_ext2.h (descriptor table, find handles, errno helpers, guard helper).
//
// Calling conventions:
//  - Every plain function is cdecl and pops nothing. wchar_t is 16 bits wide.
//  - The C++ exception and type_info members are __thiscall: ECX holds `this`, the remaining arguments are on the
//    stack and the callee pops them. x86_cpu.h has only Conv::Stdcall and Conv::Cdecl, so they are bound as
//    Conv::Stdcall with argc set to the number of stack arguments (this excluded) and read ECX in the handler. The
//    constructors, the copy constructor and operator= return `this` in EAX. _CxxThrowException is plain stdcall with
//    two arguments (object, throw info) and does not return.
//  - _CIcosh, _CIsinh and _CItanh take their operand in ST(0), replace it in place and leave EAX alone, like the
//    other _CI routes of x86_msvcrt_ext.h (an empty x87 stack yields a quiet NaN).
//
// Safety model:
//  - Every guest string read is bounded (paths 259 characters, general strings 1 MiB) and every guest buffer is range
//    checked before it is written. A bad pointer fails the call with EINVAL instead of faulting.
//  - Every file or directory mutation (_wopen with write intent, _wcreat, _wmkdir, _wrmdir, _wremove, _wunlink, _wchmod,
//    _wutime, _wfreopen with a write mode) resolves the absolute path first ("." and ".." folded, relative paths joined
//    to the host current directory) and asks Host::destructive_file_guard with that path. A denied request or a missing
//    guard gives -1 (or NULL) with errno EACCES before any host call is made.
//  - _wspawnv, _wspawnve, _wspawnvp and _wspawnvpe are refused: -1 with errno EACCES. _pipe is refused the same way.
//
// Honest limits, each also stated at its route:
//  - Wide paths are carried to the host as narrow strings, so a path with a character above U+00FF fails with EINVAL.
//    The descriptors _wopen and _wcreat return live in the table of x86_msvcrt_ext2.h (same limits: 32 entries,
//    binary I/O, closed through msvcrt_ext2_close). _wfindfirst handles share the _findfirst table and are released by
//    _findclose.
//  - FILE-based stdio knows only stdin, stdout and stderr: fgetwc reads end of file, fputwc and perror write to
//    stdout or stderr, rewind validates the stream and does nothing, _wfreopen reaches the guard for a write mode and
//    then fails with ENOENT.
//  - The C++ exception object is 12 bytes (vftable, message pointer, owns-message flag). The vftable holds two host
//    stubs (scalar deleting destructor, what) created on the first constructor call from the thunk table; if the table
//    is full the object gets a null vftable and errno ENOMEM. type_info's destructor does nothing. _CxxThrowException
//    raises 0xE06D7363 through the guest SEH chain with the three parameters of a 32-bit throw (0x19930520, object,
//    throw info); the C++ frame handler of this runtime declines every exception, so an unhandled throw ends the run
//    with an unsupported fault. A NULL object (a rethrow) is raised like any other.
//  - Locale data is the C locale. _Gettnames returns one heap block (46 dwords of pointers and flags, then the text)
//    in a private layout. _Getdays, _Getmonths and _Gettnames each build their block once and return the same pointer
//    on later calls, so repeated calls do not grow the guest heap; a block the guest freed is rebuilt.
//    _Strftime knows %a %A %b %B %c %d %H %I %j %m %M %p %S %U %w %W %x %X %y %Y %z %Z and %%
//    with the # flag; the locale argument is ignored and %Z prints UTC (this guest keeps local time as UTC).
//  - __crtCompareStringA compares bytes (ASCII case folding with NORM_IGNORECASE), __crtLCMapStringA maps ASCII case
//    only (LCMAP_LOWERCASE or LCMAP_UPPERCASE). _mbsspn assumes a single byte code page.
//  - _open_osfhandle adopts a guest file handle (from CreateFile) into the descriptor table and removes it from the
//    guest handle table, so the descriptor owns the host handle (as in the real CRT, _close closes it and a later
//    CloseHandle on the old value closes nothing). The access mode is not known, so the descriptor is readable and
//    writable.
//  - wcstombs, like the C locale of msvcrt.dll, narrows by truncation to a byte and fails with EILSEQ above U+00FF.
//  - bsearch runs the guest comparator through Cpu::call (cdecl, key first, element second) at most 32 times.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>
// Delay x86_msvcrt_ext4.h until namespace x86::msvcrt_ext3 below is defined.
#define X86_DELAY_EXT4_INCLUDE
#include "x86_guest.h"
#include "x86_msvcrt_ext2.h"

namespace x86 {
namespace msvcrt_ext3 {

namespace e2 = ::x86::msvcrt_ext2;

// Local copy of the _CI* x87 unary helper so ext3 does not depend on ext1
// (breaking the ext -> guest -> ext2 -> ext3 -> ext include cycle).
inline uint32_t ci_unary(Cpu& c, double (*fn)(double)) {
    if (c.fpu.is_empty(0)) {
        c.fpu.push(static_cast<Wide>(std::numeric_limits<double>::quiet_NaN()));
        return c.reg[EAX];
    }
    const double x = static_cast<double>(c.fpu.get(0));
    c.fpu.set(0, static_cast<Wide>(fn(x)));
    return c.reg[EAX];
}

constexpr const char* kDll = "msvcrt.dll";
constexpr uint32_t kEilseq = 42u;
constexpr uint32_t kWeof = 0xffffu;
constexpr uint32_t kObjectSize = 12u;  // exception: vftable, _m_what, _m_doFree
constexpr uint32_t kThrowCode = 0xE06D7363u, kThrowMagic = 0x19930520u;
constexpr uint32_t kWFindSize = 540u;  // _wfinddata_t: attrib, three times, size, wchar_t name[260]

struct Report {
    uint32_t added = 0, skipped = 0;
};

// A guest heap block handed out once and reused: its address and the bytes it was built with.
struct Cached {
    uint32_t at = 0;
    std::vector<uint8_t> image;
};

// Host stubs of the exception vftable and the C locale blocks, shared by the routes of one registration.
struct Local {
    uint32_t vtable = 0, unknown_what = 0;
    Cached days, months, tnames;
};

// ---- guest strings ----

// Reads up to `max` UTF-16 units of a NUL-terminated string. `truncated` means the limit came first.
inline e2::Text read_wide(Memory& mem, uint32_t p, uint32_t max, std::u16string& out) {
    out.clear();
    for (uint32_t i = 0; i < max; ++i) {
        const uint64_t at = uint64_t(p) + 2ull * i;
        if (at + 2ull > 0x100000000ull || !e2::readable(mem, static_cast<uint32_t>(at), 2)) return e2::Text::unreadable;
        const uint32_t unit = mem.r(static_cast<uint32_t>(at), 2);
        if (unit == 0u) return e2::Text::ok;
        out.push_back(static_cast<char16_t>(unit));
    }
    return e2::Text::truncated;
}

inline bool narrow_of(const std::u16string& wide, std::string& out) {
    out.clear();
    for (char16_t ch : wide) {
        if (static_cast<uint32_t>(ch) > 0xffu) return false;
        out.push_back(static_cast<char>(ch));
    }
    return true;
}

inline std::u16string wide_of(const std::string& text) {
    std::u16string wide;
    wide.reserve(text.size());
    for (char ch : text) wide.push_back(static_cast<char16_t>(e2::byte_of(ch)));
    return wide;
}

inline void put_wide(Memory& mem, uint32_t at, const std::u16string& wide) {
    std::vector<uint8_t> bytes((wide.size() + 1u) * 2u, 0);
    for (size_t i = 0; i < wide.size(); ++i) {
        bytes[2u * i] = static_cast<uint8_t>(static_cast<uint32_t>(wide[i]) & 0xffu);
        bytes[2u * i + 1u] = static_cast<uint8_t>((static_cast<uint32_t>(wide[i]) >> 8) & 0xffu);
    }
    mem.write_bytes(at, bytes.data(), static_cast<uint32_t>(bytes.size()));
}

// Address of unit `index` of a wide string, or false when it does not fit the 32-bit address space.
inline bool unit_address(uint32_t base, size_t index, uint32_t& out) {
    const uint64_t at = uint64_t(base) + 2ull * uint64_t(index);
    if (at > 0xffffffffull) return false;
    out = static_cast<uint32_t>(at);
    return true;
}

// A wide path argument, narrowed. Null or unreadable fails with EINVAL, a path of 260 characters or more and an empty
// path with ENOENT, a character above U+00FF with EINVAL.
inline bool read_wpath(Guest& g, e2::State& st, uint32_t ptr, std::string& out) {
    std::u16string wide;
    if (ptr == 0u) { e2::fail(g, st, e2::kEinval, 87u); return false; }
    const e2::Text t = read_wide(g.mem, ptr, e2::kPathLimit, wide);
    if (t == e2::Text::unreadable) { e2::fail(g, st, e2::kEinval, 87u); return false; }
    if (t == e2::Text::truncated) { e2::fail(g, st, e2::kEnoent, 206u); return false; }
    if (wide.empty()) { e2::fail(g, st, e2::kEnoent, 2u); return false; }
    if (!narrow_of(wide, out)) { e2::fail(g, st, e2::kEinval, 87u); return false; }
    return true;
}

// Puts a narrow copy of a path in the stack slot of argument `index` for the length of one call to an x86_msvcrt_ext2.h
// route that reads that argument. A cdecl callee owns its argument slots; the slot is restored on destruction.
struct NarrowArg {
    Guest& guest;
    uint32_t slot, saved = 0, copy = 0;
    bool ok = false;
    NarrowArg(Guest& g, e2::State& st, Cpu& cpu, unsigned index, const std::string& narrow)
        : guest(g), slot(cpu.reg[ESP] + 4u + 4u * index) {
        copy = guest.heap.try_alloc(static_cast<uint32_t>(narrow.size() + 1u));
        if (copy == 0u) { e2::fail(guest, st, e2::kEnomem, 8u); return; }
        guest.mem.write_bytes(copy, narrow.c_str(), static_cast<uint32_t>(narrow.size() + 1u));
        saved = guest.mem.r32(slot);
        guest.mem.w32(slot, copy);
        ok = true;
    }
    NarrowArg(const NarrowArg&) = delete;
    NarrowArg& operator=(const NarrowArg&) = delete;
    ~NarrowArg() {
        if (ok) guest.mem.w32(slot, saved);
        if (copy != 0u) guest.heap.release(copy);
    }
};

// ---- wide files and directories ----

inline uint32_t waccess_route(Guest& g, e2::State& st, Cpu& c) {
    std::string path;
    if (!read_wpath(g, st, c.arg(0), path)) return e2::kFail;
    NarrowArg arg(g, st, c, 0, path);
    return arg.ok ? e2::access_route(g, st, c) : e2::kFail;
}

inline uint32_t wstat_route(Guest& g, e2::State& st, Cpu& c) {
    std::string path;
    if (!read_wpath(g, st, c.arg(0), path)) return e2::kFail;
    NarrowArg arg(g, st, c, 0, path);
    return arg.ok ? e2::stat_route(g, st, c) : e2::kFail;
}

inline uint32_t wputenv_route(Guest& g, e2::State& st, Cpu& c) {
    std::u16string wide;
    std::string text;
    const uint32_t p = c.arg(0);
    if (!p || read_wide(g.mem, p, e2::kEnvVarLimit, wide) != e2::Text::ok || !narrow_of(wide, text)) {
        e2::fail(g, st, e2::kEinval);
        return e2::kFail;
    }
    NarrowArg arg(g, st, c, 0, text);
    return arg.ok ? e2::putenv_route(g, st, c) : e2::kFail;
}

inline uint32_t wchdir_route(Guest& g, e2::State& st, Cpu& c) {
    std::string path;
    if (!read_wpath(g, st, c.arg(0), path)) return e2::kFail;
    Host::FileCall q{Host::FileCall::Kind::SetCurrentDirectoryW};
    q.path_w = wide_of(path);
    return e2::host_file(g, st, q) ? 0u : e2::kFail;
}

inline uint32_t wpath_route(Guest& g, e2::State& st, Cpu& c, e2::PathOp op, const char* name) {
    std::string path;
    if (!read_wpath(g, st, c.arg(0), path)) return e2::kFail;
    if (!e2::allowed(g, st, name, path)) return e2::kFail;
    Host::FileCall q{op == e2::PathOp::rmdir ? Host::FileCall::Kind::RemoveDirectoryA : Host::FileCall::Kind::AttributesA};
    q.path_a = path;
    if (op == e2::PathOp::mkdir) q.operation = Host::FileCall::Operation::CreateDirectoryA;
    else if (op == e2::PathOp::remove) q.operation = Host::FileCall::Operation::DeleteA;
    return e2::host_file(g, st, q) ? 0u : e2::kFail;
}

// _S_IWRITE (0x80) clears the read-only attribute, a mode with only _S_IREAD (0x100) sets it.
inline uint32_t wchmod_route(Guest& g, e2::State& st, Cpu& c) {
    std::string path;
    if (!read_wpath(g, st, c.arg(0), path)) return e2::kFail;
    const uint32_t mode = c.arg(1);
    if ((mode & ~0x180u) != 0u) { e2::fail(g, st, e2::kEinval, 87u); return e2::kFail; }
    if (!e2::allowed(g, st, "_wchmod", path)) return e2::kFail;
    Host::FileCall get{Host::FileCall::Kind::AttributesA};
    get.path_a = path;
    if (!e2::host_file(g, st, get)) return e2::kFail;
    const uint32_t base = static_cast<uint32_t>(get.value) & ~0x80u;
    uint32_t attrs = (mode & 0x80u) != 0u ? (base & ~0x01u) : (base | 0x01u);
    if (attrs == 0u) attrs = 0x80u;
    Host::FileCall set{Host::FileCall::Kind::SetAttributesW};
    set.path_w = wide_of(path);
    set.args[0] = attrs;
    return e2::host_file(g, st, set) ? 0u : e2::kFail;
}

inline uint32_t wutime_route(Guest& g, e2::State& st, Cpu& c) {
    std::string path;
    const uint32_t times = c.arg(1);
    if (!read_wpath(g, st, c.arg(0), path)) return e2::kFail;
    uint32_t accessed = 0, modified = 0;
    if (times != 0u) {
        if (!e2::readable(g.mem, times, 8)) { e2::fail(g, st, e2::kEinval, 87u); return e2::kFail; }
        const int32_t a = e2::as_i32(g.mem.r32(times)), m = e2::as_i32(g.mem.r32(times + 4u));
        if (a < 0 || m < 0) { e2::fail(g, st, e2::kEinval, 87u); return e2::kFail; }
        accessed = static_cast<uint32_t>(a);
        modified = static_cast<uint32_t>(m);
    } else {
        int64_t now = 0;
        uint32_t millis = 0;
        if (!e2::guest_clock(g, now, millis)) { e2::fail(g, st, e2::kEnomem, 8u); return e2::kFail; }
        accessed = modified = static_cast<uint32_t>(now & 0x7fffffffll);
    }
    if (!e2::allowed(g, st, "_wutime", path)) return e2::kFail;
    Host::FileCall opened{Host::FileCall::Kind::CreateA};
    opened.path_a = path;
    opened.args[0] = 0x100u;       // FILE_WRITE_ATTRIBUTES
    opened.args[1] = 3u;           // FILE_SHARE_READ | FILE_SHARE_WRITE
    opened.args[2] = 3u;           // OPEN_EXISTING
    opened.args[3] = 0x02000000u;  // FILE_FLAG_BACKUP_SEMANTICS: directories too
    if (!g.call_file(opened) || opened.value == UINT64_MAX) {
        const uint32_t code = opened.error ? opened.error : 120u;
        e2::fail(g, st, e2::win_errno(code), code);
        return e2::kFail;
    }
    Host::FileCall settime{Host::FileCall::Kind::SetTime};
    settime.handle = opened.value;
    settime.args[0] = 0;
    settime.args[1] = 1;
    settime.args[2] = 1;
    settime.data.assign(24, 0);
    const uint64_t at = e2::unix_to_filetime(accessed), mt = e2::unix_to_filetime(modified);
    for (unsigned i = 0; i < 8u; ++i) {
        settime.data[8u + i] = static_cast<uint8_t>((at >> (8u * i)) & 0xffu);
        settime.data[16u + i] = static_cast<uint8_t>((mt >> (8u * i)) & 0xffu);
    }
    const bool ok = e2::host_file(g, st, settime);
    Host::FileCall closer{Host::FileCall::Kind::Close};
    closer.handle = opened.value;
    g.call_file(closer);
    return ok ? 0u : e2::kFail;
}

// Same flag handling as _open of x86_msvcrt_ext2.h with the default sharing mode (_SH_DENYNO).
inline uint32_t wopen_core(Guest& g, e2::State& st, const std::string& path, uint32_t oflag, uint32_t pmode, const char* name) {
    constexpr uint32_t kAppend = 0x8u, kTemporary = 0x40u, kCreat = 0x100u, kTrunc = 0x200u, kExcl = 0x400u,
        kKnown = 0x3u | 0x8u | 0x10u | 0x20u | 0x40u | 0x80u | 0x100u | 0x200u | 0x400u | 0x1000u | 0x4000u | 0x8000u;
    const uint32_t rights = oflag & 3u;
    if ((oflag & ~kKnown) != 0u || rights == 3u) { e2::fail(g, st, e2::kEinval, 87u); return e2::kFail; }
    const bool writes = rights != 0u || (oflag & (kAppend | kCreat | kTrunc | kTemporary)) != 0u;
    std::string full = path;
    if (writes && (!e2::absolute_path(g, st, path, full) || !e2::allowed(g, st, name, full))) return e2::kFail;
    uint32_t fd = e2::kFirstFd;
    while (fd < e2::kFirstFd + e2::kMaxFds && st.fds.count(fd)) ++fd;
    if (fd >= e2::kFirstFd + e2::kMaxFds) { e2::fail(g, st, e2::kEmfile, 4u); return e2::kFail; }
    Host::FileCall q{Host::FileCall::Kind::CreateA};
    q.path_a = path;
    q.args[0] = (rights == 0u ? 0x80000000u : rights == 1u ? 0x40000000u : 0xc0000000u);
    q.args[1] = 3u;
    q.args[2] = (oflag & kCreat) ? ((oflag & kExcl) ? 1u : (oflag & kTrunc) ? 2u : 4u) : (oflag & kTrunc) ? 5u : 3u;
    q.args[3] = (((oflag & kCreat) && (pmode & 0x80u) == 0u) ? 0x01u : 0x80u) | ((oflag & kTemporary) ? 0x04000000u : 0u);
    if (!g.call_file(q) || q.value == UINT64_MAX) {
        const uint32_t code = q.error ? q.error : 120u;
        e2::fail(g, st, e2::win_errno(code), code);
        return e2::kFail;
    }
    e2::FdEntry entry;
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

// _wcreat is _wopen(path, _O_CREAT | _O_TRUNC | _O_RDWR, pmode), as in Wine's dlls/msvcrt/file.c.
inline uint32_t wopen_route(Guest& g, e2::State& st, Cpu& c, bool create_only) {
    std::string path;
    if (!read_wpath(g, st, c.arg(0), path)) return e2::kFail;
    if (create_only) return wopen_core(g, st, path, 0x100u | 0x200u | 0x2u, c.arg(1), "_wcreat");
    return wopen_core(g, st, path, c.arg(1), c.arg(2), "_wopen");
}

inline uint32_t wfullpath_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t dst = c.arg(0), rel_ptr = c.arg(1), max = c.arg(2);
    std::string rel, full;
    if (rel_ptr != 0u) {
        std::u16string wide;
        const e2::Text t = read_wide(g.mem, rel_ptr, e2::kPathLimit, wide);
        if (t == e2::Text::unreadable || !narrow_of(wide, rel)) { e2::fail(g, st, e2::kEinval, 87u); return 0u; }
        if (t == e2::Text::truncated) { e2::fail(g, st, e2::kErange, 206u); return 0u; }
    }
    if (!e2::absolute_path(g, st, rel, full)) return 0u;
    const uint64_t need = uint64_t(full.size()) + 1u;
    uint32_t out = dst;
    if (dst == 0u) {
        if (need > e2::kAllocLimit) { e2::fail(g, st, e2::kErange); return 0u; }
        out = g.heap.try_alloc(static_cast<uint32_t>(need * 2u));
        if (out == 0u) { e2::fail(g, st, e2::kEnomem); return 0u; }
    } else if (need > max) {
        e2::fail(g, st, e2::kErange, 111u);
        return 0u;
    }
    if (!e2::writable(g.mem, out, static_cast<uint32_t>(need * 2u))) { e2::fail(g, st, e2::kEinval, 87u); return 0u; }
    put_wide(g.mem, out, wide_of(full));
    return out;
}

// ---- wide directory enumeration ----

inline bool store_wfinddata(Guest& g, e2::State& st, uint32_t dst, const std::vector<uint8_t>& data) {
    if (data.size() != 320u || !e2::writable(g.mem, dst, kWFindSize)) { e2::fail(g, st, e2::kEinval, 87u); return false; }
    auto stamp = [&data](size_t at) -> uint32_t {
        const uint64_t ft = e2::le64(data, at);
        return ft == 0u ? 0xffffffffu : e2::filetime_to_unix(ft);
    };
    std::vector<uint8_t> out(kWFindSize, 0);
    e2::put32(out, 0, e2::le32(data, 0));
    e2::put32(out, 4, stamp(4));
    e2::put32(out, 8, stamp(12));
    e2::put32(out, 12, stamp(20));
    e2::put32(out, 16, e2::le32(data, 32));
    for (size_t i = 0; i < 259u && data[44u + i] != 0u; ++i) out[20u + 2u * i] = data[44u + i];
    g.mem.write_bytes(dst, out.data(), kWFindSize);
    return true;
}

inline uint32_t wfindfirst_route(Guest& g, e2::State& st, Cpu& c) {
    std::string spec;
    const uint32_t dst = c.arg(1);
    if (!read_wpath(g, st, c.arg(0), spec)) return e2::kFail;
    if (!e2::writable(g.mem, dst, kWFindSize)) { e2::fail(g, st, e2::kEinval, 87u); return e2::kFail; }
    if (st.finds.size() >= e2::kMaxFinds) { e2::fail(g, st, e2::kEmfile, 4u); return e2::kFail; }
    Host::FileCall q{Host::FileCall::Kind::FindFirstA};
    q.path_a = spec;
    if (!e2::host_file(g, st, q)) return e2::kFail;
    if (!store_wfinddata(g, st, dst, q.data)) {
        Host::FileCall closer{Host::FileCall::Kind::FindClose};
        closer.handle = q.value;
        g.call_file(closer);
        return e2::kFail;
    }
    const uint32_t id = 0x100u + ++st.find_serial;
    st.finds[id] = q.value;
    return id;
}

inline uint32_t wfindnext_route(Guest& g, e2::State& st, Cpu& c) {
    const auto it = st.finds.find(c.arg(0));
    if (it == st.finds.end()) { e2::fail(g, st, e2::kEinval, 6u); return e2::kFail; }
    if (!e2::writable(g.mem, c.arg(1), kWFindSize)) { e2::fail(g, st, e2::kEinval, 87u); return e2::kFail; }
    Host::FileCall q{Host::FileCall::Kind::FindNextA};
    q.handle = it->second;
    if (!e2::host_file(g, st, q)) return e2::kFail;
    return store_wfinddata(g, st, c.arg(1), q.data) ? 0u : e2::kFail;
}

// ---- C++ exception, type_info and throw ----

// Frees the message of an exception object when the object owns it, and clears both fields.
inline void release_what(Guest& g, uint32_t obj) {
    if (!e2::writable(g.mem, obj, kObjectSize)) return;
    const uint32_t what = g.mem.r32(obj + 4u), owned = g.mem.r32(obj + 8u);
    if (owned != 0u && what != 0u && g.heap.size_of(what) != 0u) g.heap.release(what);
    g.mem.w32(obj + 4u, 0u);
    g.mem.w32(obj + 8u, 0u);
}

// Stores the message pointer and the owns flag. With `copy` the text is duplicated into the guest heap and owned.
inline void store_what(Guest& g, e2::State& st, uint32_t obj, uint32_t text, bool copy) {
    uint32_t stored = 0, owned = 0;
    if (text != 0u && copy) {
        std::string s;
        if (e2::read_narrow(g.mem, text, e2::kStringLimit, s) != e2::Text::ok) {
            e2::fail(g, st, e2::kEinval, 87u);
        } else {
            stored = e2::put_text(g, s);
            if (stored == 0u) e2::fail(g, st, e2::kEnomem, 8u);
            else owned = 1u;
        }
    } else if (text != 0u) {
        stored = text;
    }
    g.mem.w32(obj + 4u, stored);
    g.mem.w32(obj + 8u, owned);
}

inline uint32_t what_of(Guest& g, Local& local, uint32_t obj) {
    if (e2::readable(g.mem, obj, kObjectSize)) {
        const uint32_t what = g.mem.r32(obj + 4u);
        if (what != 0u) return what;
    }
    if (local.unknown_what == 0u) local.unknown_what = e2::put_text(g, "Unknown exception");
    return local.unknown_what;
}

// Creates the vftable (scalar deleting destructor, what) on first use. False when the thunk table or heap is full.
inline bool ensure_vtable(Guest& g, Cpu& c, const std::shared_ptr<Local>& local) {
    if (local->vtable != 0u) return true;
    const size_t before = c.thunks.entries.size();
    try {
        const uint32_t dtor = c.thunks.add(Thunk{kDll, "??_Gexception@@UAEPAXI@Z", Conv::Stdcall, 1u,
            [&g](Cpu& cpu) -> uint32_t {
                const uint32_t self = cpu.reg[ECX];
                release_what(g, self);
                if ((cpu.arg(0) & 1u) != 0u && g.heap.size_of(self) != 0u) g.heap.release(self);
                return self;
            }});
        const uint32_t what = c.thunks.add(Thunk{kDll, "?what@exception@@UBEPBDXZ", Conv::Stdcall, 0u,
            [&g, local](Cpu& cpu) -> uint32_t { return what_of(g, *local, cpu.reg[ECX]); }});
        const uint32_t table = g.heap.try_alloc(8u);
        if (table == 0u) { c.thunks.truncate(before); return false; }
        g.mem.w32(table, dtor);
        g.mem.w32(table + 4u, what);
        local->vtable = table;
    } catch (const std::exception&) {
        c.thunks.truncate(before);
        return false;
    }
    return true;
}

// Writes the vftable pointer and copies the message of `src` (0 for none; an owned message is duplicated, a borrowed
// one is shared).
inline void build_exception(Guest& g, e2::State& st, Cpu& c, const std::shared_ptr<Local>& local, uint32_t self,
                            uint32_t text, bool copy) {
    if (ensure_vtable(g, c, local)) {
        g.mem.w32(self, local->vtable);
    } else {
        g.mem.w32(self, 0u);
        e2::fail(g, st, e2::kEnomem, 8u);
    }
    store_what(g, st, self, text, copy);
}

inline uint32_t throw_route(Cpu& c) {
    const uint32_t params[3] = {kThrowMagic, c.arg(0), c.arg(1)};
    const uint32_t return_eip = c.mem.r32(c.reg[ESP]);
    if (c.dispatch_exception(kThrowCode, 1u, return_eip, 3u, params, c.reg[ESP] + 12u)) {
        c.host_transfer_requested = true;
        return 0u;
    }
    throw Fault(FaultKind::Unsupported, return_eip, kThrowCode,
                "unhandled C++ exception (_CxxThrowException): no FS:[0] handler or top-level filter handled it");
}

// _EH_prolog is the register-passing VC6 prolog: EAX holds the handler, EBP the caller's frame and the return address
// sits at [ESP]. It builds the {prev SEH, handler, -1, saved EBP} frame under the return address, links it at FS:[0],
// makes EBP the frame and returns to the caller with ESP at the new SEH record.
inline uint32_t eh_prolog_route(Cpu& c) {
    const uint32_t e = c.reg[ESP];
    if (e < 12u) throw Fault(FaultKind::AccessViolation, c.eip, e - 12u, "_EH_prolog stack underflow");
    c.grow_stack(e - 12u, 16u);
    if (!c.mem.range_accessible(e - 12u, 16u, PROT_W))
        throw Fault(FaultKind::AccessViolation, c.eip, e - 12u, "_EH_prolog: the stack below the return address is not writable");
    const uint32_t ret = c.mem.r32(e), prev_seh = c.mem.r32(c.fs_base);
    c.mem.w32(e, c.reg[EBP]);
    c.mem.w32(e - 4u, 0xFFFFFFFFu);
    c.mem.w32(e - 8u, c.reg[EAX]);
    c.mem.w32(e - 12u, prev_seh);
    c.mem.w32(c.fs_base, e - 12u);
    c.reg[EBP] = e; c.reg[ESP] = e - 12u; c.reg[EAX] = ret; c.eip = ret;
    c.host_transfer_requested = true;
    return ret;
}

// ---- locale and time ----

constexpr const char* kDayAbbr[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
constexpr const char* kDayName[7] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
constexpr const char* kMonthAbbr[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
constexpr const char* kMonthName[12] = {"January", "February", "March", "April", "May", "June", "July", "August",
                                        "September", "October", "November", "December"};

// A cached block is reused while it is still allocated and still holds the bytes it was built with; a guest that freed
// it (the real CRT hands out malloc blocks) gets a fresh one on the next call.
inline bool cached_valid(Guest& g, const Cached& block) {
    return block.at != 0u && g.heap.size_of(block.at) >= block.image.size() &&
           e2::readable(g.mem, block.at, static_cast<uint32_t>(block.image.size())) &&
           g.mem.read_bytes(block.at, static_cast<uint32_t>(block.image.size())) == block.image;
}

inline uint32_t names_route(Guest& g, e2::State& st, Cached& cache, bool days) {
    if (cached_valid(g, cache)) return cache.at;
    std::string text;
    for (size_t i = 0; i < (days ? 7u : 12u); ++i) {
        text += std::string(":") + (days ? kDayAbbr[i] : kMonthAbbr[i]) + ":" + (days ? kDayName[i] : kMonthName[i]);
    }
    const uint32_t at = e2::put_text(g, text);
    if (at == 0u) { e2::fail(g, st, e2::kEnomem, 8u); return 0u; }
    cache.at = at;
    cache.image.assign(text.begin(), text.end());
    cache.image.push_back(0u);
    return at;
}

// One block: 46 dwords (43 text pointers, calendar type, reference count, LCID), then the text itself.
inline uint32_t gettnames_route(Guest& g, e2::State& st, Cached& cache) {
    if (cached_valid(g, cache)) return cache.at;
    constexpr uint32_t kWords = 46u, kTexts = 43u;
    std::vector<std::string> text;
    for (const char* s : kDayAbbr) text.push_back(s);
    for (const char* s : kDayName) text.push_back(s);
    for (const char* s : kMonthAbbr) text.push_back(s);
    for (const char* s : kMonthName) text.push_back(s);
    for (const char* s : {"AM", "PM", "MM/dd/yy", "dddd, MMMM dd, yyyy", "HH:mm:ss"}) text.push_back(s);
    size_t strings = 0;
    for (const std::string& s : text) strings += s.size() + 1u;
    const uint32_t total = kWords * 4u + static_cast<uint32_t>(strings);
    const uint32_t block = g.heap.try_alloc(total);
    if (block == 0u) { e2::fail(g, st, e2::kEnomem, 8u); return 0u; }
    std::vector<uint8_t> image(total, 0);
    uint32_t at = kWords * 4u;
    for (uint32_t i = 0; i < kTexts; ++i) {
        e2::put32(image, 4u * i, block + at);
        std::memcpy(image.data() + at, text[i].c_str(), text[i].size() + 1u);
        at += static_cast<uint32_t>(text[i].size() + 1u);
    }
    e2::put32(image, 4u * kTexts, 1u);          // calendar type: Gregorian
    e2::put32(image, 4u * (kTexts + 2u), 0x409u);  // LCID
    g.mem.write_bytes(block, image.data(), total);
    cache.at = block;
    cache.image = std::move(image);
    return block;
}

// A broken-down time read from the guest. False when a field is out of range (yday is not checked).
inline bool load_tm(Guest& g, uint32_t at, e2::Tm& tm) {
    if (!e2::readable(g.mem, at, 36)) return false;
    int32_t v[8];
    for (uint32_t i = 0; i < 8u; ++i) v[i] = e2::as_i32(g.mem.r32(at + 4u * i));
    tm.sec = v[0]; tm.min = v[1]; tm.hour = v[2]; tm.mday = v[3]; tm.mon = v[4]; tm.year = v[5]; tm.wday = v[6]; tm.yday = v[7];
    return tm.sec >= 0 && tm.sec <= 60 && tm.min >= 0 && tm.min <= 59 && tm.hour >= 0 && tm.hour <= 23 &&
           tm.mday >= 1 && tm.mday <= 31 && tm.mon >= 0 && tm.mon <= 11 && tm.year >= 0 && tm.year <= 8099 &&
           tm.wday >= 0 && tm.wday <= 6;
}

inline uint32_t asctime_route(Guest& g, e2::State& st, Cpu& c) {
    e2::Tm tm;
    if (!load_tm(g, c.arg(0), tm)) { e2::fail(g, st, e2::kEinval); return 0u; }
    const uint32_t out = e2::static_buffer(g, st.ctime_buf, 32u);
    if (out == 0u) { e2::fail(g, st, e2::kEnomem); return 0u; }
    char text[32];
    std::snprintf(text, sizeof text, "%s %s %2d %02d:%02d:%02d %d\n", kDayAbbr[tm.wday], kMonthAbbr[tm.mon], tm.mday,
                  tm.hour, tm.min, tm.sec, tm.year + 1900);
    g.mem.write_bytes(out, text, static_cast<uint32_t>(std::strlen(text) + 1u));
    return out;
}

inline std::string digits(int32_t value, size_t width, bool plain) {
    std::string s = std::to_string(value);
    while (!plain && s.size() < width) s.insert(s.begin(), '0');
    return s;
}

// C locale strftime. False for an unknown specifier. `#` strips leading zeros and selects the long date forms.
inline bool format_time(const e2::Tm& tm, const std::string& fmt, std::string& out) {
    out.clear();
    const std::string short_date = digits(tm.mon + 1, 2, false) + "/" + digits(tm.mday, 2, false) + "/" + digits(tm.year % 100, 2, false);
    const std::string long_date = std::string(kDayName[tm.wday]) + ", " + kMonthName[tm.mon] + " " + digits(tm.mday, 2, false) +
                                  ", " + std::to_string(tm.year + 1900);
    const std::string clock_time = digits(tm.hour, 2, false) + ":" + digits(tm.min, 2, false) + ":" + digits(tm.sec, 2, false);
    for (size_t i = 0; i < fmt.size(); ++i) {
        if (fmt[i] != '%') { out.push_back(fmt[i]); continue; }
        if (++i >= fmt.size()) return false;
        const bool alt = fmt[i] == '#';
        if (alt && ++i >= fmt.size()) return false;
        const int32_t hour12 = tm.hour % 12 == 0 ? 12 : tm.hour % 12;
        switch (fmt[i]) {
        case 'a': out += kDayAbbr[tm.wday]; break;
        case 'A': out += kDayName[tm.wday]; break;
        case 'b': out += kMonthAbbr[tm.mon]; break;
        case 'B': out += kMonthName[tm.mon]; break;
        case 'c': out += alt ? long_date + " " + clock_time : short_date + " " + clock_time; break;
        case 'd': out += digits(tm.mday, 2, alt); break;
        case 'H': out += digits(tm.hour, 2, alt); break;
        case 'I': out += digits(hour12, 2, alt); break;
        case 'j': out += digits(tm.yday + 1, 3, alt); break;
        case 'm': out += digits(tm.mon + 1, 2, alt); break;
        case 'M': out += digits(tm.min, 2, alt); break;
        case 'p': out += tm.hour < 12 ? "AM" : "PM"; break;
        case 'S': out += digits(tm.sec, 2, alt); break;
        case 'U': out += digits((tm.yday + 7 - tm.wday) / 7, 2, alt); break;
        case 'w': out += digits(tm.wday, 1, alt); break;
        case 'W': out += digits((tm.yday + 7 - (tm.wday + 6) % 7) / 7, 2, alt); break;
        case 'x': out += alt ? long_date : short_date; break;
        case 'X': out += clock_time; break;
        case 'y': out += digits(tm.year % 100, 2, alt); break;
        case 'Y': out += std::to_string(tm.year + 1900); break;
        case 'z': case 'Z': out += "UTC"; break;
        case '%': out.push_back('%'); break;
        default: return false;
        }
    }
    return true;
}

inline uint32_t strftime_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t dst = c.arg(0), max = c.arg(1), fmt_ptr = c.arg(2), tm_ptr = c.arg(3);
    std::string fmt, out;
    e2::Tm tm;
    if (!dst || max == 0u || !fmt_ptr || !tm_ptr || !e2::writable(g.mem, dst, 1) ||
        e2::read_narrow(g.mem, fmt_ptr, e2::kSetLimit, fmt) != e2::Text::ok) {
        e2::fail(g, st, e2::kEinval);
        return 0u;
    }
    if (!load_tm(g, tm_ptr, tm) || tm.yday < 0 || tm.yday > 365 || !format_time(tm, fmt, out)) {
        g.mem.w8(dst, 0);
        e2::fail(g, st, e2::kEinval);
        return 0u;
    }
    if (out.size() >= max || !e2::writable(g.mem, dst, static_cast<uint32_t>(out.size() + 1u))) {
        g.mem.w8(dst, 0);
        e2::fail(g, st, e2::kErange);
        return 0u;
    }
    g.mem.write_bytes(dst, out.c_str(), static_cast<uint32_t>(out.size() + 1u));
    return static_cast<uint32_t>(out.size());
}

// ---- strings ----

// The text of a counted or NUL-terminated (count -1) guest string.
inline bool read_counted(Guest& g, uint32_t p, int32_t count, std::string& out) {
    out.clear();
    if (p == 0u || count < -1) return false;
    if (count == -1) return e2::read_narrow(g.mem, p, e2::kStringLimit, out) == e2::Text::ok;
    const uint32_t n = static_cast<uint32_t>(count);
    if (n > e2::kStringLimit) return false;
    if (n != 0u) {
        if (!e2::readable(g.mem, p, n)) return false;
        const std::vector<uint8_t> bytes = g.mem.read_bytes(p, n);
        out.assign(bytes.begin(), bytes.end());
    }
    return true;
}

// __crtCompareStringA(locale, flags, a, cchA, b, cchB, code_page): CSTR_LESS_THAN 1, CSTR_EQUAL 2, CSTR_GREATER_THAN 3.
inline uint32_t crt_compare_route(Guest& g, e2::State& st, Cpu& c) {
    std::string a, b;
    if (!read_counted(g, c.arg(2), e2::as_i32(c.arg(3)), a) || !read_counted(g, c.arg(4), e2::as_i32(c.arg(5)), b)) {
        e2::fail(g, st, e2::kEinval, 87u);
        return 0u;
    }
    const bool fold = (c.arg(1) & 1u) != 0u;
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
        const uint8_t x = e2::byte_of(fold ? e2::lower_of(a[i]) : a[i]), y = e2::byte_of(fold ? e2::lower_of(b[i]) : b[i]);
        if (x != y) return x < y ? 1u : 3u;
    }
    return a.size() == b.size() ? 2u : a.size() < b.size() ? 1u : 3u;
}

// __crtLCMapStringA(locale, flags, src, cchSrc, dst, cchDst, code_page, error): LCMAP_LOWERCASE 0x100 or
// LCMAP_UPPERCASE 0x200 only. Answers the number of bytes written, or the size needed when cchDst is 0.
inline uint32_t crt_lcmap_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t flags = c.arg(1), dst = c.arg(4);
    const int32_t count = e2::as_i32(c.arg(3)), room = e2::as_i32(c.arg(5));
    const bool lower = (flags & 0x100u) != 0u, upper = (flags & 0x200u) != 0u;
    std::string text;
    if (lower == upper || room < 0 || !read_counted(g, c.arg(2), count, text)) { e2::fail(g, st, e2::kEinval, 87u); return 0u; }
    const uint32_t needed = static_cast<uint32_t>(text.size()) + (count == -1 ? 1u : 0u);
    if (room == 0) return needed;
    if (static_cast<uint32_t>(room) < needed) { e2::fail(g, st, e2::kErange, 122u); return 0u; }
    if (needed == 0u) return 0u;
    if (!e2::writable(g.mem, dst, needed)) { e2::fail(g, st, e2::kEinval, 87u); return 0u; }
    for (char& ch : text) ch = lower ? e2::lower_of(ch) : e2::upper_of(ch);
    if (count == -1) text.push_back('\0');
    if (needed != 0u) g.mem.write_bytes(dst, text.data(), needed);
    return needed;
}

inline uint32_t fpclass_of(double v) {
    uint64_t bits = 0;
    std::memcpy(&bits, &v, sizeof bits);
    const bool negative = (bits >> 63) != 0u;
    const uint64_t exponent = (bits >> 52) & 0x7ffu, mantissa = bits & 0xfffffffffffffull;
    if (exponent == 0x7ffu) {
        if (mantissa == 0u) return negative ? 0x4u : 0x200u;
        return (mantissa & (1ull << 51)) != 0u ? 0x2u : 0x1u;
    }
    if (exponent == 0u) {
        if (mantissa == 0u) return negative ? 0x20u : 0x40u;
        return negative ? 0x10u : 0x80u;
    }
    return negative ? 0x8u : 0x100u;
}

// bsearch over a range that is checked once; the comparator is called as cmp(key, element), cdecl.
inline uint32_t bsearch_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t key = c.arg(0), base = c.arg(1), num = c.arg(2), width = c.arg(3), cmp = c.arg(4);
    if (width == 0u || cmp == 0u || (num != 0u && (key == 0u || base == 0u))) { e2::fail(g, st, e2::kEinval); return 0u; }
    if (num == 0u) return 0u;
    const uint64_t total = uint64_t(num) * width;
    if (total > 0xffffffffull || !e2::readable(g.mem, base, static_cast<uint32_t>(total))) {
        e2::fail(g, st, e2::kEinval);
        return 0u;
    }
    uint32_t lo = 0, hi = num;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2u;
        const uint32_t elem = base + mid * width;  // mid < num, so mid * width stays inside the checked range
        const int32_t order = e2::as_i32(c.call(cmp, {key, elem}));
        if (c.exited) return 0u;
        if (order == 0) return elem;
        if (order < 0) hi = mid;
        else lo = mid + 1u;
    }
    return 0u;
}

inline const char* error_text(uint32_t err) {
    switch (err) {
    case 0: return "No error";
    case 1: return "Operation not permitted";
    case 2: return "No such file or directory";
    case 5: return "Input/output error";
    case 9: return "Bad file descriptor";
    case 12: return "Not enough space";
    case 13: return "Permission denied";
    case 17: return "File exists";
    case 18: return "Improper link";
    case 22: return "Invalid argument";
    case 24: return "Too many open files";
    case 28: return "No space left on device";
    case 33: return "Domain error";
    case 34: return "Result too large";
    case 40: return "Function not implemented";
    case 41: return "Directory not empty";
    case 42: return "Illegal byte sequence";
    default: return "Unknown error";
    }
}

inline uint32_t perror_route(Guest& g, Cpu& c) {
    std::string message;
    const uint32_t p = c.arg(0);
    if (p == 0u || e2::read_narrow(g.mem, p, e2::kStringLimit, message) != e2::Text::ok) message.clear();
    const uint32_t err = (g.errno_ptr && e2::readable(g.mem, g.errno_ptr, 4)) ? g.mem.r32(g.errno_ptr) : 0u;
    g.emit(2, (message.empty() ? std::string() : message + ": ") + error_text(err) + "\n");
    return 0u;
}

// ---- wide strings ----

// Reads a wide string argument for the wcs routines; EINVAL on a null or unreadable pointer.
inline bool wide_arg(Guest& g, e2::State& st, uint32_t p, std::u16string& out) {
    if (p != 0u && read_wide(g.mem, p, e2::kStringLimit, out) == e2::Text::ok) return true;
    e2::fail(g, st, e2::kEinval);
    return false;
}

// wcscat and wcscpy: append at the end of dst, or overwrite it.
inline uint32_t wcscopy_route(Guest& g, e2::State& st, Cpu& c, bool append) {
    const uint32_t dst = c.arg(0);
    std::u16string src, tail;
    if (!wide_arg(g, st, c.arg(1), src)) return 0u;
    uint32_t at = dst;
    if (append) {
        if (!wide_arg(g, st, dst, tail) || !unit_address(dst, tail.size(), at)) { e2::fail(g, st, e2::kEinval); return 0u; }
    } else if (dst == 0u) {
        e2::fail(g, st, e2::kEinval);
        return 0u;
    }
    const uint64_t need = (uint64_t(src.size()) + 1u) * 2u;
    if (!e2::writable(g.mem, at, static_cast<uint32_t>(need))) { e2::fail(g, st, e2::kEinval); return 0u; }
    put_wide(g.mem, at, src);
    return dst;
}

inline uint32_t wcschr_route(Guest& g, e2::State& st, Cpu& c, bool last) {
    std::u16string s;
    if (!wide_arg(g, st, c.arg(0), s)) return 0u;
    const uint32_t ch = c.arg(1) & 0xffffu;
    size_t found = std::u16string::npos;
    for (size_t i = 0; i <= s.size(); ++i) {
        const uint32_t unit = i < s.size() ? static_cast<uint32_t>(s[i]) : 0u;
        if (unit == ch) {
            found = i;
            if (!last) break;
        }
    }
    uint32_t at = 0;
    return found != std::u16string::npos && unit_address(c.arg(0), found, at) ? at : 0u;
}

inline uint32_t wcscmp_route(Guest& g, e2::State& st, Cpu& c) {
    std::u16string a, b;
    if (!wide_arg(g, st, c.arg(0), a) || !wide_arg(g, st, c.arg(1), b)) return e2::kFail;  // -1, never "equal"
    for (size_t i = 0; i <= std::min(a.size(), b.size()); ++i) {
        const uint32_t x = i < a.size() ? static_cast<uint32_t>(a[i]) : 0u, y = i < b.size() ? static_cast<uint32_t>(b[i]) : 0u;
        if (x != y) return x < y ? e2::kFail : 1u;
    }
    return 0u;
}

// wcstombs in the C locale: each unit up to U+00FF is one byte, a larger unit fails with EILSEQ. A NULL destination
// answers the length; a destination is NUL terminated when the converted text is shorter than n.
inline uint32_t wcstombs_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t dst = c.arg(0), n = c.arg(2);
    std::u16string wide;
    if (!wide_arg(g, st, c.arg(1), wide)) return e2::kFail;
    const uint32_t count = dst == 0u ? static_cast<uint32_t>(wide.size()) : static_cast<uint32_t>(std::min<size_t>(wide.size(), n));
    for (uint32_t i = 0; i < count; ++i) {
        if (static_cast<uint32_t>(wide[i]) > 0xffu) { e2::fail(g, st, kEilseq); return e2::kFail; }
    }
    if (dst == 0u) return count;
    const uint32_t total = count < n ? count + 1u : count;
    if (total != 0u && !e2::writable(g.mem, dst, total)) { e2::fail(g, st, e2::kEinval); return e2::kFail; }
    std::string bytes;
    for (uint32_t i = 0; i < count; ++i) bytes.push_back(static_cast<char>(wide[i]));
    if (count < n) bytes.push_back('\0');
    if (total != 0u) g.mem.write_bytes(dst, bytes.data(), total);
    return count;
}

// mbstowcs in the C locale: each byte is one unit, zero extended. A NULL destination answers the length and ignores n;
// a destination is NUL terminated when the converted text is shorter than n.
inline uint32_t mbstowcs_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t dst = c.arg(0), src = c.arg(1), n = c.arg(2);
    std::string text;
    const uint32_t limit = dst == 0u ? e2::kStringLimit : std::min(n, e2::kStringLimit);
    const e2::Text read = src == 0u ? e2::Text::unreadable : e2::read_narrow(g.mem, src, limit, text);
    if (read == e2::Text::unreadable || (read == e2::Text::truncated && (dst == 0u || n > e2::kStringLimit))) {
        e2::fail(g, st, e2::kEinval);
        return e2::kFail;
    }
    const uint32_t count = static_cast<uint32_t>(text.size());
    if (dst == 0u) return count;
    const uint32_t total = count < n ? count + 1u : count;
    if (total != 0u && !e2::writable(g.mem, dst, total * 2u)) { e2::fail(g, st, e2::kEinval); return e2::kFail; }
    std::vector<uint8_t> units(static_cast<size_t>(total) * 2u, 0);
    for (uint32_t i = 0; i < count; ++i) units[2u * i] = e2::byte_of(text[i]);
    if (total != 0u) g.mem.write_bytes(dst, units.data(), total * 2u);
    return count;
}

// ---- descriptors ----

inline uint32_t open_osfhandle_route(Guest& g, e2::State& st, Cpu& c) {
    const uint32_t flags = c.arg(1);
    const auto handle = g.file_handles.find(c.arg(0));
    if (handle == g.file_handles.end()) { e2::fail(g, st, e2::kEbadf, 6u); return e2::kFail; }
    if ((flags & ~(0x8u | 0x80u | 0x4000u | 0x8000u)) != 0u) { e2::fail(g, st, e2::kEinval, 87u); return e2::kFail; }
    for (const auto& item : st.fds) {
        if (item.second.host == handle->second) { e2::fail(g, st, e2::kEinval, 87u); return e2::kFail; }
    }
    uint32_t fd = e2::kFirstFd;
    while (fd < e2::kFirstFd + e2::kMaxFds && st.fds.count(fd)) ++fd;
    if (fd >= e2::kFirstFd + e2::kMaxFds) { e2::fail(g, st, e2::kEmfile, 4u); return e2::kFail; }
    e2::FdEntry entry;
    entry.host = handle->second;
    entry.read = true;
    entry.write = true;
    entry.append = (flags & 0x8u) != 0u;
    st.fds[fd] = std::move(entry);
    g.file_handles.erase(handle);  // the descriptor is now the sole owner: a later CloseHandle cannot close it twice
    return fd;
}

// ---- registration ----

inline Report register_routes(Guest& g) {
    Report report;
    const std::shared_ptr<e2::State> st = e2::state_for(g);
    const std::shared_ptr<Local> local = std::make_shared<Local>();
    auto bound = [&g](const char* name) {
        const std::pair<std::string, std::string> key(kDll, Registry::key_sym(name));
        return g.reg.map.count(key) != 0 || g.reg.data.count(key) != 0;
    };
    auto add = [&g, &report, &bound](const char* name, Conv conv, unsigned argc, std::function<uint32_t(Cpu&)> body) {
        if (bound(name)) { ++report.skipped; return; }
        g.reg.add(kDll, name, conv, argc, std::move(body));
        ++report.added;
    };
    auto route = [&add](const char* name, unsigned argc, std::function<uint32_t(Cpu&)> body) {
        add(name, Conv::Cdecl, argc, std::move(body));
    };
    // __thiscall: ECX is `this`; argc counts the stack arguments the callee pops.
    auto member = [&add](const char* name, unsigned argc, std::function<uint32_t(Cpu&)> body) {
        add(name, Conv::Stdcall, argc, std::move(body));
    };
    auto refuse = [&g, &route, st](const char* name, unsigned argc) {
        route(name, argc, [&g, st](Cpu&) -> uint32_t { e2::fail(g, *st, e2::kEacces, 5u); return e2::kFail; });
    };

    // C++ exception and type_info (7)
    member("??0exception@@QAE@ABQBD@Z", 1, [&g, st, local](Cpu& c) -> uint32_t {
        const uint32_t self = c.reg[ECX], ref = c.arg(0);
        if (!e2::writable(g.mem, self, kObjectSize)) { e2::fail(g, *st, e2::kEinval); return self; }
        const uint32_t text = (ref != 0u && e2::readable(g.mem, ref, 4)) ? g.mem.r32(ref) : 0u;
        build_exception(g, *st, c, local, self, text, true);
        return self;
    });
    member("??0exception@@QAE@ABV0@@Z", 1, [&g, st, local](Cpu& c) -> uint32_t {
        const uint32_t self = c.reg[ECX], other = c.arg(0);
        if (!e2::writable(g.mem, self, kObjectSize)) { e2::fail(g, *st, e2::kEinval); return self; }
        const bool have = e2::readable(g.mem, other, kObjectSize);
        build_exception(g, *st, c, local, self, have ? g.mem.r32(other + 4u) : 0u, have && g.mem.r32(other + 8u) != 0u);
        return self;
    });
    member("??1exception@@UAE@XZ", 0, [&g](Cpu& c) -> uint32_t {
        release_what(g, c.reg[ECX]);
        return c.reg[ECX];
    });
    member("??1type_info@@UAE@XZ", 0, [](Cpu& c) -> uint32_t { return c.reg[ECX]; });
    member("??4exception@@QAEAAV0@ABV0@@Z", 1, [&g, st, local](Cpu& c) -> uint32_t {
        const uint32_t self = c.reg[ECX], other = c.arg(0);
        if (!e2::writable(g.mem, self, kObjectSize) || !e2::readable(g.mem, other, kObjectSize)) {
            e2::fail(g, *st, e2::kEinval);
            return self;
        }
        if (self == other) return self;
        const uint32_t text = g.mem.r32(other + 4u);
        const bool copy = g.mem.r32(other + 8u) != 0u;
        release_what(g, self);
        build_exception(g, *st, c, local, self, text, copy);
        return self;
    });
    member("?what@exception@@UBEPBDXZ", 0, [&g, local](Cpu& c) -> uint32_t { return what_of(g, *local, c.reg[ECX]); });
    add("_CxxThrowException", Conv::Stdcall, 2, [](Cpu& c) -> uint32_t { return throw_route(c); });
    route("_EH_prolog", 0, [](Cpu& c) -> uint32_t { return eh_prolog_route(c); });

    // x87 hyperbolic intrinsics (3)
    route("_CIcosh", 0, [](Cpu& c) -> uint32_t { return ci_unary(c, [](double v) { return std::cosh(v); }); });
    route("_CIsinh", 0, [](Cpu& c) -> uint32_t { return ci_unary(c, [](double v) { return std::sinh(v); }); });
    route("_CItanh", 0, [](Cpu& c) -> uint32_t { return ci_unary(c, [](double v) { return std::tanh(v); }); });

    // wide filesystem and spawning (20)
    route("_waccess", 2, [&g, st](Cpu& c) -> uint32_t { return waccess_route(g, *st, c); });
    route("_wchdir", 1, [&g, st](Cpu& c) -> uint32_t { return wchdir_route(g, *st, c); });
    route("_wchmod", 2, [&g, st](Cpu& c) -> uint32_t { return wchmod_route(g, *st, c); });
    route("_wcreat", 2, [&g, st](Cpu& c) -> uint32_t { return wopen_route(g, *st, c, true); });
    route("_wfindfirst", 2, [&g, st](Cpu& c) -> uint32_t { return wfindfirst_route(g, *st, c); });
    route("_wfindnext", 2, [&g, st](Cpu& c) -> uint32_t { return wfindnext_route(g, *st, c); });
    route("_wfreopen", 3, [&g, st](Cpu& c) -> uint32_t {
        std::string path, mode;
        std::u16string wide_mode;
        if (g.file_index(c.arg(2)) < 0) { e2::fail(g, *st, e2::kEbadf, 6u); return 0u; }
        if (!read_wpath(g, *st, c.arg(0), path)) return 0u;
        if (!c.arg(1) || read_wide(g.mem, c.arg(1), 32u, wide_mode) != e2::Text::ok || !narrow_of(wide_mode, mode)) {
            e2::fail(g, *st, e2::kEinval, 87u);
            return 0u;
        }
        if (mode.find_first_of("wa+") != std::string::npos && !e2::allowed(g, *st, "_wfreopen", path)) return 0u;
        e2::fail(g, *st, e2::kEnoent, 2u);  // no FILE layer: answers as fopen does
        return 0u;
    });
    route("_wfullpath", 3, [&g, st](Cpu& c) -> uint32_t { return wfullpath_route(g, *st, c); });
    route("_wmkdir", 1, [&g, st](Cpu& c) -> uint32_t { return wpath_route(g, *st, c, e2::PathOp::mkdir, "_wmkdir"); });
    route("_wopen", 3, [&g, st](Cpu& c) -> uint32_t { return wopen_route(g, *st, c, false); });
    route("_wputenv", 1, [&g, st](Cpu& c) -> uint32_t { return wputenv_route(g, *st, c); });
    route("_wremove", 1, [&g, st](Cpu& c) -> uint32_t { return wpath_route(g, *st, c, e2::PathOp::remove, "_wremove"); });
    route("_wrmdir", 1, [&g, st](Cpu& c) -> uint32_t { return wpath_route(g, *st, c, e2::PathOp::rmdir, "_wrmdir"); });
    refuse("_wspawnv", 3);
    refuse("_wspawnve", 4);
    refuse("_wspawnvp", 3);
    refuse("_wspawnvpe", 4);
    route("_wstat", 2, [&g, st](Cpu& c) -> uint32_t { return wstat_route(g, *st, c); });
    route("_wunlink", 1, [&g, st](Cpu& c) -> uint32_t { return wpath_route(g, *st, c, e2::PathOp::remove, "_wunlink"); });
    route("_wutime", 2, [&g, st](Cpu& c) -> uint32_t { return wutime_route(g, *st, c); });

    // locale, time, and string and CRT utilities (23)
    route("_Getdays", 0, [&g, st, local](Cpu&) -> uint32_t { return names_route(g, *st, local->days, true); });
    route("_Getmonths", 0, [&g, st, local](Cpu&) -> uint32_t { return names_route(g, *st, local->months, false); });
    route("_Gettnames", 0, [&g, st, local](Cpu&) -> uint32_t { return gettnames_route(g, *st, local->tnames); });
    route("_Strftime", 5, [&g, st](Cpu& c) -> uint32_t { return strftime_route(g, *st, c); });
    route("__crtCompareStringA", 7, [&g, st](Cpu& c) -> uint32_t { return crt_compare_route(g, *st, c); });
    route("__crtLCMapStringA", 8, [&g, st](Cpu& c) -> uint32_t { return crt_lcmap_route(g, *st, c); });
    route("_fpclass", 2, [](Cpu& c) -> uint32_t { return fpclass_of(e2::arg_double(c, 0)); });
    route("_kbhit", 0, [](Cpu&) -> uint32_t { return 0u; });  // no console input
    route("_mbsspn", 2, [&g, st](Cpu& c) -> uint32_t { return e2::set_route(g, *st, c, e2::SetOp::spn); });
    route("_open_osfhandle", 2, [&g, st](Cpu& c) -> uint32_t { return open_osfhandle_route(g, *st, c); });
    route("_pipe", 3, [&g, st](Cpu& c) -> uint32_t {
        if (!e2::writable(g.mem, c.arg(0), 8)) { e2::fail(g, *st, e2::kEinval, 87u); return e2::kFail; }
        e2::fail(g, *st, e2::kEacces, 5u);  // no anonymous pipes: they exist to feed spawned processes
        return e2::kFail;
    });
    route("asctime", 1, [&g, st](Cpu& c) -> uint32_t { return asctime_route(g, *st, c); });
    route("bsearch", 5, [&g, st](Cpu& c) -> uint32_t { return bsearch_route(g, *st, c); });
    route("fgetwc", 1, [&g, st](Cpu& c) -> uint32_t {
        if (g.file_index(c.arg(0)) != 0) e2::fail(g, *st, e2::kEbadf, 6u);
        return kWeof;
    });
    route("fputwc", 2, [&g, st](Cpu& c) -> uint32_t {
        const int index = g.file_index(c.arg(1));
        const uint32_t ch = c.arg(0) & 0xffffu;
        if (index < 1) { e2::fail(g, *st, e2::kEbadf, 6u); return kWeof; }
        if (ch > 0xffu) { e2::fail(g, *st, kEilseq); return kWeof; }
        g.emit(index, std::string(1, static_cast<char>(ch)));
        return ch;
    });
    route("perror", 1, [&g](Cpu& c) -> uint32_t { return perror_route(g, c); });
    route("rewind", 1, [&g, st](Cpu& c) -> uint32_t {
        if (g.file_index(c.arg(0)) < 0) e2::fail(g, *st, e2::kEbadf, 6u);
        return 0u;
    });
    route("wcscat", 2, [&g, st](Cpu& c) -> uint32_t { return wcscopy_route(g, *st, c, true); });
    route("wcschr", 2, [&g, st](Cpu& c) -> uint32_t { return wcschr_route(g, *st, c, false); });
    route("wcscmp", 2, [&g, st](Cpu& c) -> uint32_t { return wcscmp_route(g, *st, c); });
    route("wcscpy", 2, [&g, st](Cpu& c) -> uint32_t { return wcscopy_route(g, *st, c, false); });
    route("wcsrchr", 2, [&g, st](Cpu& c) -> uint32_t { return wcschr_route(g, *st, c, true); });
    route("wcstombs", 3, [&g, st](Cpu& c) -> uint32_t { return wcstombs_route(g, *st, c); });

    // data exports (2): memory is taken from the guest heap only when the name is free
    auto data_cell = [&g, &report, &bound](const char* name, uint32_t value) {
        if (bound(name)) { ++report.skipped; return; }
        const uint32_t slot = e2::alloc_zeroed(g, 4);
        if (slot == 0u) { ++report.skipped; return; }
        g.mem.w32(slot, value);
        g.reg.add_data(kDll, name, slot);
        ++report.added;
    };
    data_cell("_osver", 0x4A65u);  // HIWORD(GetVersion()) of the guest: build 19045, like _winmajor 10
    data_cell("_winmajor", 10u);
    return report;
}

// Later additions (mbstowcs, _stricoll), bound apart from register_routes() so its 55-name report stays as reviewed.
inline Report register_late_routes(Guest& g) {
    Report report;
    const std::shared_ptr<e2::State> st = e2::state_for(g);
    auto add = [&g, &report](const char* name, unsigned argc, std::function<uint32_t(Cpu&)> body) {
        const std::pair<std::string, std::string> key(kDll, Registry::key_sym(name));
        if (g.reg.map.count(key) != 0 || g.reg.data.count(key) != 0) { ++report.skipped; return; }
        g.reg.add(kDll, name, Conv::Cdecl, argc, std::move(body));
        ++report.added;
    };
    add("_stricoll", 2, [&g, st](Cpu& c) -> uint32_t { return e2::compare_nocase(g, *st, c.arg(0), c.arg(1), e2::kStringLimit); });
    add("mbstowcs", 3, [&g, st](Cpu& c) -> uint32_t { return mbstowcs_route(g, *st, c); });
    return report;
}

}  // namespace msvcrt_ext3

inline void register_msvcrt_ext3_routes(Guest& g) {
    static_cast<void>(msvcrt_ext3::register_routes(g));
    static_cast<void>(msvcrt_ext3::register_late_routes(g));
}

}  // namespace x86

#ifdef X86_DELAY_EXT4_INCLUDE
#undef X86_DELAY_EXT4_INCLUDE
#include "x86_msvcrt_ext4.h"
#endif
