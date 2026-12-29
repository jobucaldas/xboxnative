// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for the synchronous OVERLAPPED paths of kernel32 ReadFile and WriteFile, the shlwapi
// PathFindNextComponent pair, msvcrt _filelength and _filelengthi64 on descriptors the CRT layer owns, and the gdi32
// CreateHalftonePalette route. File routes run against an in-memory host, so host errors and file sizes can be forced.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "../host/x86/x86_msvcrt_ext2.h"
#include "../host/x86/x86_wave6_routes.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

constexpr uint32_t kStack = 0x2f000;
constexpr uint32_t kStr = 0x20000, kPath = 0x20100, kBuf = 0x20200, kOut = 0x20400, kOv = 0x20500, kErrno = 0x20600;
constexpr uint32_t kRo = 0x40000, kBig = 0x1000000, kBigSize = 0x1100000;
constexpr uint32_t kUnmapped = 0x40000000u, kSentinel = 0xdeadbeefu;
constexpr uint32_t kFail = 0xFFFFFFFFu, kWaitTimeout = 258u, kStatusPending = 0x103u, kStatusEof = 0xC0000011u;
constexpr uint32_t kErrAccessDenied = 5u, kErrInvalidHandle = 6u, kErrEbadf = 9u, kErrNotEnoughMemory = 8u;
constexpr uint32_t kErrInvalidParameter = 87u, kErrHandleEof = 38u, kErrEinval = 22u, kErrIoIncomplete = 996u;
const char* const kKernel = "kernel32.dll", *const kGdi = "gdi32.dll", *const kShlwapi = "shlwapi.dll", *const kMsvcrt = "msvcrt.dll";

// An in-memory host. Files are copied into a native handle when opened; a size can be forced past 4 GiB.
struct NativeFile {
    std::string data;
    size_t pos = 0;
    bool writable = false, has_size = false, overlapped = false;
    uint64_t size = 0;
    int reads_left = -1, writes_left = -1;  // host calls that still succeed, -1 for no limit
};

struct FakeHost {
    std::map<std::string, std::string> files;
    std::map<uint64_t, NativeFile> handles;
    uint64_t next = 0x100;
    uint32_t last_create_flags = 0;  // dwFlagsAndAttributes of the last create the host saw

    void call(Host::FileCall& q) {
        using K = Host::FileCall::Kind;
        q.succeeded = false;
        q.error = 0;
        if (q.kind == K::CreateA || q.kind == K::CreateW) {
            std::string name = q.path_a;
            if (q.kind == K::CreateW) { name.clear(); for (char16_t ch : q.path_w) name.push_back(static_cast<char>(ch)); }
            const auto found = files.find(name);
            if (found == files.end()) { q.error = 2; return; }
            NativeFile f;
            f.data = found->second;
            f.writable = (q.args[0] & 0x40000000u) != 0;
            f.overlapped = (q.args[3] & 0x40000000u) != 0;  // FILE_FLAG_OVERLAPPED: synchronous Read and Write fail
            last_create_flags = q.args[3];
            q.value = next;
            handles[next++] = std::move(f);
            q.succeeded = true;
            return;
        }
        const auto it = handles.find(q.handle);
        if (it == handles.end()) { q.error = 6; return; }
        NativeFile& f = it->second;
        switch (q.kind) {
        case K::Read: {
            if (f.overlapped) { q.error = 87; return; }  // ERROR_INVALID_PARAMETER, as Windows does
            if (f.reads_left == 0) { q.error = 23; return; }  // a host read failure
            if (f.reads_left > 0) --f.reads_left;
            const size_t from = std::min(f.pos, f.data.size());
            const size_t got = std::min<size_t>(f.data.size() - from, q.args[0]);
            q.data.assign(f.data.begin() + static_cast<std::ptrdiff_t>(from), f.data.begin() + static_cast<std::ptrdiff_t>(from + got));
            q.args[1] = static_cast<uint32_t>(got);
            f.pos = from + got;
            q.succeeded = true;
            return;
        }
        case K::Write:
            if (f.overlapped) { q.error = 87; return; }  // ERROR_INVALID_PARAMETER, as Windows does
            if (!f.writable) { q.error = 5; return; }
            if (f.writes_left == 0) { q.error = 23; return; }  // a host write failure
            if (f.writes_left > 0) --f.writes_left;
            if (f.data.size() < f.pos + q.data.size()) f.data.resize(f.pos + q.data.size(), '\0');
            if (!q.data.empty()) std::memcpy(&f.data[f.pos], q.data.data(), q.data.size());
            f.pos += q.data.size();
            q.args[0] = static_cast<uint32_t>(q.data.size());
            q.succeeded = true;
            return;
        case K::SeekEx: {
            const int64_t base = q.method == 0 ? 0 : q.method == 1 ? static_cast<int64_t>(f.pos) : static_cast<int64_t>(f.data.size());
            const int64_t at = base + q.distance;
            if (at < 0) { q.error = 131; return; }
            f.pos = static_cast<size_t>(at);
            q.position = at;
            q.succeeded = true;
            return;
        }
        case K::Size: {
            const uint64_t size = f.has_size ? f.size : static_cast<uint64_t>(f.data.size());
            q.value = size & 0xffffffffu;
            q.args[1] = static_cast<uint32_t>(size >> 32);
            q.succeeded = true;
            return;
        }
        case K::Close:
            if (handles.erase(q.handle) != 0) q.succeeded = true; else q.error = 6;
            return;
        default:
            q.error = 120;
            return;
        }
    }
};

