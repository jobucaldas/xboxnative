// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for x86_msvcrt_ext4.h (50 msvcrt.dll exports): checks that none of the 50 exports collide
// with Guest::register_all(), checks calling convention and argument count, checks idempotency and pre-bound skip
// behavior, and drives every route through its guest-memory, security guard, varargs, and edge-case contracts.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include "../host/x86/x86_msvcrt_ext4.h"
using namespace x86;
namespace ext4 = x86::msvcrt_ext4;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)
#define NEAR(a, b) CHECK(near_value((a), (b)))

static bool near_value(double a, double b) {
    if (std::isnan(a) || std::isnan(b)) return std::isnan(a) && std::isnan(b);
    if (std::isinf(a) || std::isinf(b)) return a == b;
    return std::fabs(a - b) <= 1e-12 * std::max(1.0, std::fabs(b));
}

struct Expected { const char* name; unsigned argc; };
static const Expected expected_routes[] = {
    {"??_U@YAPAXI@Z", 1}, {"??_V@YAXPAX@Z", 1}, {"__unDName", 6}, {"_chmod", 2}, {"_dup", 1},
    {"_ftol2", 0}, {"_ftol2_sse", 0}, {"_gmtime64", 1}, {"_ismbblead", 1}, {"_localtime64", 1},
    {"_mbscmp", 2}, {"_mbstrlen", 1}, {"_memicmp", 3}, {"_mktime64", 1}, {"_putws", 1},
    {"_snwprintf_s", 4}, {"_stat64", 2}, {"_time64", 1}, {"_wcsdup", 1}, {"_wcsicmp", 2},
    {"_wcsnicmp", 3}, {"_wgetcwd", 2}, {"_wgetenv", 1}, {"_wmakepath_s", 6}, {"_wrename", 2},
    {"_wsopen", 4}, {"_wsplitpath_s", 9}, {"_wstat64", 2}, {"clearerr", 1}, {"fputws", 2},
    {"fscanf", 2}, {"fwprintf", 2}, {"getwchar", 0}, {"memcpy_s", 4}, {"sprintf_s", 3},
    {"strcat_s", 3}, {"strcpy_s", 3}, {"strncpy_s", 4}, {"swprintf_s", 3}, {"system", 1},
    {"tanh", 2}, {"tmpfile", 0}, {"tmpnam", 1}, {"vsprintf_s", 4}, {"wcscat_s", 3},
    {"wcscpy_s", 3}, {"wcsncat_s", 4}, {"wcsncmp", 3}, {"wcsncpy_s", 4}, {"wcstol", 3},
};

constexpr uint32_t kStack = 0x30800u;
constexpr uint32_t kA = 0x10000u, kB = 0x10800u, kC = 0x11000u, kD = 0x11800u, kE = 0x11c00u;
constexpr uint32_t kOut = 0x12000u, kOut2 = 0x15000u, kTm = 0x18000u, kStat = 0x18200u, kVa = 0x18800u;
constexpr uint32_t kCode = 0x20000u, kRo = 0x40000u;
constexpr uint32_t kEnd = 0x31000u;
constexpr uint32_t kUnmapped = 0x70000000u;

constexpr uint32_t kEnoent = 2u, kEbadf = 9u, kEnomem = 12u, kEacces = 13u, kEexist = 17u, kEinval = 22u,
    kEmfile = 24u, kErange = 34u, kEnosys = 40u, kEilseq = 42u, kStruncate = 80u;
constexpr uint32_t kFail = 0xffffffffu, kTruncate = 0xffffffffu, kWeof = 0xffffu, kCmpError = 0x7fffffffu;
constexpr int64_t kMaxTime64 = 0x793406fffll;

// ---- in-memory host filesystem ----

struct FakeFs {
    struct Node {
        bool dir = false;
        std::string data;
        uint64_t size_override = 0;
        uint32_t attrs = 0x80u;
        int64_t atime = 1000000100ll, mtime = 1000000200ll, ctime = 1000000050ll;
    };
    std::map<std::string, Node> nodes;
    std::string cwd = "C:\\App";
    std::map<uint64_t, std::string> open_files;
    std::map<uint64_t, int64_t> positions;
    uint64_t serial = 0x100u;
    std::vector<std::string> guard_log;
    bool allow = true;
    std::string deny_prefix;
    int mutations = 0, closes = 0;

    static std::string lower(std::string s) {
        for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return s;
    }
    std::string full(std::string p) const {
        for (char& ch : p) if (ch == '/') ch = '\\';
        std::string joined;
        const bool has_drive = p.size() >= 2u && p[1] == ':';
        if (has_drive && (p.size() == 2u || p[2] != '\\')) {
            const bool same = cwd.size() >= 2u && cwd[1] == ':' && lower(cwd.substr(0u, 1u)) == lower(p.substr(0u, 1u));
            joined = same ? cwd + "\\" + p.substr(2u) : p;
        } else {
            joined = has_drive ? p : cwd + "\\" + p;
        }
        std::vector<std::string> parts;
        for (size_t at = 0u; at <= joined.size();) {
            size_t end = joined.find('\\', at);
            if (end == std::string::npos) end = joined.size();
            const std::string part = joined.substr(at, end - at);
            if (part == "..") { if (parts.size() > 1u) parts.pop_back(); }
            else if (!part.empty() && part != ".") parts.push_back(part);
            at = end + 1u;
        }
        std::string out;
        for (size_t i = 0u; i < parts.size(); ++i) out += (i != 0u ? "\\" : "") + parts[i];
        return lower(out);
    }
    static uint64_t filetime(int64_t unix_time) {
        return static_cast<uint64_t>(unix_time + 11644473600ll) * 10000000ull;
    }
    static void put(std::vector<uint8_t>& b, size_t at, uint64_t v, unsigned bytes) {
        for (unsigned i = 0u; i < bytes; ++i) b[at + i] = static_cast<uint8_t>((v >> (8u * i)) & 0xffu);
    }
    static std::string parent(const std::string& p) {
        const size_t at = p.rfind('\\');
        return at == std::string::npos ? std::string() : p.substr(0u, at);
    }
    void add(const std::string& path, bool dir, const std::string& data, uint32_t attrs) {
        Node n;
        n.dir = dir;
        n.data = data;
        n.attrs = attrs | (dir ? 0x10u : 0u);
        nodes[lower(path)] = n;
    }

    void call(Host::FileCall& q) {
        using K = Host::FileCall::Kind;
        using O = Host::FileCall::Operation;
        q.succeeded = false;
        q.error = 0u;
        auto ok = [&q]() { q.succeeded = true; };
        auto err = [&q](uint32_t e) { q.error = e; };
        switch (q.kind) {
        case K::AttributesA: {
            const std::string key = full(q.path_a);
            auto it = nodes.find(key);
            if (it == nodes.end()) { err(2u); return; }
            const Node& n = it->second;
            if (q.args[1] == 1u) {
                const uint64_t sz = n.size_override != 0u ? n.size_override : static_cast<uint64_t>(n.data.size());
                q.data.assign(36u, 0u);
                put(q.data, 0u, n.attrs, 4u);
                put(q.data, 4u, filetime(n.ctime), 8u);
                put(q.data, 12u, filetime(n.atime), 8u);
                put(q.data, 20u, filetime(n.mtime), 8u);
                put(q.data, 28u, sz >> 32, 4u);
                put(q.data, 32u, sz & 0xffffffffull, 4u);
            }
            q.value = n.attrs;
            ok();
            return;
        }
        case K::SetAttributesW: {
            std::string narrow;
            for (char16_t ch : q.path_w) narrow.push_back(static_cast<char>(ch));
            auto it = nodes.find(full(narrow));
            if (it == nodes.end()) { err(2u); return; }
            ++mutations;
            it->second.attrs = q.args[0] | (it->second.dir ? 0x10u : 0u);
            ok();
            return;
        }
        case K::Move: {
            if (q.operation != O::MoveFileA) { err(120u); return; }
            const std::string from = full(q.path_a), to = full(q.path2_a);
            auto it = nodes.find(from);
            if (it == nodes.end()) { err(2u); return; }
            if (nodes.count(to) != 0u) { err(183u); return; }
            ++mutations;
            nodes[to] = it->second;
            nodes.erase(it);
            ok();
            return;
        }
        case K::CreateA: {
            const std::string key = full(q.path_a);
            const uint32_t disp = q.args[2];
            auto it = nodes.find(key);
            const bool exists = it != nodes.end();
            if ((disp == 3u || disp == 5u) && !exists) { err(2u); q.value = UINT64_MAX; return; }
            if (disp == 1u && exists) { err(80u); q.value = UINT64_MAX; return; }
            if (!exists && nodes.count(parent(key)) == 0u) { err(3u); q.value = UINT64_MAX; return; }
            if (disp != 3u) ++mutations;
            if (!exists) add(key, false, "", (q.args[3] & 1u) != 0u ? 1u : 0x80u);
            if (exists && (disp == 2u || disp == 5u)) nodes[key].data.clear();
            const uint64_t h = ++serial;
            open_files[h] = key;
            positions[h] = 0;
            q.value = h;
            ok();
            return;
        }
        case K::Close:
            if (open_files.erase(q.handle) != 0u) { ++closes; ok(); } else err(6u);
            return;
        case K::SeekEx: {
            auto it = open_files.find(q.handle);
            if (it == open_files.end()) { err(6u); return; }
            const int64_t size = static_cast<int64_t>(nodes[it->second].data.size());
            const int64_t base = q.method == 0u ? 0 : q.method == 1u ? positions[q.handle] : size;
            const int64_t at = base + q.distance;
            if (at < 0) { err(131u); return; }
            positions[q.handle] = at;
            q.position = at;
            ok();
            return;
        }
        case K::Read: {
            auto it = open_files.find(q.handle);
            if (it == open_files.end()) { err(6u); return; }
            const std::string& data = nodes[it->second].data;
            const size_t at = static_cast<size_t>(positions[q.handle]);
            const size_t n = at >= data.size() ? 0u : std::min<size_t>(q.args[0], data.size() - at);
            const size_t start = std::min(at, data.size());
            q.data.assign(data.begin() + static_cast<std::ptrdiff_t>(start),
                          data.begin() + static_cast<std::ptrdiff_t>(start + n));
            q.args[1] = static_cast<uint32_t>(n);
            positions[q.handle] += static_cast<int64_t>(n);
            ok();
            return;
        }
        case K::Write: {
            auto it = open_files.find(q.handle);
            if (it == open_files.end()) { err(6u); return; }
            std::string& data = nodes[it->second].data;
            const size_t at = static_cast<size_t>(positions[q.handle]);
            ++mutations;
            if (data.size() < at + q.data.size()) data.resize(at + q.data.size(), '\0');
            std::memcpy(&data[at], q.data.data(), q.data.size());
            q.args[0] = static_cast<uint32_t>(q.data.size());
            positions[q.handle] += static_cast<int64_t>(q.data.size());
            ok();
            return;
        }
        case K::GetCurrentDirectoryA:
            q.value = cwd.size();
            q.data.assign(cwd.begin(), cwd.end());
            q.data.push_back('\0');
            ok();
            return;
        default:
            err(120u);
            return;
        }
    }
};

struct Env {
    Memory mem;
    ThunkTable table;
    Host host;
    Registry reg;
    std::unique_ptr<Guest> guest;
    std::unique_ptr<Cpu> cpu;
    FakeFs fs;

    Env(bool with_fs = true) {
        mem.map(0x1000u, 0x30000u, PROT_R | PROT_W | PROT_X);
        mem.map(TEB_ADDR, 0x1000u, PROT_R | PROT_W);
        mem.map(kRo, 0x1000u, PROT_R);
        table.capacity = 512u;
        guest = std::make_unique<Guest>(mem, host, reg);
        guest->cur_teb = 0x1000u;
        cpu = std::make_unique<Cpu>(mem, table);
        cpu->reg[ESP] = kStack;
        cpu->fs_base = 0x1000u;
        if (with_fs) host.file_call = [this](Host::FileCall& q) { fs.call(q); };
        host.destructive_file_guard = [this](const char* op, const std::u16string& path) {
            std::string narrow;
            for (char16_t ch : path) narrow.push_back(static_cast<char>(ch));
            fs.guard_log.push_back(std::string(op) + ":" + narrow);
            return fs.allow && (fs.deny_prefix.empty() || FakeFs::lower(narrow).rfind(fs.deny_prefix, 0u) != 0u);
        };
        fs.add("C:\\App", true, "", 0u);
        fs.add("C:\\App\\a.txt", false, "hello", 0x80u);
        fs.add("C:\\App\\ro.txt", false, "locked", 0x01u);
        fs.add("C:\\App\\tool.bin", false, "MZ", 0x80u);
        fs.add("C:\\App\\script.cmd", false, "ok", 0x80u);
        fs.add("C:\\App\\big.bin", false, "", 0x80u);
        fs.nodes["c:\\app\\big.bin"].size_override = (1ull << 33) + 1234ull;
        fs.nodes["c:\\app\\big.bin"].atime = 2200000100ll;
        fs.nodes["c:\\app\\big.bin"].mtime = 2200000200ll;
        fs.nodes["c:\\app\\big.bin"].ctime = 2200000050ll;
        fs.add("C:\\App\\sub", true, "", 0u);
        fs.add("C:\\protected", true, "", 0u);
        fs.add("C:\\protected\\x.txt", false, "x", 0x80u);
        guest->register_all();
        static_cast<void>(ext4::register_routes(*guest));
    }
};

struct Args {
    std::vector<uint32_t> v;
    Args& u(uint32_t x) { v.push_back(x); return *this; }
    Args& bits(uint64_t b) {
        v.push_back(static_cast<uint32_t>(b & 0xffffffffull));
        v.push_back(static_cast<uint32_t>(b >> 32));
        return *this;
    }
    Args& d(double x) {
        uint64_t b = 0u;
        std::memcpy(&b, &x, sizeof b);
        return bits(b);
    }
};

static uint32_t call(Env& e, const char* name, const Args& a = Args()) {
    auto it = e.reg.map.find({"msvcrt.dll", Registry::key_sym(name)});
    CHECK(it != e.reg.map.end());
    if (it == e.reg.map.end()) return 0xdeadbeefu;
    const uint32_t esp = e.cpu->reg[ESP];
    for (size_t i = 0u; i < a.v.size(); ++i) e.mem.w32(esp + 4u + 4u * static_cast<uint32_t>(i), a.v[i]);
    const uint32_t sentinel_at = esp + 4u + 4u * static_cast<uint32_t>(a.v.size());
    e.mem.w32(sentinel_at, 0xdeadbeefu);
    const uint32_t ret = it->second.fn(*e.cpu);
    CHECK(e.cpu->reg[ESP] == esp);
    CHECK(e.mem.r32(sentinel_at) == 0xdeadbeefu);
    for (size_t i = 0u; i < a.v.size(); ++i) CHECK(e.mem.r32(esp + 4u + 4u * static_cast<uint32_t>(i)) == a.v[i]);
    return ret;
}

static uint64_t call64(Env& e, const char* name, const Args& a = Args()) {
    const uint32_t lo = call(e, name, a);
    return static_cast<uint64_t>(lo) | (static_cast<uint64_t>(e.cpu->reg[EDX]) << 32);
}

static void put_c(Env& e, uint32_t at, const char* s) {
    e.mem.write_bytes(at, s, static_cast<uint32_t>(std::strlen(s) + 1u));
}

static std::string get_c(Env& e, uint32_t at) {
    std::string s;
    for (uint32_t i = 0u; i < 16384u; ++i) {
        const char ch = static_cast<char>(e.mem.r8(at + i));
        if (ch == '\0') break;
        s.push_back(ch);
    }
    return s;
}

static void put_w(Env& e, uint32_t at, const std::u16string& s) {
    for (size_t i = 0u; i < s.size(); ++i) e.mem.w(at + 2u * static_cast<uint32_t>(i), static_cast<uint32_t>(s[i]), 2u);
    e.mem.w(at + 2u * static_cast<uint32_t>(s.size()), 0u, 2u);
}

static std::u16string get_w(Env& e, uint32_t at) {
    std::u16string s;
    for (uint32_t i = 0u; i < 16384u; ++i) {
        const uint32_t u = e.mem.r(at + 2u * i, 2u);
        if (u == 0u) break;
        s.push_back(static_cast<char16_t>(u));
    }
    return s;
}

static void put_va(Env& e, uint32_t at, const Args& a) {
    for (size_t i = 0u; i < a.v.size(); ++i) e.mem.w32(at + 4u * static_cast<uint32_t>(i), a.v[i]);
}

static void put_tm(Env& e, uint32_t at, int sec, int min, int hour, int mday, int mon, int year) {
    const int32_t v[9] = {sec, min, hour, mday, mon, year, 0, 0, 0};
    for (uint32_t i = 0u; i < 9u; ++i) e.mem.w32(at + 4u * i, static_cast<uint32_t>(v[i]));
}

static int32_t s32(uint32_t v) { return static_cast<int32_t>(v); }
static uint32_t err(Env& e) { return e.mem.r32(e.guest->errno_ptr); }
static void clear_err(Env& e) { e.mem.w32(e.guest->errno_ptr, 0u); }
static std::string last_guard(Env& e) { return e.fs.guard_log.empty() ? std::string() : e.fs.guard_log.back(); }

// ---- registration and collision check ----