struct Rig {
    Memory mem;
    ThunkTable table;
    Host host;
    Registry reg;
    FakeHost fake;
    std::unique_ptr<Guest> guest;
    std::unique_ptr<Cpu> cpu;
    Rig() {
        mem.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X);
        mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
        mem.map(kRo, 0x1000, PROT_R);
        mem.map(kBig, kBigSize, PROT_R | PROT_W);
        guest = std::make_unique<Guest>(mem, host, reg);
        guest->cur_teb = 0x1000;
        cpu = std::make_unique<Cpu>(mem, table);
        cpu->reg[ESP] = kStack;
        cpu->fs_base = 0x1000;
        host.file_call = [this](Host::FileCall& q) { fake.call(q); };
        guest->register_all();
        register_wave6_routes(*guest);
        guest->errno_ptr = kErrno;
        mem.w32(kErrno, 0u);
    }
};

struct Outcome { uint32_t ret; uint32_t err; };

static bool is(const Outcome& o, uint32_t ret, uint32_t err) { return o.ret == ret && o.err == err; }

// Calls dll!name with `args` pushed as a frame, the way the guest pushes them.
static Outcome invoke(Rig& r, const char* dll, const char* name, std::initializer_list<uint32_t> args) {
    auto it = r.reg.map.find({std::string(dll), Registry::key_sym(name)});
    CHECK(it != r.reg.map.end());
    if (it == r.reg.map.end()) return Outcome{0u, 0u};
    CHECK(args.size() == it->second.argc);
    const uint32_t esp = r.cpu->reg[ESP];
    uint32_t index = 0;
    for (uint32_t v : args) r.mem.w32(esp + 4 + 4 * index++, v);
    r.mem.w32(esp + 4 + 4 * it->second.argc, kSentinel);
    r.mem.w32(r.cpu->fs_base + 0x34, 0u);
    const uint32_t ret = it->second.fn(*r.cpu);
    CHECK(r.mem.r32(esp + 4 + 4 * it->second.argc) == kSentinel);
    return Outcome{ret, r.mem.r32(r.cpu->fs_base + 0x34)};
}

static void put_a(Rig& r, uint32_t at, const char* text) {
    size_t i = 0;
    for (; text[i] != '\0'; ++i) r.mem.w8(at + uint32_t(i), uint8_t(text[i]));
    r.mem.w8(at + uint32_t(i), 0u);
}

static void put_w(Rig& r, uint32_t at, const char16_t* text) {
    size_t i = 0;
    for (; text[i] != u'\0'; ++i) r.mem.w(at + uint32_t(2 * i), text[i], 2);
    r.mem.w(at + uint32_t(2 * i), 0u, 2);
}

static std::string bytes_of(Rig& r, uint32_t at, uint32_t n) {
    const auto v = r.mem.read_bytes(at, n);
    return std::string(v.begin(), v.end());
}

// A synchronous OVERLAPPED request at `ov`: Internal is STATUS_PENDING, the offset is set, and hEvent is `event`.
static void set_ov(Rig& r, uint32_t ov, uint64_t offset, uint32_t event) {
    r.mem.w32(ov, kStatusPending);
    r.mem.w32(ov + 4, 0u);
    r.mem.w32(ov + 8, static_cast<uint32_t>(offset));
    r.mem.w32(ov + 12, static_cast<uint32_t>(offset >> 32));
    r.mem.w32(ov + 16, event);
}