static void test_registration() {
    CHECK(sizeof expected_routes / sizeof expected_routes[0] == 50u);

    // Collision check against Guest::register_all()
    {
        Memory mem;
        Host host;
        Registry reg;
        mem.map(0x1000u, 0x30000u, PROT_R | PROT_W | PROT_X);
        mem.map(TEB_ADDR, 0x1000u, PROT_R | PROT_W);
        auto guest = std::make_unique<Guest>(mem, host, reg);
        guest->cur_teb = 0x1000u;
        guest->register_all();

        std::set<std::string> seen;
        for (const Expected& x : expected_routes) {
            CHECK(seen.insert(x.name).second);
            const std::pair<std::string, std::string> key("msvcrt.dll", Registry::key_sym(x.name));
            CHECK(reg.map.count(key) == 0u);
            CHECK(reg.data.count(key) == 0u);
        }
        CHECK(seen.size() == 50u);

        const size_t base_routes = reg.map.size();
        const size_t base_data = reg.data.size();
        const ext4::Report first = ext4::register_routes(*guest);
        CHECK(first.added == 50u && first.skipped == 0u);
        CHECK(reg.map.size() == base_routes + 50u && reg.data.size() == base_data);

        for (const Expected& x : expected_routes) {
            auto it = reg.map.find({"msvcrt.dll", Registry::key_sym(x.name)});
            CHECK(it != reg.map.end());
            if (it == reg.map.end()) continue;
            CHECK(it->second.conv == Conv::Cdecl);
            CHECK(it->second.argc == x.argc);
            CHECK(it->second.dll == "msvcrt.dll" && it->second.name == x.name);
        }

        const ext4::Report second = ext4::register_routes(*guest);
        CHECK(second.added == 0u && second.skipped == 50u);
        CHECK(reg.map.size() == base_routes + 50u && reg.data.size() == base_data);
        register_msvcrt_ext4_routes(*guest);
        CHECK(reg.map.size() == base_routes + 50u && reg.data.size() == base_data);
    }

    // Pre-bound name is preserved and counted as skipped
    {
        Memory mem;
        ThunkTable table;
        Host host;
        Registry reg;
        mem.map(0x1000u, 0x30000u, PROT_R | PROT_W | PROT_X);
        mem.map(TEB_ADDR, 0x1000u, PROT_R | PROT_W);
        auto guest = std::make_unique<Guest>(mem, host, reg);
        guest->cur_teb = 0x1000u;
        Cpu cpu(mem, table);
        cpu.reg[ESP] = kStack;
        guest->register_all();
        reg.add("msvcrt.dll", "tanh", Conv::Cdecl, 2u, [](Cpu&) -> uint32_t { return 0x12345678u; });
        const ext4::Report r = ext4::register_routes(*guest);
        CHECK(r.added == 49u && r.skipped == 1u);
        CHECK(reg.map.at({"msvcrt.dll", "tanh"}).fn(cpu) == 0x12345678u);
    }
}

// ---- operator new[] / delete[], _ftol2 / _ftol2_sse, tanh ----

static void test_cpp_and_math(Env& e) {
    const uint32_t p = call(e, "??_U@YAPAXI@Z", Args().u(64u));
    CHECK(p != 0u && e.guest->heap.size_of(p) >= 64u);
    e.mem.w32(p, 0xabcdef01u);
    CHECK(e.mem.r32(p) == 0xabcdef01u);
    CHECK(call(e, "??_V@YAXPAX@Z", Args().u(p)) == 0u);
    CHECK(e.guest->heap.size_of(p) == 0u);
    CHECK(call(e, "??_V@YAXPAX@Z", Args().u(0u)) == 0u);
    const uint32_t pz = call(e, "??_U@YAPAXI@Z", Args().u(0u));
    CHECK(pz != 0u && e.guest->heap.live(pz));
    CHECK(call(e, "??_V@YAXPAX@Z", Args().u(pz)) == 0u);
    clear_err(e);
    CHECK(call(e, "??_U@YAPAXI@Z", Args().u(0x50000000u)) == 0u && err(e) == kEnomem);

    for (const char* name : {"_ftol2", "_ftol2_sse"}) {
        e.cpu->fpu.init();
        e.mem.w32(kStack + 8u, 0x11111111u);
        e.cpu->fpu.push(static_cast<Wide>(42.9));
        CHECK(call64(e, name) == 42ull && e.cpu->fpu.is_empty(0));
        CHECK(e.mem.r32(kStack + 8u) == 0x11111111u);

        e.cpu->fpu.push(static_cast<Wide>(-123.75));
        CHECK(call64(e, name) == static_cast<uint64_t>(-123ll));

        const Wide big = static_cast<Wide>(5000000000.8);
        e.cpu->fpu.push(big);
        CHECK(call64(e, name) == 5000000000ull);

        e.cpu->fpu.push(static_cast<Wide>(-9223372036854775808.0L));
        CHECK(call64(e, name) == 0x8000000000000000ull);

        e.cpu->fpu.push(static_cast<Wide>(1e30));
        CHECK(call64(e, name) == 0x8000000000000000ull);

        e.cpu->fpu.push(static_cast<Wide>(std::numeric_limits<double>::quiet_NaN()));
        CHECK(call64(e, name) == 0x8000000000000000ull);

        e.cpu->fpu.push(static_cast<Wide>(std::numeric_limits<double>::infinity()));
        CHECK(call64(e, name) == 0x8000000000000000ull);

        e.cpu->fpu.init();
        CHECK(call64(e, name) == 0x8000000000000000ull);
    }

    e.cpu->fpu.init();
    e.cpu->reg[EAX] = 0x55aa55aau;
    CHECK(call(e, "tanh", Args().d(0.0)) == 0x55aa55aau);
    CHECK(static_cast<double>(e.cpu->fpu.get(0)) == 0.0 && !std::signbit(static_cast<double>(e.cpu->fpu.get(0))));
    e.cpu->fpu.pop();
    static_cast<void>(call(e, "tanh", Args().d(-0.0)));
    CHECK(std::signbit(static_cast<double>(e.cpu->fpu.get(0))));
    e.cpu->fpu.pop();
    static_cast<void>(call(e, "tanh", Args().d(1.5)));
    NEAR(static_cast<double>(e.cpu->fpu.get(0)), std::tanh(1.5));
    e.cpu->fpu.pop();
    static_cast<void>(call(e, "tanh", Args().d(std::numeric_limits<double>::infinity())));
    NEAR(static_cast<double>(e.cpu->fpu.get(0)), 1.0);
    e.cpu->fpu.pop();
    static_cast<void>(call(e, "tanh", Args().d(-std::numeric_limits<double>::infinity())));
    NEAR(static_cast<double>(e.cpu->fpu.get(0)), -1.0);
    e.cpu->fpu.pop();
    static_cast<void>(call(e, "tanh", Args().d(std::numeric_limits<double>::quiet_NaN())));
    CHECK(std::isnan(static_cast<double>(e.cpu->fpu.get(0))));
}

// ---- 64-bit time ----

static void test_time64(Env& e) {
    const uint64_t now = call64(e, "_time64", Args().u(kOut));
    CHECK(now > 1700000000ull && e.mem.r64(kOut) == now);
    CHECK(call64(e, "_time64", Args().u(0u)) == now);
    clear_err(e);
    CHECK(call64(e, "_time64", Args().u(kRo)) == 0xffffffffffffffffull && err(e) == kEinval);

    // Post-2038 timestamp: 2050-01-01 00:00:00 UTC = 2524608000
    const int64_t t2050 = 2524608000ll;
    e.mem.w64(kA, static_cast<uint64_t>(t2050));
    const uint32_t gtm = call(e, "_gmtime64", Args().u(kA));
    CHECK(gtm != 0u);
    CHECK(s32(e.mem.r32(gtm + 0u)) == 0 && s32(e.mem.r32(gtm + 4u)) == 0 && s32(e.mem.r32(gtm + 8u)) == 0);
    CHECK(s32(e.mem.r32(gtm + 12u)) == 1 && s32(e.mem.r32(gtm + 16u)) == 0 && s32(e.mem.r32(gtm + 20u)) == 150);
    const uint32_t ltm = call(e, "_localtime64", Args().u(kA));
    CHECK(ltm == gtm && s32(e.mem.r32(ltm + 20u)) == 150);

    e.mem.w64(kA, static_cast<uint64_t>(kMaxTime64));
    const uint32_t maxtm = call(e, "_gmtime64", Args().u(kA));
    CHECK(maxtm != 0u && s32(e.mem.r32(maxtm + 20u)) == 1101 && s32(e.mem.r32(maxtm + 16u)) == 0 &&
          s32(e.mem.r32(maxtm + 12u)) == 1 && s32(e.mem.r32(maxtm + 8u)) == 7 &&
          s32(e.mem.r32(maxtm + 4u)) == 59 && s32(e.mem.r32(maxtm + 0u)) == 59);
    e.mem.w64(kA, static_cast<uint64_t>(kMaxTime64 + 1ll));
    clear_err(e);
    CHECK(call(e, "_gmtime64", Args().u(kA)) == 0u && err(e) == kEinval);
    e.mem.w64(kA, static_cast<uint64_t>(-1ll));
    clear_err(e);
    CHECK(call(e, "_localtime64", Args().u(kA)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "_gmtime64", Args().u(0u)) == 0u && err(e) == kEinval);

    put_tm(e, kTm, 0, 0, 0, 1, 0, 150);
    CHECK(call64(e, "_mktime64", Args().u(kTm)) == static_cast<uint64_t>(t2050));
    put_tm(e, kTm, 60, 0, 0, 1, 0, 150);
    CHECK(call64(e, "_mktime64", Args().u(kTm)) == static_cast<uint64_t>(t2050 + 60ll));
    CHECK(s32(e.mem.r32(kTm + 0u)) == 0 && s32(e.mem.r32(kTm + 4u)) == 1);
    put_tm(e, kTm, 0, 0, 0, 1, 0, 69);
    clear_err(e);
    CHECK(call64(e, "_mktime64", Args().u(kTm)) == 0xffffffffffffffffull && err(e) == kErange);
    put_tm(e, kTm, 0, 0, 0, 1, 0, std::numeric_limits<int32_t>::max());
    clear_err(e);
    CHECK(call64(e, "_mktime64", Args().u(kTm)) == 0xffffffffffffffffull && err(e) == kErange);
    put_tm(e, kTm, 0, 0, 0, 1, 0, std::numeric_limits<int32_t>::min());
    clear_err(e);
    CHECK(call64(e, "_mktime64", Args().u(kTm)) == 0xffffffffffffffffull && err(e) == kErange);
    clear_err(e);
    CHECK(call64(e, "_mktime64", Args().u(kRo)) == 0xffffffffffffffffull && err(e) == kEinval);
}

// ---- _stat64 and _wstat64 ----

static void test_stat64(Env& e) {
    put_c(e, kA, "C:\\App\\big.bin");
    CHECK(call(e, "_stat64", Args().u(kA).u(kStat)) == 0u);
    CHECK(e.mem.r32(kStat + 0u) == 2u);
    CHECK(e.mem.r(kStat + 6u, 2u) == 0x8180u);
    CHECK(e.mem.r(kStat + 8u, 2u) == 1u);
    CHECK(e.mem.r32(kStat + 16u) == 2u);
    CHECK(e.mem.r64(kStat + 24u) == (1ull << 33) + 1234ull);
    CHECK(e.mem.r64(kStat + 32u) == 2200000100ull);
    CHECK(e.mem.r64(kStat + 40u) == 2200000200ull);
    CHECK(e.mem.r64(kStat + 48u) == 2200000050ull);

    put_w(e, kB, u"C:\\App\\tool.bin");
    CHECK(call(e, "_wstat64", Args().u(kB).u(kStat)) == 0u);
    CHECK(e.mem.r(kStat + 6u, 2u) == 0x8180u);
    CHECK(e.mem.r64(kStat + 24u) == 2ull);

    put_w(e, kB, u"C:\\App\\script.cmd");
    CHECK(call(e, "_wstat64", Args().u(kB).u(kStat)) == 0u);
    CHECK(e.mem.r(kStat + 6u, 2u) == 0x81c0u);
    CHECK(e.mem.r64(kStat + 24u) == 2ull);

    put_w(e, kB, u"C:\\App\\ro.txt");
    CHECK(call(e, "_wstat64", Args().u(kB).u(kStat)) == 0u);
    CHECK(e.mem.r(kStat + 6u, 2u) == 0x8100u);

    put_w(e, kB, u"C:\\App\\sub");
    CHECK(call(e, "_wstat64", Args().u(kB).u(kStat)) == 0u);
    CHECK(e.mem.r(kStat + 6u, 2u) == 0x41c0u);

    put_c(e, kA, "a*.txt");
    clear_err(e);
    CHECK(call(e, "_stat64", Args().u(kA).u(kStat)) == kFail && err(e) == kEnoent);
    put_w(e, kB, u"bad\u0100name");
    clear_err(e);
    CHECK(call(e, "_wstat64", Args().u(kB).u(kStat)) == kFail && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "_stat64", Args().u(kA).u(kEnd - 40u)) == kFail && err(e) == kEinval);
}

// ---- guarded file routes, _wsopen, _wgetcwd, _wgetenv ----