// Opens a file of the fake host and returns its native handle.
static uint64_t native_open(Rig& r, const char* path, bool writable) {
    Host::FileCall q{Host::FileCall::Kind::CreateA};
    q.path_a = path;
    q.args[0] = writable ? 0x40000000u : 0x80000000u;
    r.host.file_call(q);
    return q.value;
}

// ReadFile and WriteFile with OVERLAPPED: offsets, NULL out, events, end of file, bad pointers and handles.
static void test_overlapped_io() {
    Rig r;
    r.fake.files["r.txt"] = "hello world";
    r.fake.files["w.txt"] = "hello world";
    r.fake.files["ro.txt"] = "locked";
    const uint32_t h = r.guest->add_file_handle(native_open(r, "r.txt", false), false);
    const uint32_t ev = invoke(r, kKernel, "CreateEventW", {0u, 1u, 0u, 0u}).ret;  // manual reset, not signaled
    CHECK(ev != 0u);

    // A read at offset 6 fills the buffer from there and completes the request.
    r.mem.w32(kOut, 0xffffffffu);
    set_ov(r, kOv, 6, 0u);
    Outcome o = invoke(r, kKernel, "ReadFile", {h, kBuf, 5u, kOut, kOv});
    CHECK(is(o, 1u, 0u));
    CHECK(bytes_of(r, kBuf, 5u) == "world");
    CHECK(r.mem.r32(kOut) == 5u);
    CHECK(r.mem.r32(kOv) == 0u && r.mem.r32(kOv + 4) == 5u);
    const Outcome got = invoke(r, kKernel, "GetOverlappedResult", {h, kOv, kOut, 0u});
    CHECK(is(got, 1u, 0u) && r.mem.r32(kOut) == 5u);

    // The high dword of the offset counts: offset 2^32 + 2 is past the end of an 11-byte file.
    set_ov(r, kOv, (uint64_t(1) << 32) | 2u, 0u);
    CHECK(is(invoke(r, kKernel, "ReadFile", {h, kBuf, 3u, kOut, kOv}), 0u, kErrHandleEof));

    // A NULL out is allowed with an OVERLAPPED structure; the count is still in InternalHigh.
    set_ov(r, kOv, 0, 0u);
    o = invoke(r, kKernel, "ReadFile", {h, kBuf, 4u, 0u, kOv});
    CHECK(is(o, 1u, 0u) && bytes_of(r, kBuf, 4u) == "hell" && r.mem.r32(kOv + 4) == 4u);

    // A zero-byte read succeeds at any offset and is not end of file.
    set_ov(r, kOv, 3, 0u);
    r.mem.w32(kOut, 0xffffffffu);
    CHECK(is(invoke(r, kKernel, "ReadFile", {h, kBuf, 0u, kOut, kOv}), 1u, 0u) && r.mem.r32(kOut) == 0u);

    // A read that ends at the end of the file returns the bytes that exist.
    set_ov(r, kOv, 9, 0u);
    o = invoke(r, kKernel, "ReadFile", {h, kBuf, 8u, kOut, kOv});
    CHECK(is(o, 1u, 0u) && r.mem.r32(kOut) == 2u && bytes_of(r, kBuf, 2u) == "ld" && r.mem.r32(kOv + 4) == 2u);

    // ev is the first event, so its handle is odd (the host mints from serial 1). ev | 1 is the same value and matches
    // exactly, so this block does not reach the flag-cleared fallback. The even handle below does.
    CHECK(invoke(r, kKernel, "WaitForSingleObject", {ev, 0u}).ret == kWaitTimeout);
    set_ov(r, kOv, 0, ev);
    CHECK(is(invoke(r, kKernel, "ReadFile", {h, kBuf, 2u, kOut, kOv}), 1u, 0u));
    CHECK(invoke(r, kKernel, "WaitForSingleObject", {ev, 0u}).ret == 0u);
    CHECK(invoke(r, kKernel, "ResetEvent", {ev}).ret == 1u);
    set_ov(r, kOv, 0, ev | 1u);
    CHECK(is(invoke(r, kKernel, "ReadFile", {h, kBuf, 2u, kOut, kOv}), 1u, 0u));
    CHECK(invoke(r, kKernel, "WaitForSingleObject", {ev, 0u}).ret == 0u);

    // ev2 is an even handle, checked explicitly. ev2 | 1 is not tracked, so the flag-cleared value signals ev2.
    uint32_t ev2 = 0;
    for (int i = 0; i < 4 && (ev2 == 0u || (ev2 & 1u) != 0u); ++i) ev2 = invoke(r, kKernel, "CreateEventW", {0u, 1u, 0u, 0u}).ret;
    CHECK(ev2 != 0u && (ev2 & 1u) == 0u);
    CHECK(invoke(r, kKernel, "ResetEvent", {ev2}).ret == 1u);
    CHECK(invoke(r, kKernel, "WaitForSingleObject", {ev2, 0u}).ret == kWaitTimeout);
    set_ov(r, kOv, 0, ev2 | 1u);
    CHECK(is(invoke(r, kKernel, "ReadFile", {h, kBuf, 2u, kOut, kOv}), 1u, 0u));
    CHECK(invoke(r, kKernel, "WaitForSingleObject", {ev2, 0u}).ret == 0u);

    // Reading at the end of the file: STATUS_END_OF_FILE, ERROR_HANDLE_EOF, the event signaled, and
    // GetOverlappedResult reports the same failure.
    CHECK(invoke(r, kKernel, "ResetEvent", {ev}).ret == 1u);
    set_ov(r, kOv, 11, ev);
    r.mem.w32(kOut, 0xffffffffu);
    o = invoke(r, kKernel, "ReadFile", {h, kBuf, 4u, kOut, kOv});
    CHECK(is(o, 0u, kErrHandleEof));
    CHECK(r.mem.r32(kOv) == kStatusEof && r.mem.r32(kOv + 4) == 0u && r.mem.r32(kOut) == 0u);
    CHECK(invoke(r, kKernel, "WaitForSingleObject", {ev, 0u}).ret == 0u);
    CHECK(is(invoke(r, kKernel, "GetOverlappedResult", {h, kOv, kOut, 0u}), 0u, kErrHandleEof));

    // Bad pointers fail with ERROR_INVALID_PARAMETER before any read: unmapped, read-only, and a buffer that
    // wraps past 4 GiB. A missing out with no OVERLAPPED is refused as before.
    set_ov(r, kOv, 0, 0u);
    CHECK(is(invoke(r, kKernel, "ReadFile", {h, kBuf, 4u, kOut, kUnmapped}), 0u, kErrInvalidParameter));
    CHECK(is(invoke(r, kKernel, "ReadFile", {h, kBuf, 4u, kOut, kRo}), 0u, kErrInvalidParameter));
    CHECK(is(invoke(r, kKernel, "ReadFile", {h, kUnmapped, 4u, kOut, kOv}), 0u, kErrInvalidParameter));
    CHECK(is(invoke(r, kKernel, "ReadFile", {h, 0xfffffff0u, 0x20u, kOut, kOv}), 0u, kErrInvalidParameter));
    CHECK(is(invoke(r, kKernel, "ReadFile", {h, kBuf, 4u, kUnmapped, 0u}), 0u, kErrInvalidParameter));
    CHECK(is(invoke(r, kKernel, "ReadFile", {h, kBuf, 4u, 0u, 0u}), 0u, kErrInvalidParameter));
    CHECK(is(invoke(r, kKernel, "ReadFile", {0x12345u, kBuf, 4u, kOut, kOv}), 0u, kErrInvalidHandle));

    // A file larger than the 16 MiB chunk is read whole, in order, into a buffer of its own size.
    std::string big(kBigSize, '\0');
    for (size_t i = 0; i < big.size(); ++i) big[i] = static_cast<char>(i * 7u + 3u);
    r.fake.files["big.bin"] = big;
    const uint32_t hb = r.guest->add_file_handle(native_open(r, "big.bin", false), false);
    set_ov(r, kOv, 0, 0u);
    o = invoke(r, kKernel, "ReadFile", {hb, kBig, kBigSize, kOut, kOv});
    CHECK(is(o, 1u, 0u) && r.mem.r32(kOut) == kBigSize);
    CHECK(bytes_of(r, kBig, kBigSize) == big);

    // WriteFile: the write lands at the offset; NULL out, zero-byte writes and read-only handles are covered too.
    const uint64_t nw = native_open(r, "w.txt", true);
    const uint32_t hw = r.guest->add_file_handle(nw, true);
    const uint64_t nr = native_open(r, "ro.txt", false);
    const uint32_t hr = r.guest->add_file_handle(nr, false);
    put_a(r, kBuf, "XYZ");
    set_ov(r, kOv, 4, 0u);
    r.mem.w32(kOut, 0xffffffffu);
    CHECK(is(invoke(r, kKernel, "WriteFile", {hw, kBuf, 3u, kOut, kOv}), 1u, 0u));
    CHECK(r.mem.r32(kOut) == 3u && r.mem.r32(kOv + 4) == 3u);
    CHECK(r.fake.handles[nw].data == "hellXYZorld");

    set_ov(r, kOv, 0, 0u);
    CHECK(is(invoke(r, kKernel, "WriteFile", {hw, kBuf, 2u, 0u, kOv}), 1u, 0u));
    CHECK(r.mem.r32(kOv + 4) == 2u);
    CHECK(r.fake.handles[nw].data == "XYllXYZorld");

    set_ov(r, kOv, 0, 0u);
    r.mem.w32(kOut, 0xffffffffu);
    CHECK(is(invoke(r, kKernel, "WriteFile", {hw, kBuf, 0u, kOut, kOv}), 1u, 0u) && r.mem.r32(kOut) == 0u);

    // A read-only handle refuses every write, the zero-byte one included, with ERROR_ACCESS_DENIED.
    set_ov(r, kOv, 0, 0u);
    CHECK(is(invoke(r, kKernel, "WriteFile", {hr, kBuf, 0u, kOut, kOv}), 0u, 5u));
    CHECK(is(invoke(r, kKernel, "WriteFile", {hr, kBuf, 3u, kOut, kOv}), 0u, kErrAccessDenied));
    CHECK(r.fake.handles[nr].data == "locked");

    CHECK(is(invoke(r, kKernel, "WriteFile", {0x12345u, kBuf, 3u, kOut, kOv}), 0u, kErrInvalidHandle));
    CHECK(is(invoke(r, kKernel, "WriteFile", {hw, kBuf, 3u, kOut, kUnmapped}), 0u, kErrInvalidParameter));
    CHECK(is(invoke(r, kKernel, "WriteFile", {hw, kUnmapped, 3u, kOut, kOv}), 0u, kErrInvalidParameter));
    CHECK(is(invoke(r, kKernel, "WriteFile", {hw, kBuf, 3u, kOut, kRo}), 0u, kErrInvalidParameter));  // read-only page

    // Events are signaled by a write: the odd first event with bit 0 set, then the even one through the fallback.
    CHECK(invoke(r, kKernel, "ResetEvent", {ev}).ret == 1u);
    set_ov(r, kOv, 0, ev | 1u);
    CHECK(is(invoke(r, kKernel, "WriteFile", {hw, kBuf, 1u, kOut, kOv}), 1u, 0u));
    CHECK(invoke(r, kKernel, "WaitForSingleObject", {ev, 0u}).ret == 0u);
    CHECK(invoke(r, kKernel, "ResetEvent", {ev2}).ret == 1u);
    set_ov(r, kOv, 0, ev2 | 1u);
    CHECK(is(invoke(r, kKernel, "WriteFile", {hw, kBuf, 1u, kOut, kOv}), 1u, 0u));
    CHECK(invoke(r, kKernel, "WaitForSingleObject", {ev2, 0u}).ret == 0u);

    // Without OVERLAPPED a write still returns the count, and out may be NULL.
    CHECK(is(invoke(r, kKernel, "WriteFile", {hw, kBuf, 2u, kOut, 0u}), 1u, 0u) && r.mem.r32(kOut) == 2u);
    CHECK(is(invoke(r, kKernel, "WriteFile", {hw, kBuf, 2u, 0u, 0u}), 1u, 0u));
}