static void test_guarded_files_and_env(Env& e) {
    // With FakeFs (cwd = C:\App): relative "..\protected\x.txt" resolves to C:\protected\x.txt and is denied
    e.fs.deny_prefix = "c:\\protected";
    put_c(e, kA, "..\\protected\\x.txt");
    clear_err(e);
    const int m0 = e.fs.mutations;
    CHECK(call(e, "_chmod", Args().u(kA).u(0x100u)) == kFail && err(e) == kEacces);
    CHECK(last_guard(e) == "_chmod:C:\\protected\\x.txt" && e.fs.mutations == m0);

    put_c(e, kA, "a.txt");
    CHECK(call(e, "_chmod", Args().u(kA).u(0x100u)) == 0u);
    CHECK((e.fs.nodes["c:\\app\\a.txt"].attrs & 0x01u) != 0u);
    CHECK(call(e, "_chmod", Args().u(kA).u(0x180u)) == 0u);
    CHECK((e.fs.nodes["c:\\app\\a.txt"].attrs & 0x01u) == 0u);
    clear_err(e);
    CHECK(call(e, "_chmod", Args().u(kA).u(0x40u)) == kFail && err(e) == kEinval);

    // _wrename checks both source and target through destructive_file_guard
    put_w(e, kA, u"..\\protected\\x.txt");
    put_w(e, kB, u"moved.txt");
    clear_err(e);
    const int m1 = e.fs.mutations;
    CHECK(call(e, "_wrename", Args().u(kA).u(kB)) == kFail && err(e) == kEacces);
    CHECK(last_guard(e) == "_wrename:C:\\protected\\x.txt" && e.fs.mutations == m1);

    put_w(e, kA, u"a.txt");
    put_w(e, kB, u"..\\protected\\new.txt");
    clear_err(e);
    CHECK(call(e, "_wrename", Args().u(kA).u(kB)) == kFail && err(e) == kEacces);
    CHECK(last_guard(e) == "_wrename:C:\\protected\\new.txt" && e.fs.mutations == m1);

    put_w(e, kA, u"a.txt");
    put_w(e, kB, u"renamed.txt");
    CHECK(call(e, "_wrename", Args().u(kA).u(kB)) == 0u);
    CHECK(e.fs.nodes.count("c:\\app\\a.txt") == 0u && e.fs.nodes.count("c:\\app\\renamed.txt") == 1u);

    // Missing guard fails closed
    auto saved_guard = e.host.destructive_file_guard;
    e.host.destructive_file_guard = nullptr;
    put_c(e, kA, "renamed.txt");
    clear_err(e);
    const int m2 = e.fs.mutations;
    CHECK(call(e, "_chmod", Args().u(kA).u(0x100u)) == kFail && err(e) == kEacces && e.fs.mutations == m2);
    e.host.destructive_file_guard = saved_guard;

    // _wsopen read-only bypasses guard; write/create uses guard and interoperates with ext2 descriptor I/O
    e.fs.guard_log.clear();
    put_w(e, kA, u"renamed.txt");
    const uint32_t rfd = call(e, "_wsopen", Args().u(kA).u(0x8000u).u(0x40u));
    CHECK(rfd >= 3u && rfd != kFail && e.fs.guard_log.empty());
    const auto rbytes = msvcrt_ext2_read(*e.guest, *e.cpu, s32(rfd), kOut, 5u);
    CHECK(rbytes.has_value() && *rbytes == 5 && std::memcmp(e.mem.read_bytes(kOut, 5u).data(), "hello", 5u) == 0);
    CHECK(msvcrt_ext2_close(*e.guest, *e.cpu, s32(rfd)).value_or(-1) == 0);

    put_w(e, kA, u"..\\protected\\new.txt");
    clear_err(e);
    CHECK(call(e, "_wsopen", Args().u(kA).u(0x101u).u(0x40u).u(0x180u)) == kFail && err(e) == kEacces);
    CHECK(last_guard(e) == "_wsopen:C:\\protected\\new.txt");

    put_w(e, kA, u"created.txt");
    const uint32_t wfd = call(e, "_wsopen", Args().u(kA).u(0x102u | 0x8000u).u(0x20u).u(0x180u));
    CHECK(wfd >= 3u && wfd != kFail);
    put_c(e, kB, "abc");
    CHECK(msvcrt_ext2_write(*e.guest, *e.cpu, s32(wfd), kB, 3u).value_or(-1) == 3);
    CHECK(msvcrt_ext2_close(*e.guest, *e.cpu, s32(wfd)).value_or(-1) == 0);
    clear_err(e);
    CHECK(call(e, "_wsopen", Args().u(kA).u(0x502u).u(0x40u).u(0x180u)) == kFail && err(e) == kEexist);

    const uint32_t afd = call(e, "_wsopen", Args().u(kA).u(0x0au | 0x8000u).u(0x40u));
    CHECK(afd >= 3u && afd != kFail);
    put_c(e, kB, "de");
    CHECK(msvcrt_ext2_write(*e.guest, *e.cpu, s32(afd), kB, 2u).value_or(-1) == 2);
    CHECK(e.fs.nodes["c:\\app\\created.txt"].data == "abcde");
    CHECK(msvcrt_ext2_close(*e.guest, *e.cpu, s32(afd)).value_or(-1) == 0);

    clear_err(e);
    CHECK(call(e, "_wsopen", Args().u(kA).u(0x3u).u(0x40u)) == kFail && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "_wsopen", Args().u(kA).u(0u).u(0x99u)) == kFail && err(e) == kEinval);

    // Fill descriptor table to check EMFILE
    std::vector<uint32_t> fds;
    for (uint32_t i = 0u; i < 40u; ++i) {
        const uint32_t fd = call(e, "_wsopen", Args().u(kA).u(0x8000u).u(0x40u));
        if (fd == kFail) break;
        fds.push_back(fd);
    }
    CHECK(fds.size() == 32u && err(e) == kEmfile);
    for (uint32_t fd : fds) CHECK(msvcrt_ext2_close(*e.guest, *e.cpu, s32(fd)).value_or(-1) == 0);

    // _wgetcwd
    CHECK(call(e, "_wgetcwd", Args().u(kOut).u(64u)) == kOut && get_w(e, kOut) == u"C:\\App");
    const uint32_t dyn_cwd = call(e, "_wgetcwd", Args().u(0u).u(0u));
    CHECK(dyn_cwd != 0u && get_w(e, dyn_cwd) == u"C:\\App");
    e.guest->heap.release(dyn_cwd);
    const uint32_t cap_cwd = call(e, "_wgetcwd", Args().u(0u).u(16u));
    CHECK(cap_cwd != 0u && get_w(e, cap_cwd) == u"C:\\App");
    e.guest->heap.release(cap_cwd);
    clear_err(e);
    CHECK(call(e, "_wgetcwd", Args().u(kOut).u(3u)) == 0u && err(e) == kErange);
    clear_err(e);
    CHECK(call(e, "_wgetcwd", Args().u(kOut).u(0u)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "_wgetcwd", Args().u(kOut).u(kFail)) == 0u && err(e) == kEinval);

    // _wgetenv
    put_w(e, kA, u"os");
    const uint32_t os_val = call(e, "_wgetenv", Args().u(kA));
    CHECK(os_val != 0u && get_w(e, os_val) == u"Windows_NT");
    put_w(e, kA, u"EXT4_VAR=hello");
    CHECK(call(e, "_wputenv", Args().u(kA)) == 0u);
    put_w(e, kA, u"ext4_var");
    const uint32_t custom_val = call(e, "_wgetenv", Args().u(kA));
    CHECK(custom_val != 0u && get_w(e, custom_val) == u"hello");
    put_w(e, kA, u"EXT4_VAR=");
    CHECK(call(e, "_wputenv", Args().u(kA)) == 0u);
    put_w(e, kA, u"EXT4_VAR");
    CHECK(call(e, "_wgetenv", Args().u(kA)) == 0u);
    clear_err(e);
    CHECK(call(e, "_wgetenv", Args().u(0u)) == 0u && err(e) == kEinval);
    put_w(e, kA, u"A=B");
    CHECK(call(e, "_wgetenv", Args().u(kA)) == 0u);
    put_w(e, kA, u"BAD\u0100VAR");
    CHECK(call(e, "_wgetenv", Args().u(kA)) == 0u);

    // Matching-drive X:rel resolves against cwd; mismatched or drive-less cwd fails closed with EACCES
    put_c(e, kA, "C:..\\protected\\x.txt");
    clear_err(e);
    const int m3 = e.fs.mutations;
    CHECK(call(e, "_chmod", Args().u(kA).u(0x100u)) == kFail && err(e) == kEacces);
    CHECK(last_guard(e) == "_chmod:C:\\protected\\x.txt" && e.fs.mutations == m3);

    put_c(e, kA, "C:renamed.txt");
    CHECK(call(e, "_chmod", Args().u(kA).u(0x100u)) == 0u);
    CHECK((e.fs.nodes["c:\\app\\renamed.txt"].attrs & 0x01u) != 0u);

    e.fs.add("D:\\app", true, "", 0u);
    e.fs.cwd = "D:\\app";
    e.fs.guard_log.clear();
    const int m4 = e.fs.mutations;
    put_c(e, kA, "C:x.txt");
    clear_err(e);
    CHECK(call(e, "_chmod", Args().u(kA).u(0x100u)) == kFail && err(e) == kEacces);
    CHECK(e.fs.guard_log.empty() && e.fs.mutations == m4);
    put_w(e, kA, u"C:x.txt");
    put_w(e, kB, u"D:\\app\\y.txt");
    clear_err(e);
    CHECK(call(e, "_wrename", Args().u(kA).u(kB)) == kFail && err(e) == kEacces);
    CHECK(e.fs.guard_log.empty() && e.fs.mutations == m4);
    e.fs.guard_log.clear();
    clear_err(e);
    CHECK(call(e, "_wrename", Args().u(kB).u(kA)) == kFail && err(e) == kEacces);
    CHECK(e.fs.guard_log.size() == 1u && e.fs.guard_log[0] == "_wrename:D:\\app\\y.txt" && e.fs.mutations == m4);
    e.fs.guard_log.clear();
    clear_err(e);
    CHECK(call(e, "_wsopen", Args().u(kA).u(0x101u).u(0x40u).u(0x180u)) == kFail && err(e) == kEacces);
    CHECK(e.fs.guard_log.empty() && e.fs.mutations == m4);

    e.fs.cwd = "\\app";
    e.fs.guard_log.clear();
    put_c(e, kA, "C:x.txt");
    clear_err(e);
    CHECK(call(e, "_chmod", Args().u(kA).u(0x100u)) == kFail && err(e) == kEacces);
    CHECK(e.fs.guard_log.empty() && e.fs.mutations == m4);
    e.fs.cwd = "C:\\App";

    // Without file_call: relative paths keep leading "..", rooted/drive/UNC paths clamp ".." at root,
    // and drive-relative X:rel fails closed with EACCES
    Env nofs(false);
    const struct { const char* in; const char* expect; } rel_cases[] = {
        {"..\\..\\secret.txt", "_chmod:..\\..\\secret.txt"},
        {"sub\\..\\..\\secret.txt", "_chmod:..\\secret.txt"},
        {"C:\\..\\..\\secret.txt", "_chmod:C:\\secret.txt"},
        {"\\..\\..\\secret.txt", "_chmod:\\secret.txt"},
        {"\\\\srv\\share\\a\\..\\..\\secret.txt", "_chmod:\\\\srv\\share\\secret.txt"},
    };
    for (const auto& tc : rel_cases) {
        nofs.fs.guard_log.clear();
        put_c(nofs, kA, tc.in);
        clear_err(nofs);
        CHECK(call(nofs, "_chmod", Args().u(kA).u(0x100u)) == kFail);
        CHECK(last_guard(nofs) == tc.expect);
    }
    CHECK(ext4::canonical_path(u"C:..\\secret.txt") == u"C:..\\secret.txt");
    nofs.fs.guard_log.clear();
    put_c(nofs, kA, "C:..\\secret.txt");
    clear_err(nofs);
    CHECK(call(nofs, "_chmod", Args().u(kA).u(0x100u)) == kFail && err(nofs) == kEacces);
    CHECK(nofs.fs.guard_log.empty());
    nofs.fs.guard_log.clear();
    put_w(nofs, kA, u"..\\..\\from.txt");
    put_w(nofs, kB, u"C:\\..\\..\\to.txt");
    clear_err(nofs);
    CHECK(call(nofs, "_wrename", Args().u(kA).u(kB)) == kFail);
    CHECK(nofs.fs.guard_log.size() == 2u);
    CHECK(nofs.fs.guard_log[0] == "_wrename:..\\..\\from.txt");
    CHECK(nofs.fs.guard_log[1] == "_wrename:C:\\to.txt");
}

// ---- multibyte, memory and wide strings ----