static uint32_t next_a(Rig& r, const char* text) {
    put_a(r, kStr, text);
    return invoke(r, kShlwapi, "PathFindNextComponentA", {kStr}).ret;
}

static uint32_t next_w(Rig& r, const char16_t* text) {
    put_w(r, kStr, text);
    return invoke(r, kShlwapi, "PathFindNextComponentW", {kStr}).ret;
}

// PathFindNextComponent matches Wine 10.0: NULL for NULL or empty input, the component after the first backslash
// (passing one more backslash after it), and the terminating NUL when there is no backslash.
static void test_path_components() {
    Rig r;
    CHECK(invoke(r, kShlwapi, "PathFindNextComponentA", {0u}).ret == 0u);
    CHECK(invoke(r, kShlwapi, "PathFindNextComponentW", {0u}).ret == 0u);
    CHECK(next_a(r, "") == 0u);
    CHECK(next_w(r, u"") == 0u);
    CHECK(next_a(r, "abc") == kStr + 3);
    CHECK(next_w(r, u"abc") == kStr + 6);
    CHECK(next_a(r, "C:\\dir\\file") == kStr + 3);      // "dir\\file"
    CHECK(next_w(r, u"C:\\dir\\file") == kStr + 6);
    CHECK(next_a(r, "\\\\server\\share") == kStr + 2);  // UNC: both leading backslashes are passed, "server\\share"
    CHECK(next_w(r, u"\\\\server\\share") == kStr + 4);
    CHECK(next_a(r, "dir\\") == kStr + 4);              // trailing backslash: the NUL
    CHECK(next_w(r, u"dir\\") == kStr + 8);
    CHECK(next_a(r, "\\") == kStr + 1);
    CHECK(next_a(r, "a\\\\b") == kStr + 3);             // two separators: one more is passed
    CHECK(next_w(r, u"a\\\\b") == kStr + 6);
}

// _filelength and _filelengthi64 on a descriptor from _open, on descriptors the CRT layer does not own, and on a size
// past INT_MAX and a host error.
static void test_filelength() {
    Rig r;
    r.fake.files["len.bin"] = "hello world";
    put_a(r, kPath, "len.bin");
    const uint32_t fd = invoke(r, kMsvcrt, "_open", {kPath, 0u, 0u}).ret;  // _O_RDONLY
    CHECK(fd >= 3u && fd != kFail);
    const uint64_t native = r.fake.next - 1;  // the handle _open just opened
    CHECK(invoke(r, kMsvcrt, "_filelength", {fd}).ret == 11u);
    const Outcome li = invoke(r, kMsvcrt, "_filelengthi64", {fd});
    CHECK(li.ret == 11u && r.cpu->reg[EDX] == 0u);

    r.mem.w32(kErrno, 0u);
    CHECK(invoke(r, kMsvcrt, "_filelength", {99u}).ret == kFail);
    CHECK(r.mem.r32(kErrno) == kErrEbadf);
    r.mem.w32(kErrno, 0u);
    CHECK(invoke(r, kMsvcrt, "_filelength", {1u}).ret == kFail);  // stdout is not a descriptor this table owns
    CHECK(r.mem.r32(kErrno) == kErrEbadf);
    r.mem.w32(kErrno, 0u);
    CHECK(invoke(r, kMsvcrt, "_filelength", {0xffffffffu}).ret == kFail);
    CHECK(r.mem.r32(kErrno) == kErrEbadf);
    const Outcome bad = invoke(r, kMsvcrt, "_filelengthi64", {99u});
    CHECK(bad.ret == kFail && r.cpu->reg[EDX] == kFail && r.mem.r32(kErrno) == kErrEbadf);

    // Past INT_MAX: _filelength answers -1 with EINVAL, and _filelengthi64 carries the whole value in EDX:EAX.
    r.fake.handles[native].has_size = true;
    r.fake.handles[native].size = 0x100000001ull;
    r.mem.w32(kErrno, 0u);
    CHECK(invoke(r, kMsvcrt, "_filelength", {fd}).ret == kFail);
    CHECK(r.mem.r32(kErrno) == kErrEinval);
    const Outcome huge = invoke(r, kMsvcrt, "_filelengthi64", {fd});
    CHECK(huge.ret == 1u && r.cpu->reg[EDX] == 1u);

    // A host error on the size call fails the route with the host's error mapped to errno.
    r.fake.handles.erase(native);
    r.mem.w32(kErrno, 0u);
    CHECK(invoke(r, kMsvcrt, "_filelength", {fd}).ret == kFail);
    CHECK(r.mem.r32(kErrno) == kErrEbadf);
}