static void test_mb_mem_wcs(Env& e) {
    CHECK(call(e, "_ismbblead", Args().u(0x81u)) == 0u);
    CHECK(call(e, "_ismbblead", Args().u('A')) == 0u);

    put_c(e, kA, "abc");
    put_c(e, kB, "abc");
    put_c(e, kC, "abd");
    CHECK(call(e, "_mbscmp", Args().u(kA).u(kB)) == 0u);
    CHECK(s32(call(e, "_mbscmp", Args().u(kA).u(kC))) == -1);
    CHECK(s32(call(e, "_mbscmp", Args().u(kC).u(kA))) == 1);
    e.mem.w8(kA, 0x80u);
    e.mem.w8(kA + 1u, 0u);
    e.mem.w8(kB, 0x7fu);
    e.mem.w8(kB + 1u, 0u);
    CHECK(s32(call(e, "_mbscmp", Args().u(kA).u(kB))) == 1);
    clear_err(e);
    CHECK(call(e, "_mbscmp", Args().u(0u).u(kB)) == kCmpError && err(e) == kEinval);

    put_c(e, kA, "hello");
    CHECK(call(e, "_mbstrlen", Args().u(kA)) == 5u);
    clear_err(e);
    CHECK(call(e, "_mbstrlen", Args().u(0u)) == kFail && err(e) == kEinval);

    const uint8_t m1[5] = {'A', 0u, 'B', 'c', 'Z'};
    const uint8_t m2[5] = {'a', 0u, 'b', 'C', 'z'};
    const uint8_t m3[5] = {'a', 0u, 'b', 'd', 'z'};
    e.mem.write_bytes(kA, m1, 5u);
    e.mem.write_bytes(kB, m2, 5u);
    e.mem.write_bytes(kC, m3, 5u);
    CHECK(call(e, "_memicmp", Args().u(kA).u(kB).u(5u)) == 0u);
    CHECK(s32(call(e, "_memicmp", Args().u(kA).u(kC).u(5u))) == -1);
    CHECK(call(e, "_memicmp", Args().u(kA).u(kC).u(0u)) == 0u);
    clear_err(e);
    CHECK(call(e, "_memicmp", Args().u(0u).u(kB).u(2u)) == kCmpError && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "_memicmp", Args().u(kA).u(kUnmapped).u(2u)) == kCmpError && err(e) == kEinval);

    put_w(e, kA, u"Hello");
    const uint32_t dup = call(e, "_wcsdup", Args().u(kA));
    CHECK(dup != 0u && dup != kA && get_w(e, dup) == u"Hello");
    e.guest->heap.release(dup);
    CHECK(call(e, "_wcsdup", Args().u(0u)) == 0u);

    put_w(e, kB, u"hello");
    put_w(e, kC, u"helLoX");
    CHECK(call(e, "_wcsicmp", Args().u(kA).u(kB)) == 0u);
    CHECK(s32(call(e, "_wcsicmp", Args().u(kA).u(kC))) < 0);
    CHECK(call(e, "_wcsnicmp", Args().u(kA).u(kC).u(5u)) == 0u);
    CHECK(s32(call(e, "_wcsnicmp", Args().u(kA).u(kC).u(6u))) < 0);
    CHECK(call(e, "_wcsnicmp", Args().u(kA).u(kC).u(0u)) == 0u);
    CHECK(call(e, "wcsncmp", Args().u(kB).u(kC).u(3u)) == 0u);
    CHECK(s32(call(e, "wcsncmp", Args().u(kB).u(kC).u(4u))) == 1);
    CHECK(s32(call(e, "wcsncmp", Args().u(kA).u(kC).u(3u))) == -1);
    CHECK(call(e, "wcsncmp", Args().u(kA).u(kC).u(0u)) == 0u);
    clear_err(e);
    CHECK(call(e, "_wcsicmp", Args().u(kA).u(0u)) == kCmpError && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "wcsncmp", Args().u(kA).u(0u).u(2u)) == kFail && err(e) == kEinval);

    put_w(e, kA, u"  -0x2aZ");
    CHECK(s32(call(e, "wcstol", Args().u(kA).u(kOut).u(0u))) == -42);
    CHECK(e.mem.r32(kOut) == kA + 14u);
    put_w(e, kA, u"077");
    CHECK(s32(call(e, "wcstol", Args().u(kA).u(kOut).u(0u))) == 63);
    put_w(e, kA, u"0x");
    CHECK(s32(call(e, "wcstol", Args().u(kA).u(kOut).u(0u))) == 0);
    CHECK(e.mem.r32(kOut) == kA + 2u);
    put_w(e, kA, u"999999999999");
    clear_err(e);
    CHECK(call(e, "wcstol", Args().u(kA).u(0u).u(10u)) == 0x7fffffffu && err(e) == kErange);
    put_w(e, kA, u"-999999999999");
    clear_err(e);
    CHECK(call(e, "wcstol", Args().u(kA).u(0u).u(10u)) == 0x80000000u && err(e) == kErange);
    clear_err(e);
    CHECK(call(e, "wcstol", Args().u(kA).u(kOut).u(1u)) == 0u && err(e) == kEinval && e.mem.r32(kOut) == kA);

    // Overlong digit runs past kNumberLimit (65536) must stream through all digits and not truncate
    {
        constexpr uint32_t kLong = 0x500000u;
        e.mem.map(kLong, 0x40000u, PROT_R | PROT_W);
        std::u16string zeros(70000u, u'0');
        zeros += u"42Z";
        put_w(e, kLong, zeros);
        clear_err(e);
        CHECK(s32(call(e, "wcstol", Args().u(kLong).u(kOut).u(10u))) == 42 && err(e) == 0u);
        CHECK(e.mem.r32(kOut) == kLong + 2u * 70002u);

        std::u16string nines(70000u, u'9');
        nines.push_back(u'Z');
        put_w(e, kLong, nines);
        clear_err(e);
        CHECK(call(e, "wcstol", Args().u(kLong).u(kOut).u(10u)) == 0x7fffffffu && err(e) == kErange);
        CHECK(e.mem.r32(kOut) == kLong + 2u * 70000u);

        std::u16string neg_nines;
        neg_nines.push_back(u'-');
        neg_nines.append(70000u, u'9');
        neg_nines.push_back(u'Z');
        put_w(e, kLong, neg_nines);
        clear_err(e);
        CHECK(call(e, "wcstol", Args().u(kLong).u(kOut).u(10u)) == 0x80000000u && err(e) == kErange);
        CHECK(e.mem.r32(kOut) == kLong + 2u * 70001u);
    }
}

// ---- secure copy and path routes ----

static void test_secure_copy_and_path(Env& e) {
    put_c(e, kA, "abcd");
    CHECK(call(e, "memcpy_s", Args().u(kOut).u(8u).u(kA).u(5u)) == 0u && get_c(e, kOut) == "abcd");
    CHECK(call(e, "memcpy_s", Args().u(0u).u(0u).u(0u).u(0u)) == 0u);
    e.mem.write_bytes(kOut, "ZZZZ", 4u);
    clear_err(e);
    CHECK(call(e, "memcpy_s", Args().u(kOut).u(4u).u(kA).u(5u)) == kErange && err(e) == kErange);
    CHECK(e.mem.r32(kOut) == 0u);
    e.mem.write_bytes(kOut, "ZZZZ", 4u);
    clear_err(e);
    CHECK(call(e, "memcpy_s", Args().u(kOut).u(4u).u(0u).u(2u)) == kEinval && e.mem.r32(kOut) == 0u);

    CHECK(call(e, "strcpy_s", Args().u(kOut).u(8u).u(kA)) == 0u && get_c(e, kOut) == "abcd");
    clear_err(e);
    CHECK(call(e, "strcpy_s", Args().u(kOut).u(4u).u(kA)) == kErange && e.mem.r8(kOut) == 0u);
    put_c(e, kOut, "hi");
    put_c(e, kB, "!");
    CHECK(call(e, "strcat_s", Args().u(kOut).u(4u).u(kB)) == 0u && get_c(e, kOut) == "hi!");
    clear_err(e);
    CHECK(call(e, "strcat_s", Args().u(kOut).u(4u).u(kB)) == kErange && e.mem.r8(kOut) == 0u);
    e.mem.write_bytes(kOut, "XXXX", 4u);
    clear_err(e);
    CHECK(call(e, "strcat_s", Args().u(kOut).u(4u).u(kB)) == kEinval && e.mem.r8(kOut) == 0u);

    CHECK(call(e, "strncpy_s", Args().u(0u).u(0u).u(0u).u(0u)) == 0u);
    put_c(e, kOut, "keep");
    CHECK(call(e, "strncpy_s", Args().u(kOut).u(8u).u(kA).u(0u)) == 0u && e.mem.r8(kOut) == 0u);
    CHECK(call(e, "strncpy_s", Args().u(kOut).u(8u).u(kA).u(2u)) == 0u && get_c(e, kOut) == "ab");
    clear_err(e);
    CHECK(call(e, "strncpy_s", Args().u(kOut).u(3u).u(kA).u(kTruncate)) == kStruncate);
    CHECK(err(e) == 0u && get_c(e, kOut) == "ab");
    clear_err(e);
    CHECK(call(e, "strncpy_s", Args().u(kOut).u(3u).u(kA).u(4u)) == kErange && e.mem.r8(kOut) == 0u);

    put_w(e, kA, u"abcd");
    CHECK(call(e, "wcscpy_s", Args().u(kOut).u(8u).u(kA)) == 0u && get_w(e, kOut) == u"abcd");
    clear_err(e);
    CHECK(call(e, "wcscpy_s", Args().u(kOut).u(4u).u(kA)) == kErange && e.mem.r(kOut, 2u) == 0u);
    put_w(e, kOut, u"hi");
    put_w(e, kB, u"!");
    CHECK(call(e, "wcscat_s", Args().u(kOut).u(4u).u(kB)) == 0u && get_w(e, kOut) == u"hi!");
    clear_err(e);
    CHECK(call(e, "wcscat_s", Args().u(kOut).u(4u).u(kB)) == kErange && e.mem.r(kOut, 2u) == 0u);
    CHECK(call(e, "wcsncpy_s", Args().u(0u).u(0u).u(0u).u(0u)) == 0u);
    clear_err(e);
    CHECK(call(e, "wcsncpy_s", Args().u(kOut).u(3u).u(kA).u(kTruncate)) == kStruncate);
    CHECK(err(e) == 0u && get_w(e, kOut) == u"ab");
    CHECK(call(e, "wcsncat_s", Args().u(0u).u(0u).u(0u).u(0u)) == 0u);
    put_w(e, kOut, u"xy");
    CHECK(call(e, "wcsncat_s", Args().u(kOut).u(5u).u(kA).u(0u)) == 0u && get_w(e, kOut) == u"xy");
    clear_err(e);
    CHECK(call(e, "wcsncat_s", Args().u(kOut).u(5u).u(kA).u(kTruncate)) == kStruncate);
    CHECK(err(e) == 0u && get_w(e, kOut) == u"xyab");
    put_w(e, kOut, u"xy");
    clear_err(e);
    CHECK(call(e, "wcsncat_s", Args().u(kOut).u(4u).u(kA).u(3u)) == kErange && e.mem.r(kOut, 2u) == 0u);

    // _wmakepath_s and _wsplitpath_s round-trip and validation
    put_w(e, kA, u"C");
    put_w(e, kB, u"\\dir\\sub");
    put_w(e, kC, u"file");
    put_w(e, kD, u"txt");
    CHECK(call(e, "_wmakepath_s", Args().u(kOut).u(64u).u(kA).u(kB).u(kC).u(kD)) == 0u);
    CHECK(get_w(e, kOut) == u"C:\\dir\\sub\\file.txt");
    clear_err(e);
    CHECK(call(e, "_wmakepath_s", Args().u(kOut).u(8u).u(kA).u(kB).u(kC).u(kD)) == kErange && e.mem.r(kOut, 2u) == 0u);

    const uint32_t drv = kOut2, dir = kOut2 + 32u, fn = kOut2 + 128u, ext = kOut2 + 256u;
    put_w(e, kE, u"C:\\dir\\sub\\file.txt");
    CHECK(call(e, "_wsplitpath_s", Args().u(kE).u(drv).u(3u).u(dir).u(32u).u(fn).u(32u).u(ext).u(32u)) == 0u);
    CHECK(get_w(e, drv) == u"C:" && get_w(e, dir) == u"\\dir\\sub\\" && get_w(e, fn) == u"file" && get_w(e, ext) == u".txt");
    clear_err(e);
    CHECK(call(e, "_wsplitpath_s", Args().u(kE).u(drv).u(2u).u(dir).u(32u).u(fn).u(32u).u(ext).u(32u)) == kErange);
    CHECK(e.mem.r(drv, 2u) == 0u && e.mem.r(dir, 2u) == 0u && e.mem.r(fn, 2u) == 0u && e.mem.r(ext, 2u) == 0u);
    clear_err(e);
    CHECK(call(e, "_wsplitpath_s", Args().u(kE).u(drv).u(0u).u(dir).u(32u).u(0u).u(0u).u(0u).u(0u)) == kEinval);
    put_w(e, kE, u"1:\\foo.txt");
    CHECK(call(e, "_wsplitpath_s", Args().u(kE).u(drv).u(4u).u(dir).u(32u).u(fn).u(32u).u(ext).u(32u)) == 0u);
    CHECK(get_w(e, drv).empty() && get_w(e, dir) == u"1:\\" && get_w(e, fn) == u"foo" && get_w(e, ext) == u".txt");
}