// CreateHalftonePalette works with or without a DC, and its palette routes behave like a CreatePalette one.
static void test_halftone_palette() {
    Rig r;
    r.guest->gdi_dcs[0x7000u];  // a DC the guest has open
    const uint32_t pal = invoke(r, kGdi, "CreateHalftonePalette", {0u}).ret;
    CHECK(pal != 0u);
    const uint32_t other = invoke(r, kGdi, "CreateHalftonePalette", {0x7000u}).ret;
    CHECK(other != 0u && other != pal);
    CHECK(invoke(r, kGdi, "SelectPalette", {0x7000u, pal, 0u}).ret == 0u);
    CHECK(invoke(r, kGdi, "SelectPalette", {0x7000u, other, 0u}).ret == pal);
    CHECK(invoke(r, kGdi, "RealizePalette", {0x7000u}).ret == 0u);
    CHECK(invoke(r, kGdi, "SelectPalette", {0x7001u, pal, 0u}).err == kErrInvalidHandle);
    r.mem.w32(kBuf, 0x00ABCDEFu);
    CHECK(invoke(r, kGdi, "SetPaletteEntries", {pal, 255u, 1u, kBuf}).ret == 1u);
    CHECK(invoke(r, kGdi, "SetPaletteEntries", {pal, 256u, 1u, kBuf}).err == kErrInvalidParameter);
    CHECK(invoke(r, kGdi, "UnrealizeObject", {pal}).ret == 1u);

    // The palette table holds kMaxPalettes entries; one more create fails with ERROR_NOT_ENOUGH_MEMORY.
    for (uint32_t i = 2; i < 4096u; ++i) CHECK(invoke(r, kGdi, "CreateHalftonePalette", {0u}).ret != 0u);
    const Outcome full = invoke(r, kGdi, "CreateHalftonePalette", {0u});
    CHECK(is(full, 0u, kErrNotEnoughMemory));
}

static uint32_t new_event(Rig& r) { return invoke(r, kKernel, "CreateEventW", {0u, 1u, 0u, 0u}).ret; }

// After a failed transfer the request is complete: Internal is STATUS_UNSUCCESSFUL, not STATUS_PENDING, InternalHigh holds
// the bytes that did transfer, the event is signaled, and GetOverlappedResult fails with a status other than
// ERROR_IO_INCOMPLETE.
static void expect_failed_request(Rig& r, uint32_t h, uint32_t ev, uint32_t done) {
    CHECK(r.mem.r32(kOv) == 0xC0000001u && r.mem.r32(kOv) != kStatusPending);
    CHECK(r.mem.r32(kOv + 4) == done);
    CHECK(invoke(r, kKernel, "WaitForSingleObject", {ev, 0u}).ret == 0u);
    const Outcome gor = invoke(r, kKernel, "GetOverlappedResult", {h, kOv, kOut, 0u});
    CHECK(gor.ret == 0u && gor.err != kErrIoIncomplete);
}

static void test_overlapped_errors() {
    Rig r;
    r.fake.files["e.txt"] = "hello world";
    r.fake.files["we.txt"] = "hello world";
    r.fake.files["big.bin"] = std::string(kBigSize, 'b');
    r.fake.files["bigw.bin"] = "";
    const uint64_t ne = native_open(r, "e.txt", false);
    const uint32_t h = r.guest->add_file_handle(ne, false);
    const uint64_t nwe = native_open(r, "we.txt", true);
    const uint32_t hwe = r.guest->add_file_handle(nwe, true);
    const uint64_t nb = native_open(r, "big.bin", false);
    const uint32_t hb = r.guest->add_file_handle(nb, false);
    const uint64_t nbw = native_open(r, "bigw.bin", true);
    const uint32_t hbw = r.guest->add_file_handle(nbw, true);

    // The host read fails on its first call: nothing transferred.
    const uint32_t ev1 = new_event(r);
    r.fake.handles.erase(ne);
    r.mem.w32(kOut, 0xffffffffu);
    set_ov(r, kOv, 0, ev1);
    CHECK(is(invoke(r, kKernel, "ReadFile", {h, kBuf, 4u, kOut, kOv}), 0u, kErrInvalidHandle));
    CHECK(r.mem.r32(kOut) == 0u);
    expect_failed_request(r, h, ev1, 0u);

    // The host read fails on the second 16 MiB chunk: the first chunk is counted in InternalHigh.
    const uint32_t ev2 = new_event(r);
    r.fake.handles[nb].reads_left = 1;
    r.mem.w32(kOut, 0xffffffffu);
    set_ov(r, kOv, 0, ev2);
    CHECK(is(invoke(r, kKernel, "ReadFile", {hb, kBig, kBigSize, kOut, kOv}), 0u, 23u));
    CHECK(r.mem.r32(kOut) == 0x1000000u);
    expect_failed_request(r, hb, ev2, 0x1000000u);

    // The host write fails on its first call: nothing transferred.
    const uint32_t ev3 = new_event(r);
    r.fake.handles.erase(nwe);
    r.mem.w32(kOut, 0xffffffffu);
    set_ov(r, kOv, 0, ev3);
    CHECK(is(invoke(r, kKernel, "WriteFile", {hwe, kBuf, 3u, kOut, kOv}), 0u, kErrInvalidHandle));
    CHECK(r.mem.r32(kOut) == 0u);
    expect_failed_request(r, hwe, ev3, 0u);

    // The host write fails on the second 16 MiB chunk: the first chunk is counted in InternalHigh.
    const uint32_t ev4 = new_event(r);
    r.fake.handles[nbw].writes_left = 1;
    r.mem.w32(kOut, 0xffffffffu);
    set_ov(r, kOv, 0, ev4);
    CHECK(is(invoke(r, kKernel, "WriteFile", {hbw, kBig, kBigSize, kOut, kOv}), 0u, 23u));
    CHECK(r.mem.r32(kOut) == 0x1000000u && r.fake.handles[nbw].data.size() == 0x1000000u);
    expect_failed_request(r, hbw, ev4, 0x1000000u);
}