// ---- varargs printf routes ----

static void test_printf_routes(Env& e) {
    put_c(e, kA, "tag");
    put_w(e, kB, u"wide");
    put_c(e, kC, "%s %ls %d %I64d %.2f %*.*s");
    const int64_t big = 5000000000ll;
    const Args multi = Args().u(kA).u(kB).u(static_cast<uint32_t>(-7)).bits(static_cast<uint64_t>(big)).d(3.25)
                           .u(5u).u(2u).u(kA);
    Args sp = Args().u(kOut).u(128u).u(kC);
    sp.v.insert(sp.v.end(), multi.v.begin(), multi.v.end());
    const uint32_t sp_len = call(e, "sprintf_s", sp);
    const std::string sp_out = get_c(e, kOut);
    CHECK(sp_out == "tag wide -7 5000000000 3.25    ta" && sp_len == sp_out.size());

    put_va(e, kVa, multi);
    const uint32_t vsp_len = call(e, "vsprintf_s", Args().u(kOut).u(128u).u(kC).u(kVa));
    CHECK(get_c(e, kOut) == sp_out && vsp_len == sp_len);

    // Wide multi-slot varargs on swprintf_s, _snwprintf_s and fwprintf
    put_w(e, kA, u"tag");
    put_c(e, kB, "nar");
    put_w(e, kC, u"%s %hs %d %I64d %.2f %*.*s");
    const Args wmulti = Args().u(kA).u(kB).u(11u).bits(static_cast<uint64_t>(big)).d(1.5)
                            .u(static_cast<uint32_t>(-4)).u(2u).u(kA);
    Args sw = Args().u(kOut).u(128u).u(kC);
    sw.v.insert(sw.v.end(), wmulti.v.begin(), wmulti.v.end());
    const uint32_t sw_len = call(e, "swprintf_s", sw);
    const std::u16string sw_out = get_w(e, kOut);
    CHECK(sw_out == u"tag nar 11 5000000000 1.50 ta  " && sw_len == sw_out.size());

    Args snw = Args().u(kOut).u(128u).u(64u).u(kC);
    snw.v.insert(snw.v.end(), wmulti.v.begin(), wmulti.v.end());
    CHECK(call(e, "_snwprintf_s", snw) == sw_len && get_w(e, kOut) == sw_out);

    e.host.out.clear();
    Args fw = Args().u(e.guest->file_ptr(1)).u(kC);
    fw.v.insert(fw.v.end(), wmulti.v.begin(), wmulti.v.end());
    CHECK(call(e, "fwprintf", fw) == sw_len && e.host.out == "tag nar 11 5000000000 1.50 ta  ");

    // Truncation and buffer-size validation
    put_w(e, kC, u"abcdef");
    CHECK(call(e, "_snwprintf_s", Args().u(kOut).u(8u).u(0u).u(kC)) == 0u && e.mem.r(kOut, 2u) == 0u);
    clear_err(e);
    CHECK(call(e, "_snwprintf_s", Args().u(kOut).u(5u).u(kTruncate).u(kC)) == kFail && err(e) == 0u);
    CHECK(get_w(e, kOut) == u"abcd");
    clear_err(e);
    CHECK(call(e, "_snwprintf_s", Args().u(kOut).u(8u).u(3u).u(kC)) == kFail && err(e) == 0u);
    CHECK(get_w(e, kOut) == u"abc");
    clear_err(e);
    CHECK(call(e, "_snwprintf_s", Args().u(kOut).u(4u).u(10u).u(kC)) == kFail && err(e) == kErange);
    CHECK(e.mem.r(kOut, 2u) == 0u);

    // Width/precision caps and %n rules
    put_c(e, kC, "%999999999d");
    clear_err(e);
    CHECK(call(e, "sprintf_s", Args().u(kOut).u(128u).u(kC).u(1u)) == kFail && err(e) == kEinval && e.mem.r8(kOut) == 0u);
    put_c(e, kC, "%4097d");
    clear_err(e);
    CHECK(call(e, "sprintf_s", Args().u(kOut).u(5000u).u(kC).u(1u)) == kFail && err(e) == kEinval);
    put_c(e, kC, "%.4097s");
    clear_err(e);
    CHECK(call(e, "sprintf_s", Args().u(kOut).u(5000u).u(kC).u(kA)) == kFail && err(e) == kEinval);
    put_c(e, kC, "%*d");
    clear_err(e);
    CHECK(call(e, "sprintf_s", Args().u(kOut).u(5000u).u(kC).u(5000u).u(1u)) == kFail && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "sprintf_s", Args().u(kOut).u(5000u).u(kC).u(static_cast<uint32_t>(-5000)).u(1u)) == kFail && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "sprintf_s", Args().u(kOut).u(5000u).u(kC).u(0x80000000u).u(1u)) == kFail && err(e) == kEinval);
    put_c(e, kC, "%.*d");
    clear_err(e);
    CHECK(call(e, "sprintf_s", Args().u(kOut).u(5000u).u(kC).u(5000u).u(1u)) == kFail && err(e) == kEinval);
    put_c(e, kC, "%4096d");
    CHECK(call(e, "sprintf_s", Args().u(kOut).u(4200u).u(kC).u(1u)) == 4096u);

    e.mem.w32(kD, 0u);
    put_c(e, kC, "ab%n");
    clear_err(e);
    CHECK(call(e, "sprintf_s", Args().u(kOut).u(32u).u(kC).u(kD)) == kFail && err(e) == kEinval && e.mem.r32(kD) == 0u);
    put_va(e, kVa, Args().u(kD));
    clear_err(e);
    CHECK(call(e, "vsprintf_s", Args().u(kOut).u(32u).u(kC).u(kVa)) == kFail && err(e) == kEinval);
    put_w(e, kC, u"ab%n");
    clear_err(e);
    CHECK(call(e, "swprintf_s", Args().u(kOut).u(32u).u(kC).u(kD)) == kFail && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "_snwprintf_s", Args().u(kOut).u(32u).u(16u).u(kC).u(kD)) == kFail && err(e) == kEinval);

    e.host.out.clear();
    CHECK(call(e, "fwprintf", Args().u(e.guest->file_ptr(1)).u(kC).u(kD)) == 2u && e.mem.r32(kD) == 2u);
    {
        auto reset_guard = [&]() {
            const std::vector<uint8_t> fill(16u, 0xAAu);
            e.mem.write_bytes(kD, fill.data(), 16u);
        };
        auto tail_intact = [&](uint32_t written) {
            for (uint32_t i = written; i < 16u; ++i) {
                if (e.mem.r8(kD + i) != 0xAAu) return false;
            }
            return true;
        };
        reset_guard();
        put_w(e, kC, u"abc%hhn");
        CHECK(call(e, "fwprintf", Args().u(e.guest->file_ptr(1)).u(kC).u(kD)) == 3u);
        CHECK(e.mem.r8(kD) == 3u && tail_intact(1u));

        reset_guard();
        put_w(e, kC, u"abcd%hn");
        CHECK(call(e, "fwprintf", Args().u(e.guest->file_ptr(1)).u(kC).u(kD)) == 4u);
        CHECK(e.mem.r(kD, 2u) == 4u && tail_intact(2u));

        reset_guard();
        put_w(e, kC, u"abcde%n");
        CHECK(call(e, "fwprintf", Args().u(e.guest->file_ptr(1)).u(kC).u(kD)) == 5u);
        CHECK(e.mem.r32(kD) == 5u && tail_intact(4u));

        reset_guard();
        put_w(e, kC, u"abcde%ln");
        CHECK(call(e, "fwprintf", Args().u(e.guest->file_ptr(1)).u(kC).u(kD)) == 5u);
        CHECK(e.mem.r32(kD) == 5u && tail_intact(4u));

        reset_guard();
        put_w(e, kC, u"abcdef%lln");
        CHECK(call(e, "fwprintf", Args().u(e.guest->file_ptr(1)).u(kC).u(kD)) == 6u);
        CHECK(e.mem.r64(kD) == 6ull && tail_intact(8u));

        reset_guard();
        put_w(e, kC, u"abcdef%I64n");
        CHECK(call(e, "fwprintf", Args().u(e.guest->file_ptr(1)).u(kC).u(kD)) == 6u);
        CHECK(e.mem.r64(kD) == 6ull && tail_intact(8u));

        e.mem.w32(kEnd - 4u, 0x55555555u);
        put_w(e, kC, u"ab%I64n");
        clear_err(e);
        CHECK(call(e, "fwprintf", Args().u(e.guest->file_ptr(1)).u(kC).u(kEnd - 4u)) == kFail && err(e) == kEinval);
        CHECK(e.mem.r32(kEnd - 4u) == 0x55555555u);

        e.mem.w8(kEnd - 1u, 0x55u);
        put_w(e, kC, u"ab%hn");
        clear_err(e);
        CHECK(call(e, "fwprintf", Args().u(e.guest->file_ptr(1)).u(kC).u(kEnd - 1u)) == kFail && err(e) == kEinval);
        CHECK(e.mem.r8(kEnd - 1u) == 0x55u);

        put_w(e, kC, u"ab%hhn");
        CHECK(call(e, "fwprintf", Args().u(e.guest->file_ptr(1)).u(kC).u(kEnd - 1u)) == 2u);
        CHECK(e.mem.r8(kEnd - 1u) == 2u);
    }
    clear_err(e);
    CHECK(call(e, "fwprintf", Args().u(e.guest->file_ptr(1)).u(kC).u(kRo)) == kFail && err(e) == kEinval);
    put_c(e, kB, "%d");
    clear_err(e);
    CHECK(call(e, "vsprintf_s", Args().u(kOut).u(32u).u(kB).u(kUnmapped)) == kFail && err(e) == kEinval);
    put_w(e, kC, u"\u0100");
    clear_err(e);
    CHECK(call(e, "fwprintf", Args().u(e.guest->file_ptr(1)).u(kC)) == kFail && err(e) == kEilseq);
    clear_err(e);
    CHECK(call(e, "fwprintf", Args().u(e.guest->file_ptr(0)).u(kC)) == kFail && err(e) == kEbadf);
}

// ---- stdio and fail-closed routes ----

static void test_stdio_and_fail_closed(Env& e) {
    clear_err(e);
    CHECK(call(e, "clearerr", Args().u(e.guest->file_ptr(1))) == 0u && err(e) == 0u);
    CHECK(call(e, "clearerr", Args().u(0u)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "clearerr", Args().u(0x1234u)) == 0u && err(e) == kEbadf);

    e.host.out.clear();
    put_w(e, kA, u"line");
    CHECK(call(e, "_putws", Args().u(kA)) == 0u && e.host.out == "line\n");
    put_w(e, kA, u"bad\u0100");
    clear_err(e);
    CHECK(call(e, "_putws", Args().u(kA)) == kWeof && err(e) == kEilseq);

    e.host.err.clear();
    put_w(e, kA, u"err");
    CHECK(call(e, "fputws", Args().u(kA).u(e.guest->file_ptr(2))) == 0u && e.host.err == "err");
    clear_err(e);
    CHECK(call(e, "fputws", Args().u(kA).u(e.guest->file_ptr(0))) == kWeof && err(e) == kEbadf);
    clear_err(e);
    CHECK(call(e, "fputws", Args().u(kA).u(0u)) == kWeof && err(e) == kEinval);
    put_w(e, kA, u"bad\u0100");
    clear_err(e);
    CHECK(call(e, "fputws", Args().u(kA).u(e.guest->file_ptr(2))) == kWeof && err(e) == kEilseq);

    clear_err(e);
    CHECK(call(e, "system", Args().u(0u)) == 0u && err(e) == 0u);
    put_c(e, kA, "echo hi");
    CHECK(call(e, "system", Args().u(kA)) == kFail && err(e) == kEacces);
    clear_err(e);
    CHECK(call(e, "system", Args().u(kUnmapped)) == kFail && err(e) == kEinval);

    clear_err(e);
    CHECK(call(e, "tmpfile") == 0u && err(e) == kEacces);
    e.mem.w8(kOut, 'X');
    clear_err(e);
    CHECK(call(e, "tmpnam", Args().u(kOut)) == 0u && err(e) == kEacces && e.mem.r8(kOut) == 0u);
    clear_err(e);
    CHECK(call(e, "tmpnam", Args().u(kRo)) == 0u && err(e) == kEinval);

    CHECK(call(e, "getwchar") == kWeof);

    put_c(e, kA, "%d");
    clear_err(e);
    CHECK(call(e, "fscanf", Args().u(e.guest->file_ptr(0)).u(kA)) == kFail && err(e) == 0u);
    clear_err(e);
    CHECK(call(e, "fscanf", Args().u(e.guest->file_ptr(1)).u(kA)) == kFail && err(e) == kEbadf);
    clear_err(e);
    CHECK(call(e, "fscanf", Args().u(e.guest->file_ptr(0)).u(0u)) == kFail && err(e) == kEinval);

    clear_err(e);
    CHECK(call(e, "_dup", Args().u(1u)) == kFail && err(e) == kEnosys);
    clear_err(e);
    CHECK(call(e, "_dup", Args().u(9u)) == kFail && err(e) == kEbadf);

    // __unDName must clear the buffer, never call memget or memfree, and return NULL with ENOSYS
    e.mem.w8(kCode, 0xC3u);
    e.mem.w8(kOut, 'Z');
    put_c(e, kA, "?foo@@YAXXZ");
    clear_err(e);
    CHECK(call(e, "__unDName", Args().u(kOut).u(kA).u(64u).u(kCode).u(kUnmapped).u(0u)) == 0u);
    CHECK(err(e) == kEnosys && e.mem.r8(kOut) == 0u);
    clear_err(e);
    CHECK(call(e, "__unDName", Args().u(kOut).u(0u).u(64u).u(0u).u(0u).u(0u)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "__unDName", Args().u(kOut).u(kA).u(0u).u(0u).u(0u).u(0u)) == 0u && err(e) == kEinval);
}

int main() {
    test_registration();
    {
        auto env = std::make_unique<Env>();
        test_cpp_and_math(*env);
    }
    {
        auto env = std::make_unique<Env>();
        test_time64(*env);
        test_stat64(*env);
    }
    {
        auto env = std::make_unique<Env>();
        test_guarded_files_and_env(*env);
    }
    {
        auto env = std::make_unique<Env>();
        test_mb_mem_wcs(*env);
        test_secure_copy_and_path(*env);
    }
    {
        auto env = std::make_unique<Env>();
        test_printf_routes(*env);
        test_stdio_and_fail_closed(*env);
    }
    std::printf("x86-msvcrt-ext4: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