// A guest CreateFileA or CreateFileW with 0x60000080 (FILE_FLAG_OVERLAPPED | FILE_FLAG_NO_BUFFERING | FILE_ATTRIBUTE_NORMAL)
// reaches the host as 0x80, and the handle serves ReadFile, WriteFile, ReadFileEx and WriteFileEx.
static void check_flagged_handle(Rig& r, uint32_t h) {
    CHECK(h != 0xffffffffu);
    CHECK(r.fake.last_create_flags == 0x80u);
    put_a(r, kBuf, "XYZ");
    r.mem.w32(kOut, 0xffffffffu);
    CHECK(is(invoke(r, kKernel, "ReadFile", {h, kBuf, 5u, kOut, 0u}), 1u, 0u) && r.mem.r32(kOut) == 5u);
    CHECK(is(invoke(r, kKernel, "WriteFile", {h, kBuf, 3u, kOut, 0u}), 1u, 0u) && r.mem.r32(kOut) == 3u);
    set_ov(r, kOv, 0, 0u);
    CHECK(is(invoke(r, kKernel, "ReadFileEx", {h, kBuf, 2u, kOv, 0u}), 1u, 0u) && bytes_of(r, kBuf, 2u) == "he");
    set_ov(r, kOv, 0, 0u);
    CHECK(is(invoke(r, kKernel, "WriteFileEx", {h, kBuf, 2u, kOv, 0u}), 1u, 0u));
}

static void test_overlapped_flag_masked() {
    Rig r;
    r.host.destructive_file_guard = [](const char*, const std::u16string&) { return true; };  // write access needs a policy
    r.fake.files["fa.txt"] = "hello world";
    r.fake.files["fw.txt"] = "hello world";
    put_a(r, kPath, "fa.txt");
    check_flagged_handle(r, invoke(r, kKernel, "CreateFileA", {kPath, 0xC0000000u, 3u, 0u, 3u, 0x60000080u, 0u}).ret);
    put_w(r, kStr, u"fw.txt");
    check_flagged_handle(r, invoke(r, kKernel, "CreateFileW", {kStr, 0xC0000000u, 3u, 0u, 3u, 0x60000080u, 0u}).ret);

    // The mock refuses synchronous Read and Write on a handle the host opened with FILE_FLAG_OVERLAPPED.
    Host::FileCall opened{Host::FileCall::Kind::CreateA};
    opened.path_a = "fa.txt";
    opened.args[0] = 0xC0000000u;
    opened.args[3] = 0x40000080u;
    r.host.file_call(opened);
    Host::FileCall read{Host::FileCall::Kind::Read};
    read.handle = opened.value;
    read.args[0] = 4u;
    r.host.file_call(read);
    CHECK(!read.succeeded && read.error == kErrInvalidParameter);
    Host::FileCall write{Host::FileCall::Kind::Write};
    write.handle = opened.value;
    write.data = std::vector<uint8_t>{'a'};
    r.host.file_call(write);
    CHECK(!write.succeeded && write.error == kErrInvalidParameter);
}

int main() {
    test_overlapped_io();
    test_overlapped_errors();
    test_overlapped_flag_masked();
    test_path_components();
    test_filelength();
    test_halftone_palette();
    std::printf("x86-overlapped-routes: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
