// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for the third batch of msvcrt.dll extension routes (x86_msvcrt_ext3.h): all 56 exports must be
// bound (54 routes with their calling convention and argument count, 2 data cells), registration must be idempotent
// and leave a bound name alone, then every route is driven through the registry with its guest-memory edge cases.
// File routes run against a small in-memory host (Host::file_call and Host::destructive_file_guard fakes) so that guard
// decisions and host errors can be forced. The throw and bsearch routes run real guest code.
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include "../host/x86/x86_msvcrt_ext3.h"
using namespace x86;
namespace ext3 = x86::msvcrt_ext3;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)
#define NEAR(a, b) CHECK(near_value((a), (b)))

static bool near_value(double a, double b) {
    if (std::isnan(a) || std::isnan(b)) return std::isnan(a) && std::isnan(b);
    if (std::isinf(a) || std::isinf(b)) return a == b;
    return std::fabs(a - b) <= 1e-12 * std::max(1.0, std::fabs(b));
}

struct Expected { const char* name; Conv conv; unsigned argc; };
constexpr Conv C = Conv::Cdecl, S = Conv::Stdcall;
// Independent copy of the export list: calling convention and stack argument count (a __thiscall member is stdcall
// with `this` in ECX, so it counts the other arguments only).
static const Expected expected_routes[] = {
    {"??0exception@@QAE@ABQBD@Z", S, 1}, {"??0exception@@QAE@ABV0@@Z", S, 1}, {"??1exception@@UAE@XZ", S, 0},
    {"??1type_info@@UAE@XZ", S, 0}, {"??4exception@@QAEAAV0@ABV0@@Z", S, 1}, {"?what@exception@@UBEPBDXZ", S, 0},
    {"_CxxThrowException", S, 2}, {"_EH_prolog", C, 0},
    {"_CIcosh", C, 0}, {"_CIsinh", C, 0}, {"_CItanh", C, 0},
    {"_waccess", C, 2}, {"_wchdir", C, 1}, {"_wchmod", C, 2}, {"_wcreat", C, 2}, {"_wfindfirst", C, 2},
    {"_wfindnext", C, 2}, {"_wfreopen", C, 3}, {"_wfullpath", C, 3}, {"_wmkdir", C, 1}, {"_wopen", C, 3},
    {"_wputenv", C, 1}, {"_wremove", C, 1}, {"_wrmdir", C, 1}, {"_wspawnv", C, 3}, {"_wspawnve", C, 4},
    {"_wspawnvp", C, 3}, {"_wspawnvpe", C, 4}, {"_wstat", C, 2}, {"_wunlink", C, 1}, {"_wutime", C, 2},
    {"_Getdays", C, 0}, {"_Getmonths", C, 0}, {"_Gettnames", C, 0}, {"_Strftime", C, 5},
    {"__crtCompareStringA", C, 7}, {"__crtLCMapStringA", C, 8}, {"_fpclass", C, 2}, {"_kbhit", C, 0},
    {"_mbsspn", C, 2}, {"_open_osfhandle", C, 2}, {"_pipe", C, 3}, {"asctime", C, 1}, {"bsearch", C, 5},
    {"fgetwc", C, 1}, {"fputwc", C, 2}, {"perror", C, 1}, {"rewind", C, 1}, {"wcscat", C, 2}, {"wcschr", C, 2},
    {"wcscmp", C, 2}, {"wcscpy", C, 2}, {"wcsrchr", C, 2}, {"wcstombs", C, 3},
};
static const char* const expected_data[] = {"_osver", "_winmajor"};

constexpr uint32_t kStack = 0x30800;
constexpr uint32_t kA = 0x10000, kB = 0x10800, kC = 0x11000, kD = 0x11800, kOut = 0x12000, kTm = 0x13000, kStat = 0x13200,
    kFind = 0x13800, kBuf = 0x14000, kCode = 0x20000, kData = 0x21000, kRo = 0x40000;
constexpr uint32_t kEnd = 0x31000;  // first unmapped address of the main mapping
constexpr uint32_t kUnmapped = 0x70000000u;
constexpr uint32_t kEnoent = 2u, kEbadf = 9u, kEnomem = 12u, kEacces = 13u, kEexist = 17u, kEinval = 22u, kErange = 34u,
    kEnotempty = 41u, kEilseq = 42u, kFail = 0xffffffffu, kWeof = 0xffffu;
constexpr uint32_t kThrowCode = 0xE06D7363u;

// ---- in-memory host ----

struct FakeFs {
    struct Node { bool dir = false; std::string data; uint32_t attrs = 0x80; int64_t atime = 0, mtime = 0; };
    struct Search { std::vector<std::string> names; size_t next = 0; };
    std::map<std::string, Node> nodes;
    std::string cwd = "C:\\Game";
    std::map<uint64_t, std::string> open_files;
    std::map<uint64_t, int64_t> positions;
    std::map<uint64_t, Search> searches;
    uint64_t serial = 0x100;
    std::vector<std::string> guard_log;
    bool allow = true;
    std::string deny_prefix;  // when set, the guard also refuses absolute paths under it (compared in lower case)
    int host_calls = 0, mutations = 0, closes = 0, failed_closes = 0;

    static std::string lower(std::string s) { for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch))); return s; }
    std::string full(std::string p) const {
        for (char& ch : p) if (ch == '/') ch = '\\';
        const std::string joined = (p.size() >= 2 && p[1] == ':') ? p : cwd + "\\" + p;
        std::vector<std::string> parts;  // fold "." and ".." as Win32 does
        for (size_t at = 0; at <= joined.size();) {
            size_t end = joined.find('\\', at);
            if (end == std::string::npos) end = joined.size();
            const std::string part = joined.substr(at, end - at);
            if (part == "..") { if (parts.size() > 1) parts.pop_back(); }
            else if (!part.empty() && part != ".") parts.push_back(part);
            at = end + 1;
        }
        std::string out;
        for (size_t i = 0; i < parts.size(); ++i) out += (i ? "\\" : "") + parts[i];
        return lower(out);
    }
    static uint64_t filetime(int64_t unix_time) { return static_cast<uint64_t>(unix_time + 11644473600ll) * 10000000ull; }
    static void put(std::vector<uint8_t>& b, size_t at, uint64_t v, unsigned bytes) {
        for (unsigned i = 0; i < bytes; ++i) b[at + i] = static_cast<uint8_t>((v >> (8u * i)) & 0xffu);
    }
    void add(const std::string& path, bool dir, const std::string& data, uint32_t attrs) {
        Node n; n.dir = dir; n.data = data; n.attrs = attrs | (dir ? 0x10u : 0u); n.atime = 1000000100; n.mtime = 1000000200;
        nodes[lower(path)] = n;
    }
    bool has_children(const std::string& dir) const {
        for (const auto& item : nodes) if (item.first.size() > dir.size() + 1 && item.first.compare(0, dir.size() + 1, dir + "\\") == 0) return true;
        return false;
    }
    static std::string leaf(const std::string& p) { const size_t at = p.rfind('\\'); return at == std::string::npos ? p : p.substr(at + 1); }
    static std::string parent(const std::string& p) { const size_t at = p.rfind('\\'); return at == std::string::npos ? std::string() : p.substr(0, at); }
    static bool match(const char* pat, const char* s) {
        if (*pat == '\0') return *s == '\0';
        if (*pat == '*') return match(pat + 1, s) || (*s && match(pat, s + 1));
        return *s && (*pat == '?' || *pat == *s) && match(pat + 1, s + 1);
    }
    void fill_find(const Node& n, const std::string& name, Host::FileCall& q) const {
        q.data.assign(320, 0);
        put(q.data, 0, n.attrs, 4); put(q.data, 4, filetime(n.mtime), 8); put(q.data, 12, filetime(n.atime), 8);
        put(q.data, 20, filetime(n.mtime), 8); put(q.data, 32, n.data.size(), 4);
        std::memcpy(q.data.data() + 44, name.c_str(), name.size() + 1);
    }

    void call(Host::FileCall& q) {
        using K = Host::FileCall::Kind;
        using O = Host::FileCall::Operation;
        ++host_calls;
        q.succeeded = false;
        q.error = 0;
        auto ok = [&q]() { q.succeeded = true; };
        auto err = [&q](uint32_t e) { q.error = e; };
        switch (q.kind) {
        case K::AttributesA: {
            const std::string key = full(q.path_a);
            auto it = nodes.find(key);
            if (q.operation == O::DeleteA) {
                if (it == nodes.end()) { err(2); return; }
                if (it->second.dir) { err(5); return; }
                ++mutations;
                nodes.erase(it);
                ok();
            } else if (q.operation == O::CreateDirectoryA) {
                if (it != nodes.end()) { err(183); return; }
                if (!nodes.count(parent(key))) { err(3); return; }
                ++mutations;
                add(key, true, "", 0);
                ok();
            } else {
                if (it == nodes.end()) { err(2); return; }
                const Node& n = it->second;
                if (q.args[1] == 1) {
                    q.data.assign(36, 0);
                    put(q.data, 0, n.attrs, 4); put(q.data, 4, filetime(n.mtime), 8); put(q.data, 12, filetime(n.atime), 8);
                    put(q.data, 20, filetime(n.mtime), 8); put(q.data, 32, n.data.size(), 4);
                }
                q.value = n.attrs;
                ok();
            }
            return;
        }
        case K::SetAttributesW: {
            std::string narrow;
            for (char16_t ch : q.path_w) narrow.push_back(static_cast<char>(ch));
            auto it = nodes.find(full(narrow));
            if (it == nodes.end()) { err(2); return; }
            ++mutations;
            it->second.attrs = q.args[0] | (it->second.dir ? 0x10u : 0u);
            ok();
            return;
        }
        case K::SetCurrentDirectoryW: {
            std::string narrow;
            for (char16_t ch : q.path_w) narrow.push_back(static_cast<char>(ch));
            auto it = nodes.find(full(narrow));
            if (it == nodes.end() || !it->second.dir) { err(2); return; }
            cwd = narrow;
            ok();
            return;
        }
        case K::RemoveDirectoryA: {
            const std::string key = full(q.path_a);
            auto it = nodes.find(key);
            if (it == nodes.end() || !it->second.dir) { err(2); return; }
            if (has_children(key)) { err(145); return; }
            ++mutations;
            nodes.erase(it);
            ok();
            return;
        }
        case K::CreateA: {
            const std::string key = full(q.path_a);
            const uint32_t disposition = q.args[2];
            auto it = nodes.find(key);
            const bool exists = it != nodes.end();
            if ((disposition == 3 || disposition == 5) && !exists) { err(2); q.value = UINT64_MAX; return; }
            if (disposition == 1 && exists) { err(80); q.value = UINT64_MAX; return; }
            if (!exists && !nodes.count(parent(key))) { err(3); q.value = UINT64_MAX; return; }
            if (disposition != 3) ++mutations;
            if (!exists) add(key, false, "", (q.args[3] & 1u) ? 1u : 0x80u);
            if (exists && (disposition == 2 || disposition == 5)) nodes[key].data.clear();
            const uint64_t h = ++serial;
            open_files[h] = key;
            positions[h] = 0;
            q.value = h;
            ok();
            return;
        }
        case K::Close:
            if (open_files.erase(q.handle)) { ++closes; ok(); } else { ++failed_closes; err(6); }
            return;
        case K::SeekEx: {
            if (!open_files.count(q.handle)) { err(6); return; }
            const int64_t size = static_cast<int64_t>(nodes[open_files[q.handle]].data.size());
            const int64_t base = q.method == 0 ? 0 : q.method == 1 ? positions[q.handle] : size;
            const int64_t at = base + q.distance;
            if (at < 0) { err(131); return; }
            positions[q.handle] = at;
            q.position = at;
            ok();
            return;
        }
        case K::SetTime: {
            if (!open_files.count(q.handle)) { err(6); return; }
            Node& n = nodes[open_files[q.handle]];
            auto read = [&q](size_t at) { uint64_t v = 0; for (unsigned i = 0; i < 8; ++i) v |= uint64_t(q.data[at + i]) << (8u * i); return static_cast<int64_t>(v / 10000000ull) - 11644473600ll; };
            ++mutations;
            if (q.args[1]) n.atime = read(8);
            if (q.args[2]) n.mtime = read(16);
            ok();
            return;
        }
        case K::Read: {
            if (!open_files.count(q.handle)) { err(6); return; }
            const std::string& data = nodes[open_files[q.handle]].data;
            const size_t at = static_cast<size_t>(positions[q.handle]);
            const size_t n = at >= data.size() ? 0u : std::min<size_t>(q.args[0], data.size() - at);
            q.data.assign(data.begin() + static_cast<std::ptrdiff_t>(std::min(at, data.size())), data.begin() + static_cast<std::ptrdiff_t>(std::min(at, data.size()) + n));
            q.args[1] = static_cast<uint32_t>(n);
            positions[q.handle] += static_cast<int64_t>(n);
            ok();
            return;
        }
        case K::Write: {
            if (!open_files.count(q.handle)) { err(6); return; }
            std::string& data = nodes[open_files[q.handle]].data;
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
            q.data.push_back(0);
            ok();
            return;
        case K::FindFirstA: {
            const std::string pattern = full(q.path_a), dir = parent(pattern), pat = leaf(pattern);
            Search s;
            for (const auto& item : nodes) if (parent(item.first) == dir && match(pat.c_str(), leaf(item.first).c_str())) s.names.push_back(item.first);
            if (s.names.empty()) { err(2); q.value = UINT64_MAX; return; }
            const uint64_t h = ++serial;
            searches[h] = s;
            searches[h].next = 1;
            fill_find(nodes[s.names[0]], leaf(s.names[0]), q);
            q.value = h;
            ok();
            return;
        }
        case K::FindNextA: {
            auto it = searches.find(q.handle);
            if (it == searches.end()) { err(6); return; }
            if (it->second.next >= it->second.names.size()) { err(18); return; }
            const std::string& name = it->second.names[it->second.next++];
            fill_find(nodes[name], leaf(name), q);
            ok();
            return;
        }
        case K::FindClose:
            if (searches.erase(q.handle)) ok(); else err(6);
            return;
        default:
            err(120);
            return;
        }
    }
};

struct Env {
    Memory mem; ThunkTable table; Host host; Registry reg;
    std::unique_ptr<Guest> guest; std::unique_ptr<Cpu> cpu;
    FakeFs fs;
    Env() {
        mem.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X);
        mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
        mem.map(kRo, 0x1000, PROT_R);
        table.capacity = 512;
        guest = std::make_unique<Guest>(mem, host, reg);
        guest->cur_teb = 0x1000;
        cpu = std::make_unique<Cpu>(mem, table);
        cpu->reg[ESP] = kStack;
        cpu->fs_base = 0x1000;
        host.file_call = [this](Host::FileCall& q) { fs.call(q); };
        host.destructive_file_guard = [this](const char* operation, const std::u16string& path) {
            std::string narrow;
            for (char16_t ch : path) narrow.push_back(static_cast<char>(ch));
            fs.guard_log.push_back(std::string(operation) + ":" + narrow);
            return fs.allow && (fs.deny_prefix.empty() || FakeFs::lower(narrow).rfind(fs.deny_prefix, 0) != 0);
        };
        fs.add("C:\\Game", true, "", 0);
        fs.add("C:\\Game\\a.txt", false, "hello world", 0x80);
        fs.add("C:\\Game\\ro.txt", false, "locked", 0x01);
        fs.add("C:\\Game\\run.exe", false, "MZ", 0x80);
        fs.add("C:\\Game\\sub", true, "", 0);
        fs.add("C:\\Game\\sub\\b.dat", false, "bb", 0x80);
        fs.add("C:\\protected", true, "", 0);
        fs.add("C:\\protected\\x.txt", false, "x", 0x80);
        guest->register_all();
        static_cast<void>(ext3::register_routes(*guest));
    }
};

struct Args {
    std::vector<uint32_t> v;
    Args& u(uint32_t x) { v.push_back(x); return *this; }
    Args& bits(uint64_t b) {
        v.push_back(static_cast<uint32_t>(b & 0xffffffffu));
        v.push_back(static_cast<uint32_t>(b >> 32));
        return *this;
    }
    Args& d(double x) {
        uint64_t b = 0;
        std::memcpy(&b, &x, sizeof b);
        return bits(b);
    }
};

// Runs a route with its arguments on the guest stack. The route must leave ESP, its argument slots and the dword just
// past them alone: the caller owns them (the thunk dispatcher pops them, not the handler).
static uint32_t call(Env& e, const char* name, const Args& a = Args()) {
    auto it = e.reg.map.find({"msvcrt.dll", Registry::key_sym(name)});
    CHECK(it != e.reg.map.end());
    if (it == e.reg.map.end()) return 0xdeadbeefu;
    const uint32_t esp = e.cpu->reg[ESP];
    for (size_t i = 0; i < a.v.size(); ++i) e.mem.w32(esp + 4u + 4u * static_cast<uint32_t>(i), a.v[i]);
    const uint32_t sentinel_at = esp + 4u + 4u * static_cast<uint32_t>(a.v.size());
    e.mem.w32(sentinel_at, 0xdeadbeefu);
    const uint32_t ret = it->second.fn(*e.cpu);
    CHECK(e.cpu->reg[ESP] == esp);
    CHECK(e.mem.r32(sentinel_at) == 0xdeadbeefu);
    for (size_t i = 0; i < a.v.size(); ++i) CHECK(e.mem.r32(esp + 4u + 4u * static_cast<uint32_t>(i)) == a.v[i]);
    return ret;
}

// A __thiscall member or host stub: ECX is `this`.
static uint32_t call_this(Env& e, const char* name, uint32_t self, const Args& a = Args()) {
    e.cpu->reg[ECX] = self;
    return call(e, name, a);
}

// Runs a vftable stub (found by address in the thunk table) with ECX = this.
static uint32_t call_stub(Env& e, uint32_t address, uint32_t self, const Args& a = Args()) {
    const Thunk* t = e.table.at(address);
    CHECK(t != nullptr);
    if (!t) return 0xdeadbeefu;
    const uint32_t esp = e.cpu->reg[ESP];
    for (size_t i = 0; i < a.v.size(); ++i) e.mem.w32(esp + 4u + 4u * static_cast<uint32_t>(i), a.v[i]);
    e.cpu->reg[ECX] = self;
    return t->fn(*e.cpu);
}

static void put_c(Env& e, uint32_t at, const char* s) { e.mem.write_bytes(at, s, static_cast<uint32_t>(std::strlen(s) + 1)); }
static std::string get_c(Env& e, uint32_t at) {
    std::string s;
    for (uint32_t i = 0; i < 4096; ++i) { const char ch = static_cast<char>(e.mem.r8(at + i)); if (!ch) break; s.push_back(ch); }
    return s;
}
static void put_w(Env& e, uint32_t at, const std::u16string& s) {
    for (size_t i = 0; i < s.size(); ++i) e.mem.w(at + 2u * static_cast<uint32_t>(i), static_cast<uint32_t>(s[i]), 2);
    e.mem.w(at + 2u * static_cast<uint32_t>(s.size()), 0u, 2);
}
static std::u16string get_w(Env& e, uint32_t at) {
    std::u16string s;
    for (uint32_t i = 0; i < 2048; ++i) { const uint32_t u = e.mem.r(at + 2u * i, 2); if (!u) break; s.push_back(static_cast<char16_t>(u)); }
    return s;
}
static double st0(Env& e) { return static_cast<double>(e.cpu->fpu.get(0)); }
static uint32_t err(Env& e) { return e.mem.r32(e.guest->errno_ptr); }
static void clear_err(Env& e) { e.mem.w32(e.guest->errno_ptr, 0); }
static int32_t s32(uint32_t v) { return static_cast<int32_t>(v); }
static std::string last_guard(Env& e) { return e.fs.guard_log.empty() ? std::string() : e.fs.guard_log.back(); }

// ---- registration ----

static void test_registration() {
    Env fresh_env;
    Env& e = fresh_env;
    CHECK(sizeof expected_routes / sizeof expected_routes[0] == 54 && sizeof expected_data / sizeof expected_data[0] == 2);
    std::set<std::string> names;
    for (const Expected& x : expected_routes) {
        CHECK(names.insert(x.name).second);
        auto it = e.reg.map.find({"msvcrt.dll", Registry::key_sym(x.name)});
        CHECK(it != e.reg.map.end());
        if (it == e.reg.map.end()) continue;
        CHECK(it->second.conv == x.conv);
        CHECK(it->second.argc == x.argc);
        CHECK(it->second.dll == "msvcrt.dll" && it->second.name == x.name);
    }
    for (const char* x : expected_data) { CHECK(names.insert(x).second); CHECK(e.reg.data.count({"msvcrt.dll", Registry::key_sym(x)}) == 1); }
    CHECK(names.size() == 56);
    const size_t routes = e.reg.map.size(), data = e.reg.data.size();
    const ext3::Report second = ext3::register_routes(*e.guest);
    CHECK(second.added == 0 && second.skipped == 56);
    CHECK(e.reg.map.size() == routes && e.reg.data.size() == data);
    register_msvcrt_ext3_routes(*e.guest);
    CHECK(e.reg.map.size() == routes && e.reg.data.size() == data);

    // The data cells are writable guest dwords with their initial values.
    const uint32_t winmajor = e.reg.data.at({"msvcrt.dll", "_winmajor"}), osver = e.reg.data.at({"msvcrt.dll", "_osver"});
    CHECK(winmajor != osver && e.mem.r32(winmajor) == 10u && e.mem.r32(osver) == 0x4A65u);
    // _osver and _winmajor agree with GetVersion(): major in the low byte, build in the high word.
    const uint32_t version = e.reg.map.at({"kernel32.dll", "getversion"}).fn(*e.cpu);
    CHECK((version & 0xffu) == e.mem.r32(winmajor) && (version >> 16) == e.mem.r32(osver));
    e.mem.w32(winmajor, 6u);
    CHECK(e.mem.r32(winmajor) == 6u);

    // On a blank registry every name is added; pre-bound routes and data stay untouched.
    Memory mem; ThunkTable table; Host host; Registry reg;
    mem.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X);
    mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    Guest g(mem, host, reg);
    g.cur_teb = 0x1000;
    const ext3::Report all = ext3::register_routes(g);
    CHECK(all.added == 56 && all.skipped == 0);
    reg.map.clear();
    reg.data.clear();
    reg.add("msvcrt.dll", "wcscmp", Conv::Cdecl, 2, [](Cpu&) -> uint32_t { return 0x77u; });
    reg.add_data("msvcrt.dll", "_winmajor", 0x1234u);
    const ext3::Report first = ext3::register_routes(g);
    CHECK(first.added == 54 && first.skipped == 2);
    CHECK(reg.data.at({"msvcrt.dll", "_winmajor"}) == 0x1234u);
    Cpu cpu(mem, table);
    cpu.reg[ESP] = kStack;
    CHECK(reg.map.at({"msvcrt.dll", "wcscmp"}).fn(cpu) == 0x77u);
    CHECK(reg.map.at({"msvcrt.dll", "wcscmp"}).argc == 2u);
}

// ---- C++ exception, type_info ----

static void test_exception(Env& e) {
    constexpr uint32_t kObj = kA, kObj2 = kB, kObj3 = kC, kText = kD, kCell = kD + 0x40;
    put_c(e, kText, "boom");
    e.mem.w32(kCell, kText);
    CHECK(call_this(e, "??0exception@@QAE@ABQBD@Z", kObj, Args().u(kCell)) == kObj);
    const uint32_t vtable = e.mem.r32(kObj), what = e.mem.r32(kObj + 4u);
    CHECK(vtable != 0u && what != 0u && what != kText && get_c(e, what) == "boom");
    CHECK(e.mem.r32(kObj + 8u) == 1u && e.guest->heap.size_of(what) != 0u);

    // The vftable holds the scalar deleting destructor and what.
    const Thunk* dtor_stub = e.table.at(e.mem.r32(vtable));
    const Thunk* what_stub = e.table.at(e.mem.r32(vtable + 4u));
    CHECK(dtor_stub && what_stub && dtor_stub->conv == Conv::Stdcall && dtor_stub->argc == 1u);
    CHECK(what_stub && what_stub->conv == Conv::Stdcall && what_stub->argc == 0u);
    CHECK(call_this(e, "?what@exception@@UBEPBDXZ", kObj) == what);
    CHECK(call_stub(e, e.mem.r32(vtable + 4u), kObj) == what);
    // A second constructor reuses the vftable instead of adding stubs.
    const size_t stubs = e.table.entries.size();
    CHECK(call_this(e, "??0exception@@QAE@ABQBD@Z", kObj2, Args().u(kCell)) == kObj2);
    CHECK(e.mem.r32(kObj2) == vtable && e.table.entries.size() == stubs);

    // Copy constructor duplicates an owned message and shares a borrowed one.
    CHECK(call_this(e, "??0exception@@QAE@ABV0@@Z", kObj3, Args().u(kObj)) == kObj3);
    CHECK(e.mem.r32(kObj3) == vtable && e.mem.r32(kObj3 + 4u) != what && get_c(e, e.mem.r32(kObj3 + 4u)) == "boom");
    CHECK(e.mem.r32(kObj3 + 8u) == 1u);
    e.mem.w32(kBuf, 0u); e.mem.w32(kBuf + 4u, kText); e.mem.w32(kBuf + 8u, 0u);  // borrowed message
    CHECK(call_this(e, "??0exception@@QAE@ABV0@@Z", kBuf + 0x20u, Args().u(kBuf)) == kBuf + 0x20u);
    CHECK(e.mem.r32(kBuf + 0x24u) == kText && e.mem.r32(kBuf + 0x28u) == 0u);

    // operator= releases the old message, copies the new one and returns this; self-assignment changes nothing.
    put_c(e, kText + 0x20u, "old");
    e.mem.w32(kCell, kText + 0x20u);
    CHECK(call_this(e, "??0exception@@QAE@ABQBD@Z", kObj2, Args().u(kCell)) == kObj2);
    const uint32_t old_what = e.mem.r32(kObj2 + 4u);
    CHECK(get_c(e, old_what) == "old");
    CHECK(call_this(e, "??4exception@@QAEAAV0@ABV0@@Z", kObj2, Args().u(kObj)) == kObj2);
    CHECK(e.guest->heap.size_of(old_what) == 0u || e.mem.r32(kObj2 + 4u) == old_what);  // freed, or recycled for the copy
    CHECK(get_c(e, e.mem.r32(kObj2 + 4u)) == "boom" && e.mem.r32(kObj2 + 4u) != what);
    const uint32_t kept = e.mem.r32(kObj2 + 4u);
    CHECK(call_this(e, "??4exception@@QAEAAV0@ABV0@@Z", kObj2, Args().u(kObj2)) == kObj2);
    CHECK(e.mem.r32(kObj2 + 4u) == kept && e.guest->heap.size_of(kept) != 0u);

    // The destructor frees an owned message and clears the fields; the deleting destructor also frees the object.
    CHECK(call_this(e, "??1exception@@UAE@XZ", kObj) == kObj);
    CHECK(e.guest->heap.size_of(what) == 0u && e.mem.r32(kObj + 4u) == 0u && e.mem.r32(kObj + 8u) == 0u);
    CHECK(call_this(e, "?what@exception@@UBEPBDXZ", kObj) != 0u);
    CHECK(get_c(e, call_this(e, "?what@exception@@UBEPBDXZ", kObj)) == "Unknown exception");
    CHECK(call_this(e, "??1exception@@UAE@XZ", kBuf + 0x20u) == kBuf + 0x20u && e.mem.r32(kBuf + 0x24u) == 0u);  // borrowed text is not freed
    CHECK(e.mem.r(kText, 1) == 'b');
    const uint32_t heap_obj = e.guest->heap.try_alloc(16);
    CHECK(heap_obj != 0u);
    e.mem.w32(kCell, kText);
    call_this(e, "??0exception@@QAE@ABQBD@Z", heap_obj, Args().u(kCell));
    const uint32_t heap_what = e.mem.r32(heap_obj + 4u);
    CHECK(call_stub(e, e.mem.r32(e.mem.r32(heap_obj)), heap_obj, Args().u(1)) == heap_obj);
    CHECK(e.guest->heap.size_of(heap_obj) == 0u && e.guest->heap.size_of(heap_what) == 0u);
    const uint32_t stack_obj = kObj;  // not a heap block: flag 1 must not free it
    call_this(e, "??0exception@@QAE@ABQBD@Z", stack_obj, Args().u(kCell));
    CHECK(call_stub(e, e.mem.r32(e.mem.r32(stack_obj)), stack_obj, Args().u(1)) == stack_obj);

    // A null message pointer or a null reference gives an object that answers "Unknown exception".
    e.mem.w32(kCell, 0u);
    CHECK(call_this(e, "??0exception@@QAE@ABQBD@Z", kObj, Args().u(kCell)) == kObj);
    CHECK(e.mem.r32(kObj + 4u) == 0u && e.mem.r32(kObj + 8u) == 0u);
    CHECK(get_c(e, call_this(e, "?what@exception@@UBEPBDXZ", kObj)) == "Unknown exception");
    CHECK(call_this(e, "??0exception@@QAE@ABQBD@Z", kObj, Args().u(0)) == kObj && e.mem.r32(kObj + 4u) == 0u);
    CHECK(call_this(e, "??0exception@@QAE@ABQBD@Z", kObj, Args().u(kUnmapped)) == kObj && e.mem.r32(kObj + 4u) == 0u);
    // An unreadable message fails with EINVAL and leaves no message.
    e.mem.w32(kCell, kUnmapped);
    clear_err(e);
    CHECK(call_this(e, "??0exception@@QAE@ABQBD@Z", kObj, Args().u(kCell)) == kObj);
    CHECK(err(e) == kEinval && e.mem.r32(kObj + 4u) == 0u && e.mem.r32(kObj + 8u) == 0u);

    // Bad `this` pointers fail with EINVAL and return `this` without a fault.
    for (uint32_t bad : {0u, kRo, kEnd - 8u, kUnmapped}) {
        clear_err(e);
        CHECK(call_this(e, "??0exception@@QAE@ABQBD@Z", bad, Args().u(kCell)) == bad && err(e) == kEinval);
        clear_err(e);
        CHECK(call_this(e, "??0exception@@QAE@ABV0@@Z", bad, Args().u(kObj)) == bad && err(e) == kEinval);
        clear_err(e);
        CHECK(call_this(e, "??4exception@@QAEAAV0@ABV0@@Z", bad, Args().u(kObj)) == bad && err(e) == kEinval);
        CHECK(call_this(e, "??1exception@@UAE@XZ", bad) == bad);
        CHECK(get_c(e, call_this(e, "?what@exception@@UBEPBDXZ", bad)) == "Unknown exception");
    }
    clear_err(e);
    CHECK(call_this(e, "??4exception@@QAEAAV0@ABV0@@Z", kObj, Args().u(kUnmapped)) == kObj && err(e) == kEinval);
    CHECK(call_this(e, "??0exception@@QAE@ABV0@@Z", kObj, Args().u(kUnmapped)) == kObj && e.mem.r32(kObj + 4u) == 0u);

    // type_info's destructor does nothing and returns this.
    CHECK(call_this(e, "??1type_info@@UAE@XZ", 0x1234u) == 0x1234u);
}

static void test_exception_table_full() {
    Env e;
    e.table.capacity = 1;  // one slot, already taken: no room for the vftable stubs
    e.table.add(e.reg.map.begin()->second);
    e.mem.w32(kD, kD + 0x20u);
    put_c(e, kD + 0x20u, "x");
    clear_err(e);
    CHECK(call_this(e, "??0exception@@QAE@ABQBD@Z", kA, Args().u(kD)) == kA);
    CHECK(e.mem.r32(kA) == 0u && err(e) == kEnomem);
    CHECK(get_c(e, e.mem.r32(kA + 4u)) == "x");  // the message is still kept
    CHECK(e.table.entries.size() == static_cast<size_t>(e.table.capacity));
}

// ---- _CxxThrowException ----

struct Asm {
    std::vector<uint8_t> b;
    Asm& op(std::initializer_list<uint8_t> v) { b.insert(b.end(), v); return *this; }
    Asm& imm(uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(static_cast<uint8_t>(v >> (8 * i))); return *this; }
};

static void test_throw() {
    Env e;
    // Handler: records the EXCEPTION_RECORD (code, flags, count, three parameters) at kData, declines.
    Asm h;
    h.op({0x8B, 0x44, 0x24, 0x04});
    const uint8_t offsets[6] = {0x00, 0x04, 0x10, 0x14, 0x18, 0x1C};
    for (unsigned i = 0; i < 6; ++i) {
        if (offsets[i] == 0) h.op({0x8B, 0x08}); else h.op({0x8B, 0x48, offsets[i]});
        h.op({0x89, 0x0D}).imm(kData + 4u * i);
    }
    h.op({0xB8}).imm(1u).op({0xC3});  // mov eax, ExceptionContinueSearch; ret
    e.mem.write_bytes(kCode, h.b.data(), static_cast<uint32_t>(h.b.size()));
    const uint32_t frame = kData + 0x100u;
    e.mem.w32(frame, 0xffffffffu);
    e.mem.w32(frame + 4u, kCode);
    e.mem.w32(0x1000, frame);
    const uint32_t stub = e.table.add(e.reg.map.at({"msvcrt.dll", Registry::key_sym("_CxxThrowException")}));
    Asm caller;
    caller.op({0x68}).imm(0x1234u).op({0x68}).imm(0x5678u).op({0xB8}).imm(stub).op({0xFF, 0xD0, 0xC3});
    e.mem.write_bytes(kCode + 0x100u, caller.b.data(), static_cast<uint32_t>(caller.b.size()));
    for (uint32_t i = 0; i < 6u; ++i) e.mem.w32(kData + 4u * i, 0xaaaaaaaau);
    bool threw = false;
    std::string message;
    try { e.cpu->call(kCode + 0x100u, {}); }
    catch (const Fault& f) { threw = f.kind == FaultKind::Unsupported; message = f.what(); }
    CHECK(threw && message.find("C++ exception") != std::string::npos);
    CHECK(e.mem.r32(kData) == kThrowCode);            // ExceptionCode
    CHECK(e.mem.r32(kData + 4u) == 1u);               // EXCEPTION_NONCONTINUABLE
    CHECK(e.mem.r32(kData + 8u) == 3u);               // three parameters
    CHECK(e.mem.r32(kData + 12u) == 0x19930520u);     // magic
    CHECK(e.mem.r32(kData + 16u) == 0x5678u);         // exception object (first argument)
    CHECK(e.mem.r32(kData + 20u) == 0x1234u);         // throw info (second argument)
    CHECK(e.cpu->call_entry_esps.empty() && e.cpu->seh_frames.empty());

    // No handler at all: the same fault, nothing is recorded.
    e.mem.w32(0x1000, 0xffffffffu);
    for (uint32_t i = 0; i < 6u; ++i) e.mem.w32(kData + 4u * i, 0xaaaaaaaau);
    threw = false;
    try { e.cpu->call(kCode + 0x100u, {}); } catch (const Fault& f) { threw = f.kind == FaultKind::Unsupported; }
    CHECK(threw && e.mem.r32(kData) == 0xaaaaaaaau);

    // A handler that tries to continue the noncontinuable exception ends in a fault as well.
    Asm cont;
    cont.op({0x31, 0xC0, 0xC3});  // xor eax, eax: ExceptionContinueExecution
    e.mem.write_bytes(kCode + 0x200u, cont.b.data(), static_cast<uint32_t>(cont.b.size()));
    e.mem.w32(frame + 4u, kCode + 0x200u);
    e.mem.w32(0x1000, frame);
    threw = false;
    message.clear();
    try { e.cpu->call(kCode + 0x100u, {}); } catch (const Fault& f) { threw = true; message = f.what(); }
    CHECK(threw && message.find("0xC0000025") != std::string::npos);
    CHECK(e.cpu->call_entry_esps.empty() && e.cpu->seh_frames.empty());
}

// ---- x87 intrinsics ----

static void test_ci(Env& e) {
    struct Fn { const char* name; double (*fn)(double); };
    const Fn fns[3] = {{"_CIcosh", [](double v) { return std::cosh(v); }},
                       {"_CIsinh", [](double v) { return std::sinh(v); }},
                       {"_CItanh", [](double v) { return std::tanh(v); }}};
    for (const Fn& f : fns) {
        for (double x : {0.0, 0.5, -1.25, 3.0, 700.0}) {
            e.cpu->fpu.init();
            e.cpu->fpu.push(static_cast<Wide>(x));
            e.cpu->reg[EAX] = 0xcafe0001u;
            CHECK(call(e, f.name) == 0xcafe0001u);  // EAX is not part of the result
            NEAR(st0(e), f.fn(x));
            e.cpu->fpu.pop();
            CHECK(e.cpu->fpu.is_empty(0));  // replaced in place: the depth did not change
        }
        // An empty x87 stack yields a quiet NaN, as the other _CI routes do.
        e.cpu->fpu.init();
        e.cpu->reg[EAX] = 0x1234u;
        CHECK(call(e, f.name) == 0x1234u);
        CHECK(!e.cpu->fpu.is_empty(0) && std::isnan(st0(e)));
        e.cpu->fpu.pop();
    }
    e.cpu->fpu.init();
    e.cpu->fpu.push(static_cast<Wide>(1000.0));
    call(e, "_CIcosh");
    CHECK(std::isinf(st0(e)));
    e.cpu->fpu.init();
}

// ---- wide filesystem ----

static void test_wide_paths(Env& e) {
    // _waccess
    put_w(e, kA, u"a.txt");
    CHECK(call(e, "_waccess", Args().u(kA).u(0)) == 0u);
    CHECK(call(e, "_waccess", Args().u(kA).u(6)) == 0u);
    put_w(e, kA, u"nope.txt");
    clear_err(e);
    CHECK(call(e, "_waccess", Args().u(kA).u(0)) == kFail && err(e) == kEnoent);
    put_w(e, kA, u"ro.txt");
    clear_err(e);
    CHECK(call(e, "_waccess", Args().u(kA).u(2)) == kFail && err(e) == kEacces);
    CHECK(call(e, "_waccess", Args().u(kA).u(4)) == 0u);
    clear_err(e);
    CHECK(call(e, "_waccess", Args().u(kA).u(8)) == kFail && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "_waccess", Args().u(0).u(0)) == kFail && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "_waccess", Args().u(kUnmapped).u(0)) == kFail && err(e) == kEinval);
    put_w(e, kA, u"a\u0100");
    clear_err(e);
    CHECK(call(e, "_waccess", Args().u(kA).u(0)) == kFail && err(e) == kEinval);
    put_w(e, kA, u"");
    clear_err(e);
    CHECK(call(e, "_waccess", Args().u(kA).u(0)) == kFail && err(e) == kEnoent);
    put_w(e, kA, std::u16string(259, u'a'));
    clear_err(e);
    CHECK(call(e, "_waccess", Args().u(kA).u(0)) == kFail && err(e) == kEnoent);  // 259 characters: read, then not found
    put_w(e, kA, std::u16string(260, u'a'));
    const int before = e.fs.host_calls;
    clear_err(e);
    CHECK(call(e, "_waccess", Args().u(kA).u(0)) == kFail && err(e) == kEnoent && e.fs.host_calls == before);  // too long: no host call
    // The argument slot is restored: call() verifies that every argument slot is unchanged after the route.
    put_w(e, kA, u"a.txt");
    CHECK(call(e, "_waccess", Args().u(kA).u(0)) == 0u);

    // _wstat
    put_w(e, kA, u"a.txt");
    CHECK(call(e, "_wstat", Args().u(kA).u(kStat)) == 0u);
    CHECK(e.mem.r32(kStat + 20u) == 11u && e.mem.r(kStat + 6u, 2) == 0x8180u);
    put_w(e, kA, u"sub");
    CHECK(call(e, "_wstat", Args().u(kA).u(kStat)) == 0u && (e.mem.r(kStat + 6u, 2) & 0x4000u) != 0u);
    put_w(e, kA, u"nope");
    clear_err(e);
    CHECK(call(e, "_wstat", Args().u(kA).u(kStat)) == kFail && err(e) == kEnoent);
    put_w(e, kA, u"a.txt");
    clear_err(e);
    CHECK(call(e, "_wstat", Args().u(kA).u(kRo)) == kFail && err(e) == kEinval);

    // _wchdir changes the host current directory only to an existing directory.
    put_w(e, kA, u"C:\\Game\\sub");
    CHECK(call(e, "_wchdir", Args().u(kA)) == 0u && e.fs.cwd == "C:\\Game\\sub");
    e.fs.cwd = "C:\\Game";
    put_w(e, kA, u"C:\\Game\\missing");
    clear_err(e);
    CHECK(call(e, "_wchdir", Args().u(kA)) == kFail && err(e) == kEnoent && e.fs.cwd == "C:\\Game");
    CHECK(call(e, "_wchdir", Args().u(0)) == kFail);

    // _wfullpath
    put_w(e, kA, u"sub\\..\\a.txt");
    CHECK(call(e, "_wfullpath", Args().u(kOut).u(kA).u(260)) == kOut && get_w(e, kOut) == u"C:\\Game\\a.txt");
    clear_err(e);
    CHECK(call(e, "_wfullpath", Args().u(kOut).u(kA).u(5)) == 0u && err(e) == kErange);
    const uint32_t alloc = call(e, "_wfullpath", Args().u(0).u(kA).u(0));
    CHECK(alloc != 0u && e.guest->heap.size_of(alloc) != 0u && get_w(e, alloc) == u"C:\\Game\\a.txt");
    CHECK(call(e, "_wfullpath", Args().u(kOut).u(0).u(260)) == kOut && get_w(e, kOut) == u"C:\\Game");
    put_w(e, kA, u"/x");
    CHECK(call(e, "_wfullpath", Args().u(kOut).u(kA).u(260)) == kOut && get_w(e, kOut) == u"C:\\x");
    put_w(e, kA, u"\u0100");
    clear_err(e);
    CHECK(call(e, "_wfullpath", Args().u(kOut).u(kA).u(260)) == 0u && err(e) == kEinval);
    put_w(e, kA, u"a");
    clear_err(e);
    CHECK(call(e, "_wfullpath", Args().u(kRo).u(kA).u(260)) == 0u && err(e) == kEinval);
    CHECK(call(e, "_wfullpath", Args().u(kEnd - 4u).u(kA).u(260)) == 0u);  // 4 bytes left, 9 characters needed

    // _wfindfirst, _wfindnext and the shared _findclose
    put_w(e, kA, u"*.txt");
    const uint32_t handle = call(e, "_wfindfirst", Args().u(kA).u(kFind));
    CHECK(handle >= 0x100u && handle != kFail);
    CHECK(e.mem.r32(kFind) == 0x80u && e.mem.r32(kFind + 12u) == 1000000200u && e.mem.r32(kFind + 16u) == 11u);
    CHECK(get_w(e, kFind + 20u) == u"a.txt");
    CHECK(call(e, "_wfindnext", Args().u(handle).u(kFind)) == 0u && get_w(e, kFind + 20u) == u"ro.txt");
    CHECK(e.mem.r32(kFind) == 0x01u);
    clear_err(e);
    CHECK(call(e, "_wfindnext", Args().u(handle).u(kFind)) == kFail && err(e) == kEnoent);
    CHECK(call(e, "_findclose", Args().u(handle)) == 0u && e.fs.searches.empty());
    clear_err(e);
    CHECK(call(e, "_wfindnext", Args().u(handle).u(kFind)) == kFail && err(e) == kEinval);
    put_w(e, kA, u"*.zzz");
    clear_err(e);
    CHECK(call(e, "_wfindfirst", Args().u(kA).u(kFind)) == kFail && err(e) == kEnoent);
    put_w(e, kA, u"*.txt");
    clear_err(e);
    CHECK(call(e, "_wfindfirst", Args().u(kA).u(kRo)) == kFail && err(e) == kEinval && e.fs.searches.empty());
    CHECK(call(e, "_wfindfirst", Args().u(kA).u(kEnd - 100u)) == kFail && e.fs.searches.empty());  // 540 bytes do not fit
    std::vector<uint32_t> handles;
    for (int i = 0; i < 32; ++i) { handles.push_back(call(e, "_wfindfirst", Args().u(kA).u(kFind))); CHECK(handles.back() != kFail); }
    clear_err(e);
    CHECK(call(e, "_wfindfirst", Args().u(kA).u(kFind)) == kFail && err(e) == 24u);
    for (uint32_t h : handles) CHECK(call(e, "_findclose", Args().u(h)) == 0u);
    CHECK(e.fs.searches.empty());

    // _wputenv
    put_w(e, kA, u"EXT3_VAR=value");
    CHECK(call(e, "_wputenv", Args().u(kA)) == 0u);
    CHECK(e.guest->guest_environment.count("ext3_var") == 1 && e.guest->guest_environment["ext3_var"] == "value");
    put_w(e, kA, u"EXT3_VAR=");
    CHECK(call(e, "_wputenv", Args().u(kA)) == 0u && e.guest->guest_environment.count("ext3_var") == 0);
    put_w(e, kA, u"novalue");
    clear_err(e);
    CHECK(call(e, "_wputenv", Args().u(kA)) == kFail && err(e) == kEinval);
    put_w(e, kA, u"K=\u0100");
    clear_err(e);
    CHECK(call(e, "_wputenv", Args().u(kA)) == kFail && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "_wputenv", Args().u(0)) == kFail && err(e) == kEinval);
}

static void test_wide_mutations(Env& e) {
    e.fs.add("C:\\Game\\del1.txt", false, "1", 0x80);
    e.fs.add("C:\\Game\\del2.txt", false, "2", 0x80);
    e.fs.add("C:\\Game\\over.txt", false, "zzz", 0x80);
    e.fs.deny_prefix = "c:\\protected";

    // _wmkdir and _wrmdir: the guard sees the absolute path.
    put_w(e, kA, u"newdir");
    CHECK(call(e, "_wmkdir", Args().u(kA)) == 0u && e.fs.nodes.count("c:\\game\\newdir") == 1);
    CHECK(last_guard(e) == "_wmkdir:C:\\Game\\newdir");
    clear_err(e);
    CHECK(call(e, "_wmkdir", Args().u(kA)) == kFail && err(e) == kEexist);
    CHECK(call(e, "_wrmdir", Args().u(kA)) == 0u && e.fs.nodes.count("c:\\game\\newdir") == 0);
    CHECK(last_guard(e) == "_wrmdir:C:\\Game\\newdir");
    put_w(e, kA, u"sub");
    clear_err(e);
    CHECK(call(e, "_wrmdir", Args().u(kA)) == kFail && err(e) == kEnotempty);
    put_w(e, kA, u"..\\protected\\new");
    int mutations = e.fs.mutations;
    clear_err(e);
    CHECK(call(e, "_wmkdir", Args().u(kA)) == kFail && err(e) == kEacces);
    CHECK(last_guard(e) == "_wmkdir:C:\\protected\\new" && e.fs.mutations == mutations && !e.fs.nodes.count("c:\\protected\\new"));
    put_w(e, kA, u"C:\\protected\\sub\\..\\.");
    clear_err(e);
    CHECK(call(e, "_wrmdir", Args().u(kA)) == kFail && err(e) == kEacces && last_guard(e) == "_wrmdir:C:\\protected");
    CHECK(e.fs.nodes.count("c:\\protected") == 1);

    // _wremove and _wunlink
    put_w(e, kA, u"del1.txt");
    CHECK(call(e, "_wremove", Args().u(kA)) == 0u && !e.fs.nodes.count("c:\\game\\del1.txt") && last_guard(e) == "_wremove:C:\\Game\\del1.txt");
    put_w(e, kA, u".\\del2.txt");
    CHECK(call(e, "_wunlink", Args().u(kA)) == 0u && !e.fs.nodes.count("c:\\game\\del2.txt") && last_guard(e) == "_wunlink:C:\\Game\\del2.txt");
    put_w(e, kA, u"del2.txt");
    clear_err(e);
    CHECK(call(e, "_wunlink", Args().u(kA)) == kFail && err(e) == kEnoent);
    put_w(e, kA, u"sub");
    clear_err(e);
    CHECK(call(e, "_wremove", Args().u(kA)) == kFail && err(e) == kEacces);  // the host refuses a directory
    put_w(e, kA, u"..\\protected\\x.txt");
    mutations = e.fs.mutations;
    for (const char* name : {"_wremove", "_wunlink"}) {
        clear_err(e);
        CHECK(call(e, name, Args().u(kA)) == kFail && err(e) == kEacces);
        CHECK(e.fs.nodes.count("c:\\protected\\x.txt") == 1 && e.fs.mutations == mutations);
    }
    CHECK(last_guard(e) == "_wunlink:C:\\protected\\x.txt");

    // _wchmod: _S_IWRITE clears and _S_IREAD alone sets the read-only attribute.
    put_w(e, kA, u"a.txt");
    CHECK(call(e, "_wchmod", Args().u(kA).u(0x100)) == 0u && e.fs.nodes["c:\\game\\a.txt"].attrs == 0x01u);
    CHECK(last_guard(e) == "_wchmod:C:\\Game\\a.txt");
    CHECK(call(e, "_wchmod", Args().u(kA).u(0x180)) == 0u && e.fs.nodes["c:\\game\\a.txt"].attrs == 0x80u);
    CHECK(call(e, "_wchmod", Args().u(kA).u(0x80)) == 0u && e.fs.nodes["c:\\game\\a.txt"].attrs == 0x80u);
    put_w(e, kB, u"sub");
    CHECK(call(e, "_wchmod", Args().u(kB).u(0x100)) == 0u && e.fs.nodes["c:\\game\\sub"].attrs == 0x11u);
    size_t guards = e.fs.guard_log.size();
    clear_err(e);
    CHECK(call(e, "_wchmod", Args().u(kA).u(0x1)) == kFail && err(e) == kEinval && e.fs.guard_log.size() == guards);
    put_w(e, kB, u"..\\protected\\x.txt");
    mutations = e.fs.mutations;
    clear_err(e);
    CHECK(call(e, "_wchmod", Args().u(kB).u(0x100)) == kFail && err(e) == kEacces);
    CHECK(e.fs.nodes["c:\\protected\\x.txt"].attrs == 0x80u && e.fs.mutations == mutations && last_guard(e) == "_wchmod:C:\\protected\\x.txt");
    put_w(e, kB, u"nope.txt");
    clear_err(e);
    CHECK(call(e, "_wchmod", Args().u(kB).u(0x100)) == kFail && err(e) == kEnoent);

    // _wutime
    put_w(e, kA, u"a.txt");
    e.mem.w32(kTm, 1000u);
    e.mem.w32(kTm + 4u, 2000u);
    CHECK(call(e, "_wutime", Args().u(kA).u(kTm)) == 0u);
    CHECK(e.fs.nodes["c:\\game\\a.txt"].atime == 1000 && e.fs.nodes["c:\\game\\a.txt"].mtime == 2000 && last_guard(e) == "_wutime:C:\\Game\\a.txt");
    CHECK(call(e, "_wutime", Args().u(kA).u(0)) == 0u && e.fs.nodes["c:\\game\\a.txt"].mtime > 1000000000);
    e.mem.w32(kTm, 5u);
    e.mem.w32(kTm + 4u, 6u);
    put_w(e, kB, u"..\\protected\\x.txt");
    mutations = e.fs.mutations;
    clear_err(e);
    CHECK(call(e, "_wutime", Args().u(kB).u(kTm)) == kFail && err(e) == kEacces);
    CHECK(e.fs.nodes["c:\\protected\\x.txt"].mtime == 1000000200 && e.fs.mutations == mutations);
    e.mem.w32(kTm, 0xffffffffu);
    guards = e.fs.guard_log.size();
    clear_err(e);
    CHECK(call(e, "_wutime", Args().u(kA).u(kTm)) == kFail && err(e) == kEinval && e.fs.guard_log.size() == guards);
    clear_err(e);
    CHECK(call(e, "_wutime", Args().u(kA).u(kUnmapped)) == kFail && err(e) == kEinval);
    put_w(e, kB, u"nope.txt");
    e.mem.w32(kTm, 5u);
    clear_err(e);
    CHECK(call(e, "_wutime", Args().u(kB).u(kTm)) == kFail && err(e) == kEnoent);

    // _wfreopen: the guard decides a write mode; no FILE layer, so it ends with ENOENT like fopen.
    const uint32_t out_stream = e.guest->file_ptr(1), in_stream = e.guest->file_ptr(0);
    put_w(e, kA, u"out.txt");
    put_w(e, kB, u"w");
    guards = e.fs.guard_log.size();
    clear_err(e);
    CHECK(call(e, "_wfreopen", Args().u(kA).u(kB).u(out_stream)) == 0u && err(e) == kEnoent);
    CHECK(e.fs.guard_log.size() == guards + 1u && last_guard(e) == "_wfreopen:C:\\Game\\out.txt");
    put_w(e, kB, u"r");
    guards = e.fs.guard_log.size();
    clear_err(e);
    CHECK(call(e, "_wfreopen", Args().u(kA).u(kB).u(in_stream)) == 0u && err(e) == kEnoent && e.fs.guard_log.size() == guards);
    put_w(e, kA, u"..\\protected\\y.txt");
    put_w(e, kB, u"a+");
    clear_err(e);
    CHECK(call(e, "_wfreopen", Args().u(kA).u(kB).u(out_stream)) == 0u && err(e) == kEacces);
    CHECK(last_guard(e) == "_wfreopen:C:\\protected\\y.txt");
    clear_err(e);
    CHECK(call(e, "_wfreopen", Args().u(kA).u(kB).u(0x1234)) == 0u && err(e) == kEbadf);
    clear_err(e);
    CHECK(call(e, "_wfreopen", Args().u(kA).u(0).u(out_stream)) == 0u && err(e) == kEinval);
    put_w(e, kB, u"w\u0100");
    clear_err(e);
    CHECK(call(e, "_wfreopen", Args().u(kA).u(kB).u(out_stream)) == 0u && err(e) == kEinval);

    // No guard at all fails closed with EACCES for every mutation, before any host mutation.
    const auto saved_guard = e.host.destructive_file_guard;
    e.host.destructive_file_guard = nullptr;
    mutations = e.fs.mutations;
    put_w(e, kA, u"a.txt");
    put_w(e, kB, u"w");
    e.mem.w32(kTm, 5u);
    e.mem.w32(kTm + 4u, 6u);
    struct Case { const char* name; Args args; };
    const Case cases[] = {
        {"_wmkdir", Args().u(kA)}, {"_wrmdir", Args().u(kA)}, {"_wremove", Args().u(kA)}, {"_wunlink", Args().u(kA)},
        {"_wchmod", Args().u(kA).u(0x100)}, {"_wutime", Args().u(kA).u(kTm)},
        {"_wopen", Args().u(kA).u(0x1).u(0x80)}, {"_wcreat", Args().u(kA).u(0x80)},
        {"_wfreopen", Args().u(kA).u(kB).u(out_stream)}};
    for (const Case& cs : cases) {
        clear_err(e);
        const uint32_t r = call(e, cs.name, cs.args);
        CHECK((r == kFail || r == 0u) && err(e) == kEacces);
    }
    CHECK(e.fs.mutations == mutations && e.fs.nodes.count("c:\\game\\a.txt") == 1);
    // Read-only calls keep working without a guard.
    CHECK(call(e, "_waccess", Args().u(kA).u(0)) == 0u);
    put_w(e, kA, u"a.txt");
    const uint32_t ro_fd = call(e, "_wopen", Args().u(kA).u(0x8000).u(0));
    CHECK(ro_fd >= 3u && ro_fd != kFail);
    CHECK(msvcrt_ext2_close(*e.guest, *e.cpu, s32(ro_fd)).value_or(-9) == 0);
    e.host.destructive_file_guard = saved_guard;
    e.fs.deny_prefix.clear();
}

static void test_wide_open(Env& e) {
    e.fs.add("C:\\Game\\over.txt", false, "zzz", 0x80);
    // Read access needs no guard and shares the descriptor table of x86_msvcrt_ext2.h.
    put_w(e, kA, u"a.txt");
    size_t guards = e.fs.guard_log.size();
    const uint32_t rfd = call(e, "_wopen", Args().u(kA).u(0x8000).u(0));
    CHECK(rfd >= 3u && rfd != kFail && e.fs.guard_log.size() == guards);
    const auto got = msvcrt_ext2_read(*e.guest, *e.cpu, s32(rfd), kOut, 5);
    CHECK(got.has_value() && *got == 5 && std::memcmp(e.mem.read_bytes(kOut, 5).data(), "hello", 5) == 0);
    clear_err(e);
    CHECK(msvcrt_ext2_write(*e.guest, *e.cpu, s32(rfd), kOut, 1).value_or(0) == -1 && err(e) == kEbadf);
    CHECK(msvcrt_ext2_close(*e.guest, *e.cpu, s32(rfd)).value_or(-9) == 0);
    CHECK(!msvcrt_ext2_close(*e.guest, *e.cpu, s32(rfd)).has_value());

    // Write intent: the guard sees the absolute path before the host is touched.
    put_w(e, kA, u"new.bin");
    guards = e.fs.guard_log.size();
    const uint32_t wfd = call(e, "_wopen", Args().u(kA).u(0x1 | 0x100 | 0x8000).u(0x80));
    CHECK(wfd >= 3u && wfd != kFail && e.fs.guard_log.size() == guards + 1u && last_guard(e) == "_wopen:C:\\Game\\new.bin");
    e.mem.write_bytes(kOut, "abc", 3);
    CHECK(msvcrt_ext2_write(*e.guest, *e.cpu, s32(wfd), kOut, 3).value_or(0) == 3);
    CHECK(e.fs.nodes["c:\\game\\new.bin"].data == "abc");
    CHECK(msvcrt_ext2_close(*e.guest, *e.cpu, s32(wfd)).value_or(-9) == 0);
    put_w(e, kA, u"a.txt");
    const uint32_t pfd = call(e, "_wopen", Args().u(kA).u(0x1 | 0x8).u(0));  // append counts as write intent
    CHECK(pfd != kFail && last_guard(e) == "_wopen:C:\\Game\\a.txt");
    CHECK(msvcrt_ext2_close(*e.guest, *e.cpu, s32(pfd)).value_or(-9) == 0);
    put_w(e, kA, u"over.txt");
    const uint32_t tfd = call(e, "_wopen", Args().u(kA).u(0x1 | 0x200).u(0));  // truncate counts too
    CHECK(tfd != kFail && e.fs.nodes["c:\\game\\over.txt"].data.empty() && last_guard(e) == "_wopen:C:\\Game\\over.txt");
    CHECK(msvcrt_ext2_close(*e.guest, *e.cpu, s32(tfd)).value_or(-9) == 0);

    // _wcreat is O_CREAT | O_TRUNC | O_RDWR.
    put_w(e, kA, u"made.txt");
    const uint32_t cfd = call(e, "_wcreat", Args().u(kA).u(0x80));
    CHECK(cfd >= 3u && cfd != kFail && last_guard(e) == "_wcreat:C:\\Game\\made.txt" && e.fs.nodes.count("c:\\game\\made.txt") == 1);
    CHECK(msvcrt_ext2_write(*e.guest, *e.cpu, s32(cfd), kOut, 3).value_or(0) == 3);
    CHECK(msvcrt_ext2_read(*e.guest, *e.cpu, s32(cfd), kBuf, 3).has_value());
    CHECK(msvcrt_ext2_close(*e.guest, *e.cpu, s32(cfd)).value_or(-9) == 0);
    e.fs.add("C:\\Game\\again.txt", false, "zzz", 0x80);
    put_w(e, kA, u"again.txt");
    const uint32_t afd = call(e, "_wcreat", Args().u(kA).u(0x80));
    CHECK(afd != kFail && e.fs.nodes["c:\\game\\again.txt"].data.empty());
    CHECK(msvcrt_ext2_close(*e.guest, *e.cpu, s32(afd)).value_or(-9) == 0);
    put_w(e, kA, u"roc.txt");
    const uint32_t rofd = call(e, "_wcreat", Args().u(kA).u(0x100));  // no _S_IWRITE: created read-only
    CHECK(rofd != kFail && e.fs.nodes["c:\\game\\roc.txt"].attrs == 0x01u);
    CHECK(msvcrt_ext2_close(*e.guest, *e.cpu, s32(rofd)).value_or(-9) == 0);

    // Guard refusals leave the host untouched, also through a traversal.
    e.fs.deny_prefix = "c:\\protected";
    const int mutations = e.fs.mutations;
    for (const char16_t* text : {u"C:\\protected\\y.txt", u"..\\protected\\y.txt", u"sub\\..\\..\\protected\\y.txt"}) {
        put_w(e, kA, text);
        clear_err(e);
        CHECK(call(e, "_wopen", Args().u(kA).u(0x1 | 0x100).u(0x80)) == kFail && err(e) == kEacces);
        CHECK(last_guard(e) == "_wopen:C:\\protected\\y.txt");
        clear_err(e);
        CHECK(call(e, "_wcreat", Args().u(kA).u(0x80)) == kFail && err(e) == kEacces);
        CHECK(last_guard(e) == "_wcreat:C:\\protected\\y.txt");
    }
    CHECK(e.fs.mutations == mutations && !e.fs.nodes.count("c:\\protected\\y.txt"));
    e.fs.deny_prefix.clear();
    e.fs.allow = false;
    put_w(e, kA, u"denied.txt");
    clear_err(e);
    CHECK(call(e, "_wcreat", Args().u(kA).u(0x80)) == kFail && err(e) == kEacces && !e.fs.nodes.count("c:\\game\\denied.txt"));
    e.fs.allow = true;

    // Errors from the host and bad arguments.
    put_w(e, kA, u"missing.txt");
    clear_err(e);
    CHECK(call(e, "_wopen", Args().u(kA).u(0).u(0)) == kFail && err(e) == kEnoent);
    put_w(e, kA, u"a.txt");
    clear_err(e);
    CHECK(call(e, "_wopen", Args().u(kA).u(3).u(0)) == kFail && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "_wopen", Args().u(kA).u(0x2000).u(0)) == kFail && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "_wopen", Args().u(0).u(0).u(0)) == kFail && err(e) == kEinval);
    CHECK(call(e, "_wcreat", Args().u(kUnmapped).u(0x80)) == kFail);
    put_w(e, kA, u"a.txt");
    clear_err(e);
    CHECK(call(e, "_wopen", Args().u(kA).u(0x1 | 0x100 | 0x400).u(0x80)) == kFail && err(e) == kEexist);  // O_EXCL

    // The table holds 32 descriptors; the 33rd open fails and a close frees a slot.
    std::vector<uint32_t> fds;
    clear_err(e);
    for (int i = 0; i < 40; ++i) {
        const uint32_t fd = call(e, "_wopen", Args().u(kA).u(0x8000).u(0));
        if (fd == kFail) break;
        fds.push_back(fd);
    }
    CHECK(fds.size() == 32u && err(e) == 24u);  // every earlier descriptor was closed
    for (uint32_t fd : fds) CHECK(msvcrt_ext2_close(*e.guest, *e.cpu, s32(fd)).value_or(-9) == 0);
    const uint32_t again = call(e, "_wopen", Args().u(kA).u(0x8000).u(0));
    CHECK(again != kFail && msvcrt_ext2_close(*e.guest, *e.cpu, s32(again)).value_or(-9) == 0);
}

static void test_wide_spawn(Env& e) {
    put_w(e, kA, u"helper.exe");
    e.mem.w32(kB, kA);
    e.mem.w32(kB + 4u, 0u);
    e.mem.w32(kC, 0u);
    const int calls = e.fs.host_calls;
    const size_t guards = e.fs.guard_log.size();
    for (const Expected& x : expected_routes) {
        if (std::strncmp(x.name, "_wspawn", 7) != 0) continue;
        Args args;
        args.u(0).u(kA).u(kB);  // mode, command, argv
        if (x.argc == 4u) args.u(kC);  // envp
        clear_err(e);
        CHECK(call(e, x.name, args) == kFail && err(e) == kEacces);
        // The refusal does not depend on the arguments.
        clear_err(e);
        Args junk;
        for (unsigned i = 0; i < x.argc; ++i) junk.u(0xffffffffu);
        CHECK(call(e, x.name, junk) == kFail && err(e) == kEacces);
    }
    CHECK(e.fs.host_calls == calls && e.fs.guard_log.size() == guards);
    // _pipe is refused the same way once its descriptor array is valid.
    clear_err(e);
    CHECK(call(e, "_pipe", Args().u(kOut).u(4096).u(0x8000)) == kFail && err(e) == kEacces);
    clear_err(e);
    CHECK(call(e, "_pipe", Args().u(kRo).u(4096).u(0x8000)) == kFail && err(e) == kEinval);
    CHECK(call(e, "_pipe", Args().u(0).u(4096).u(0x8000)) == kFail);
    CHECK(e.fs.host_calls == calls);
}

// ---- locale, time, strings ----

static void put_tm(Env& e, uint32_t at, int32_t sec, int32_t min, int32_t hour, int32_t mday, int32_t mon, int32_t year,
                   int32_t wday, int32_t yday) {
    const int32_t words[9] = {sec, min, hour, mday, mon, year, wday, yday, 0};
    for (uint32_t i = 0; i < 9u; ++i) e.mem.w32(at + 4u * i, static_cast<uint32_t>(words[i]));
}

static std::string strftime_of(Env& e, const char* fmt, uint32_t max = 200) {
    put_c(e, kC, fmt);
    e.mem.write_bytes(kBuf, "Q", 2);
    const uint32_t n = call(e, "_Strftime", Args().u(kBuf).u(max).u(kC).u(kTm).u(0));
    const std::string text = get_c(e, kBuf);
    CHECK(n == text.size() || text == "Q");  // "Q" is the untouched buffer of a call that wrote nothing
    return text;
}

static void test_locale_time(Env& e) {
    const std::string days = ":Sun:Sunday:Mon:Monday:Tue:Tuesday:Wed:Wednesday:Thu:Thursday:Fri:Friday:Sat:Saturday";
    const std::string months = ":Jan:January:Feb:February:Mar:March:Apr:April:May:May:Jun:June:Jul:July:Aug:August:Sep:September:"
                               "Oct:October:Nov:November:Dec:December";
    const uint32_t d = call(e, "_Getdays");
    CHECK(d != 0u && get_c(e, d) == days && e.guest->heap.size_of(d) != 0u);
    const uint32_t m = call(e, "_Getmonths");
    CHECK(m != 0u && get_c(e, m) == months && e.guest->heap.size_of(m) != 0u && m != d);
    const uint32_t t = call(e, "_Gettnames");
    const uint32_t size = e.guest->heap.size_of(t);
    CHECK(t != 0u && size > 46u * 4u);
    bool inside = true;
    for (uint32_t i = 0; i < 43u; ++i) {
        const uint32_t p = e.mem.r32(t + 4u * i);
        inside = inside && p >= t + 46u * 4u && p < t + size;
    }
    CHECK(inside);
    CHECK(get_c(e, e.mem.r32(t)) == "Sun" && get_c(e, e.mem.r32(t + 4u * 6u)) == "Sat");
    CHECK(get_c(e, e.mem.r32(t + 4u * 7u)) == "Sunday" && get_c(e, e.mem.r32(t + 4u * 13u)) == "Saturday");
    CHECK(get_c(e, e.mem.r32(t + 4u * 14u)) == "Jan" && get_c(e, e.mem.r32(t + 4u * 25u)) == "Dec");
    CHECK(get_c(e, e.mem.r32(t + 4u * 26u)) == "January" && get_c(e, e.mem.r32(t + 4u * 37u)) == "December");
    CHECK(get_c(e, e.mem.r32(t + 4u * 38u)) == "AM" && get_c(e, e.mem.r32(t + 4u * 39u)) == "PM");
    CHECK(get_c(e, e.mem.r32(t + 4u * 40u)) == "MM/dd/yy" && get_c(e, e.mem.r32(t + 4u * 41u)) == "dddd, MMMM dd, yyyy");
    CHECK(get_c(e, e.mem.r32(t + 4u * 42u)) == "HH:mm:ss");
    CHECK(e.mem.r32(t + 4u * 43u) == 1u && e.mem.r32(t + 4u * 44u) == 0u && e.mem.r32(t + 4u * 45u) == 0x409u);
    // Repeated calls return the same blocks, so the guest heap does not grow.
    for (int i = 0; i < 5; ++i) {
        CHECK(call(e, "_Getdays") == d && call(e, "_Getmonths") == m && call(e, "_Gettnames") == t);
    }
    CHECK(d != m && m != t && d != t);
    // A block the guest freed (the real CRT returns malloc blocks) is rebuilt, never handed out dangling.
    e.guest->heap.release(d);
    const uint32_t d2 = call(e, "_Getdays");
    CHECK(d2 != 0u && get_c(e, d2) == days && e.guest->heap.size_of(d2) != 0u && call(e, "_Getdays") == d2);
    // Overwritten contents are not trusted either.
    e.mem.w8(t, 'X');
    const uint32_t t2 = call(e, "_Gettnames");
    CHECK(t2 != 0u && t2 != t && get_c(e, e.mem.r32(t2)) == "Sun" && call(e, "_Gettnames") == t2);

    // _Strftime: 2001-09-09 01:46:40, a Sunday, day 251 of the year.
    put_tm(e, kTm, 40, 46, 1, 9, 8, 101, 0, 251);
    CHECK(strftime_of(e, "%Y-%m-%d %H:%M:%S") == "2001-09-09 01:46:40");
    CHECK(strftime_of(e, "%a %A %b %B") == "Sun Sunday Sep September");
    CHECK(strftime_of(e, "%c") == "09/09/01 01:46:40");
    CHECK(strftime_of(e, "%#c") == "Sunday, September 09, 2001 01:46:40");
    CHECK(strftime_of(e, "%x|%X") == "09/09/01|01:46:40");
    CHECK(strftime_of(e, "%#x") == "Sunday, September 09, 2001");
    CHECK(strftime_of(e, "%I %p|%#I|%#d|%#m|%#H") == "01 AM|1|9|9|1");
    CHECK(strftime_of(e, "%j|%U|%W|%w|%y|%Z|%z|%%") == "252|36|36|0|01|UTC|UTC|%");
    CHECK(strftime_of(e, "plain text") == "plain text");
    CHECK(strftime_of(e, "") == "");
    put_tm(e, kTm, 0, 0, 0, 1, 0, 70, 4, 0);  // 1970-01-01 00:00:00, a Thursday
    CHECK(strftime_of(e, "%I:%M %p %a %j %U %W") == "12:00 AM Thu 001 00 00");
    put_tm(e, kTm, 59, 59, 23, 31, 11, 99, 5, 364);  // 1999-12-31 23:59:59, a Friday
    CHECK(strftime_of(e, "%I:%M:%S %p %y %Y %j %U %W") == "11:59:59 PM 99 1999 365 52 52");
    put_tm(e, kTm, 0, 0, 13, 5, 5, 100, 1, 156);
    CHECK(strftime_of(e, "%I %p") == "01 PM");
    put_tm(e, kTm, 40, 46, 1, 9, 8, 101, 0, 251);
    // The buffer must hold the text and the terminator.
    CHECK(strftime_of(e, "%Y", 5) == "2001");
    clear_err(e);
    CHECK(strftime_of(e, "%Y", 4).empty() && err(e) == kErange);
    clear_err(e);
    CHECK(strftime_of(e, "%Y", 0) == "Q" && err(e) == kEinval);  // nothing may be written for a zero size
    clear_err(e);
    CHECK(strftime_of(e, "%Q").empty() && err(e) == kEinval);
    clear_err(e);
    CHECK(strftime_of(e, "%").empty() && err(e) == kEinval);
    clear_err(e);
    CHECK(strftime_of(e, "%#").empty() && err(e) == kEinval);
    put_c(e, kC, "%Y");
    clear_err(e);
    CHECK(call(e, "_Strftime", Args().u(0).u(10).u(kC).u(kTm).u(0)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "_Strftime", Args().u(kBuf).u(10).u(0).u(kTm).u(0)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "_Strftime", Args().u(kBuf).u(10).u(kC).u(0).u(0)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "_Strftime", Args().u(kRo).u(10).u(kC).u(kTm).u(0)) == 0u && err(e) == kEinval);
    CHECK(call(e, "_Strftime", Args().u(kBuf).u(10).u(kUnmapped).u(kTm).u(0)) == 0u);
    CHECK(call(e, "_Strftime", Args().u(kBuf).u(10).u(kC).u(kUnmapped).u(0)) == 0u);
    CHECK(call(e, "_Strftime", Args().u(kBuf).u(10).u(kC).u(kEnd - 8u).u(0)) == 0u);  // tm cut by the end of memory
    for (int field = 0; field < 7; ++field) {
        const int32_t good[7] = {40, 46, 1, 9, 8, 101, 0};
        const int32_t bad[7] = {61, 60, 24, 0, 12, -1, 7};
        int32_t words[7];
        std::memcpy(words, good, sizeof good);
        words[field] = bad[field];
        put_tm(e, kTm, words[0], words[1], words[2], words[3], words[4], words[5], words[6], 251);
        clear_err(e);
        CHECK(strftime_of(e, "%Y").empty() && err(e) == kEinval);
    }
    put_tm(e, kTm, 40, 46, 1, 9, 8, 101, 0, 366);
    clear_err(e);
    CHECK(strftime_of(e, "%Y").empty() && err(e) == kEinval);

    // asctime: "Www Mmm dd hh:mm:ss yyyy\n" in a buffer shared with ctime.
    put_tm(e, kTm, 40, 46, 1, 9, 8, 101, 0, 251);
    const uint32_t text = call(e, "asctime", Args().u(kTm));
    CHECK(text != 0u && get_c(e, text) == "Sun Sep  9 01:46:40 2001\n");
    put_tm(e, kTm, 5, 4, 3, 12, 0, 70, 4, 11);
    CHECK(call(e, "asctime", Args().u(kTm)) == text && get_c(e, text) == "Thu Jan 12 03:04:05 1970\n");
    for (int field = 0; field < 7; ++field) {
        const int32_t good[7] = {40, 46, 1, 9, 8, 101, 0};
        const int32_t bad[7] = {61, 60, 24, 0, 12, 8100, 7};
        int32_t words[7];
        std::memcpy(words, good, sizeof good);
        words[field] = bad[field];
        put_tm(e, kTm, words[0], words[1], words[2], words[3], words[4], words[5], words[6], 251);
        clear_err(e);
        CHECK(call(e, "asctime", Args().u(kTm)) == 0u && err(e) == kEinval);
    }
    put_tm(e, kTm, 0, 0, 0, 1, 0, 8099, 0, 0);
    CHECK(get_c(e, call(e, "asctime", Args().u(kTm))) == "Sun Jan  1 00:00:00 9999\n");
    clear_err(e);
    CHECK(call(e, "asctime", Args().u(0)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "asctime", Args().u(kEnd - 8u)) == 0u && err(e) == kEinval);
    CHECK(call(e, "asctime", Args().u(kUnmapped)) == 0u);
}

static void test_strings(Env& e) {
    // __crtCompareStringA: CSTR_LESS_THAN 1, CSTR_EQUAL 2, CSTR_GREATER_THAN 3
    auto compare = [&e](const char* a, int32_t ca, const char* b, int32_t cb, uint32_t flags) {
        put_c(e, kA, a);
        put_c(e, kB, b);
        return call(e, "__crtCompareStringA", Args().u(0x409).u(flags).u(kA).u(static_cast<uint32_t>(ca)).u(kB).u(static_cast<uint32_t>(cb)).u(0));
    };
    CHECK(compare("abc", -1, "abd", -1, 0) == 1u);
    CHECK(compare("abd", -1, "abc", -1, 0) == 3u);
    CHECK(compare("abc", -1, "abc", -1, 0) == 2u);
    CHECK(compare("ABC", -1, "abc", -1, 0) == 1u && compare("ABC", -1, "abc", -1, 1) == 2u);
    CHECK(compare("ab", -1, "abc", -1, 0) == 1u && compare("abc", -1, "ab", -1, 0) == 3u);
    CHECK(compare("abc", 2, "abd", 2, 0) == 2u && compare("abc", 3, "abd", 3, 0) == 1u);
    CHECK(compare("abc", 3, "ab", 2, 0) == 3u && compare("ab", 2, "abc", 3, 0) == 1u);
    CHECK(compare("abc", 0, "xyz", 0, 0) == 2u && compare("abc", 0, "xyz", 1, 0) == 1u);
    CHECK(compare("\xe9", -1, "a", -1, 0) == 3u);  // bytes compare unsigned
    e.mem.write_bytes(kA, "a\0b", 3);  // embedded NULs take part when a count is given
    e.mem.write_bytes(kB, "a\0c", 3);
    CHECK(call(e, "__crtCompareStringA", Args().u(0x409).u(0).u(kA).u(3).u(kB).u(3).u(0)) == 1u);
    CHECK(call(e, "__crtCompareStringA", Args().u(0x409).u(0).u(kA).u(2).u(kB).u(2).u(0)) == 2u);
    clear_err(e);
    CHECK(compare("a", -2, "a", -1, 0) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "__crtCompareStringA", Args().u(0x409).u(0).u(0).u(static_cast<uint32_t>(-1)).u(kB).u(static_cast<uint32_t>(-1)).u(0)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "__crtCompareStringA", Args().u(0x409).u(0).u(kA).u(4).u(kUnmapped).u(4).u(0)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "__crtCompareStringA", Args().u(0x409).u(0).u(kA).u(0x7fffffff).u(kB).u(1).u(0)) == 0u && err(e) == kEinval);

    // __crtLCMapStringA
    auto map = [&e](const char* text, int32_t count, uint32_t flags, int32_t room) {
        put_c(e, kA, text);
        e.mem.write_bytes(kOut, "#########", 10);
        return call(e, "__crtLCMapStringA", Args().u(0x409).u(flags).u(kA).u(static_cast<uint32_t>(count)).u(kOut).u(static_cast<uint32_t>(room)).u(0).u(0));
    };
    CHECK(map("ABC", -1, 0x100, 16) == 4u && get_c(e, kOut) == "abc");
    CHECK(map("abc", -1, 0x200, 16) == 4u && get_c(e, kOut) == "ABC");
    CHECK(map("abc", 3, 0x200, 16) == 3u && get_c(e, kOut) == "ABC######");  // a counted string gets no terminator
    CHECK(map("Mixed 1", -1, 0x100, 0) == 8u && get_c(e, kOut) == "#########");  // size query writes nothing
    CHECK(map("Mixed 1", -1, 0x100, 8) == 8u && get_c(e, kOut) == "mixed 1");
    CHECK(map("", -1, 0x100, 4) == 1u && e.mem.r8(kOut) == 0u);
    CHECK(map("abc", 0, 0x100, 4) == 0u);
    clear_err(e);
    CHECK(map("Mixed 1", -1, 0x100, 7) == 0u && err(e) == kErange && get_c(e, kOut) == "#########");
    clear_err(e);
    CHECK(map("abc", -1, 0, 16) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(map("abc", -1, 0x300, 16) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(map("abc", -1, 0x400, 16) == 0u && err(e) == kEinval);  // sort keys are not supported
    clear_err(e);
    CHECK(map("abc", -2, 0x100, 16) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(map("abc", -1, 0x100, -1) == 0u && err(e) == kEinval);
    put_c(e, kA, "abc");
    clear_err(e);
    CHECK(call(e, "__crtLCMapStringA", Args().u(0).u(0x100).u(kA).u(static_cast<uint32_t>(-1)).u(kRo).u(8).u(0).u(0)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "__crtLCMapStringA", Args().u(0).u(0x100).u(0).u(static_cast<uint32_t>(-1)).u(kOut).u(8).u(0).u(0)) == 0u && err(e) == kEinval);

    // _mbsspn (single byte code page)
    put_c(e, kA, "abcxyz");
    put_c(e, kB, "cba");
    CHECK(call(e, "_mbsspn", Args().u(kA).u(kB)) == 3u);
    put_c(e, kB, "xyz");
    CHECK(call(e, "_mbsspn", Args().u(kA).u(kB)) == 0u);
    put_c(e, kB, "");
    CHECK(call(e, "_mbsspn", Args().u(kA).u(kB)) == 0u);
    put_c(e, kB, "abcxyz");
    CHECK(call(e, "_mbsspn", Args().u(kA).u(kB)) == 6u);
    clear_err(e);
    CHECK(call(e, "_mbsspn", Args().u(0).u(kB)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "_mbsspn", Args().u(kA).u(kUnmapped)) == 0u && err(e) == kEinval);
}

static void test_fpclass_kbhit(Env& e) {
    const double inf = std::numeric_limits<double>::infinity();
    CHECK(call(e, "_fpclass", Args().d(0.0)) == 0x40u);        // _FPCLASS_PZ
    CHECK(call(e, "_fpclass", Args().d(-0.0)) == 0x20u);       // _FPCLASS_NZ
    CHECK(call(e, "_fpclass", Args().d(1.5)) == 0x100u);       // _FPCLASS_PN
    CHECK(call(e, "_fpclass", Args().d(-1.5)) == 0x8u);        // _FPCLASS_NN
    CHECK(call(e, "_fpclass", Args().d(4.9e-324)) == 0x80u);   // _FPCLASS_PD
    CHECK(call(e, "_fpclass", Args().d(-4.9e-324)) == 0x10u);  // _FPCLASS_ND
    CHECK(call(e, "_fpclass", Args().d(inf)) == 0x200u);       // _FPCLASS_PINF
    CHECK(call(e, "_fpclass", Args().d(-inf)) == 0x4u);        // _FPCLASS_NINF
    CHECK(call(e, "_fpclass", Args().bits(0x7ff8000000000000ull)) == 0x2u);  // _FPCLASS_QNAN
    CHECK(call(e, "_fpclass", Args().bits(0xfff8000000000001ull)) == 0x2u);
    CHECK(call(e, "_fpclass", Args().bits(0x7ff0000000000001ull)) == 0x1u);  // _FPCLASS_SNAN
    CHECK(call(e, "_fpclass", Args().bits(0xfff7ffffffffffffull)) == 0x1u);
    CHECK(call(e, "_kbhit") == 0u);
}

static void test_streams(Env& e) {
    const uint32_t in = e.guest->file_ptr(0), out = e.guest->file_ptr(1), errs = e.guest->file_ptr(2);
    clear_err(e);
    CHECK(call(e, "fgetwc", Args().u(in)) == kWeof && err(e) == 0u);
    CHECK(call(e, "fgetwc", Args().u(out)) == kWeof && err(e) == kEbadf);
    clear_err(e);
    CHECK(call(e, "fgetwc", Args().u(0x1234)) == kWeof && err(e) == kEbadf);

    e.host.out.clear();
    e.host.err.clear();
    CHECK(call(e, "fputwc", Args().u('A').u(out)) == 'A' && e.host.out == "A");
    CHECK(call(e, "fputwc", Args().u('B').u(errs)) == 'B' && e.host.err == "B");
    CHECK(call(e, "fputwc", Args().u(0xe9).u(out)) == 0xe9u && e.host.out == "A\xe9");  // one byte, as the C locale does
    CHECK(call(e, "fputwc", Args().u(0xffff0041u).u(out)) == 0x41u && e.host.out == "A\xe9" "A");  // wint_t keeps 16 bits
    clear_err(e);
    CHECK(call(e, "fputwc", Args().u(0x100).u(out)) == kWeof && err(e) == kEilseq && e.host.out == "A\xe9" "A");
    clear_err(e);
    CHECK(call(e, "fputwc", Args().u('x').u(in)) == kWeof && err(e) == kEbadf);
    clear_err(e);
    CHECK(call(e, "fputwc", Args().u('x').u(0)) == kWeof && err(e) == kEbadf && e.host.out == "A\xe9" "A");

    e.host.err.clear();
    put_c(e, kA, "open failed");
    e.mem.w32(e.guest->errno_ptr, kEnoent);
    CHECK(call(e, "perror", Args().u(kA)) == 0u && e.host.err == "open failed: No such file or directory\n");
    e.host.err.clear();
    CHECK(call(e, "perror", Args().u(0)) == 0u && e.host.err == "No such file or directory\n");
    e.host.err.clear();
    put_c(e, kA, "");
    e.mem.w32(e.guest->errno_ptr, kEacces);
    call(e, "perror", Args().u(kA));
    CHECK(e.host.err == "Permission denied\n");
    e.host.err.clear();
    e.mem.w32(e.guest->errno_ptr, 0);
    call(e, "perror", Args().u(kUnmapped));
    CHECK(e.host.err == "No error\n");
    e.host.err.clear();
    e.mem.w32(e.guest->errno_ptr, 999u);
    put_c(e, kA, "x");
    call(e, "perror", Args().u(kA));
    CHECK(e.host.err == "x: Unknown error\n" && e.host.out == "A\xe9" "A");
    for (uint32_t code : {1u, 5u, 9u, 12u, 17u, 18u, 22u, 24u, 28u, 33u, 34u, 40u, 41u, 42u}) {
        e.host.err.clear();
        e.mem.w32(e.guest->errno_ptr, code);
        call(e, "perror", Args().u(0));
        CHECK(!e.host.err.empty() && e.host.err != "Unknown error\n");
    }

    clear_err(e);
    CHECK(call(e, "rewind", Args().u(out)) == 0u && call(e, "rewind", Args().u(in)) == 0u && err(e) == 0u);
    CHECK(call(e, "rewind", Args().u(0x1234)) == 0u && err(e) == kEbadf);
}

static void test_wcs(Env& e) {
    // wcscpy and wcscat
    put_w(e, kA, u"hello");
    CHECK(call(e, "wcscpy", Args().u(kOut).u(kA)) == kOut && get_w(e, kOut) == u"hello");
    put_w(e, kB, u" world");
    CHECK(call(e, "wcscat", Args().u(kOut).u(kB)) == kOut && get_w(e, kOut) == u"hello world");
    put_w(e, kB, u"");
    CHECK(call(e, "wcscat", Args().u(kOut).u(kB)) == kOut && get_w(e, kOut) == u"hello world");
    CHECK(call(e, "wcscpy", Args().u(kOut).u(kB)) == kOut && get_w(e, kOut) == u"");
    put_w(e, kA, u"\u4e2d\uffff");
    CHECK(call(e, "wcscpy", Args().u(kOut).u(kA)) == kOut && get_w(e, kOut) == u"\u4e2d\uffff");
    // Bounds: the whole string and its terminator must fit before anything is written.
    put_w(e, kA, u"abc");
    e.mem.w(kEnd - 6u, 0x5a5au, 2);
    clear_err(e);
    CHECK(call(e, "wcscpy", Args().u(kEnd - 6u).u(kA)) == 0u && err(e) == kEinval && e.mem.r(kEnd - 6u, 2) == 0x5a5au);
    put_w(e, kA, u"ab");
    CHECK(call(e, "wcscpy", Args().u(kEnd - 6u).u(kA)) == kEnd - 6u && get_w(e, kEnd - 6u) == u"ab");
    put_w(e, kOut, u"ab");
    clear_err(e);
    CHECK(call(e, "wcscat", Args().u(kEnd - 6u).u(kA)) == 0u && err(e) == kEinval && get_w(e, kEnd - 6u) == u"ab");
    clear_err(e);
    CHECK(call(e, "wcscpy", Args().u(kRo).u(kA)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "wcscpy", Args().u(0).u(kA)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "wcscpy", Args().u(kOut).u(0)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "wcscpy", Args().u(kOut).u(kUnmapped)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "wcscat", Args().u(0).u(kA)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "wcscat", Args().u(kUnmapped).u(kA)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "wcscat", Args().u(kOut).u(0)) == 0u && err(e) == kEinval);

    // wcschr and wcsrchr, terminator included
    put_w(e, kA, u"hello");
    CHECK(call(e, "wcschr", Args().u(kA).u('l')) == kA + 4u);
    CHECK(call(e, "wcsrchr", Args().u(kA).u('l')) == kA + 6u);
    CHECK(call(e, "wcschr", Args().u(kA).u('h')) == kA && call(e, "wcsrchr", Args().u(kA).u('h')) == kA);
    CHECK(call(e, "wcschr", Args().u(kA).u('z')) == 0u && call(e, "wcsrchr", Args().u(kA).u('z')) == 0u);
    CHECK(call(e, "wcschr", Args().u(kA).u(0)) == kA + 10u && call(e, "wcsrchr", Args().u(kA).u(0)) == kA + 10u);
    CHECK(call(e, "wcschr", Args().u(kA).u(0x10000u + 'e')) == kA + 2u);  // wchar_t is 16 bits wide
    put_w(e, kA, u"a\u4e2d\u4e2d");
    CHECK(call(e, "wcschr", Args().u(kA).u(0x4e2d)) == kA + 2u && call(e, "wcsrchr", Args().u(kA).u(0x4e2d)) == kA + 4u);
    put_w(e, kA, u"");
    CHECK(call(e, "wcschr", Args().u(kA).u(0)) == kA && call(e, "wcschr", Args().u(kA).u('a')) == 0u);
    clear_err(e);
    CHECK(call(e, "wcschr", Args().u(0).u('a')) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "wcsrchr", Args().u(kUnmapped).u('a')) == 0u && err(e) == kEinval);

    // wcscmp: -1, 0 or 1 with unsigned 16-bit units
    auto cmp = [&e](const char16_t* a, const char16_t* b) {
        put_w(e, kA, a);
        put_w(e, kB, b);
        return s32(call(e, "wcscmp", Args().u(kA).u(kB)));
    };
    CHECK(cmp(u"abc", u"abc") == 0 && cmp(u"", u"") == 0);
    CHECK(cmp(u"abc", u"abd") == -1 && cmp(u"abd", u"abc") == 1);
    CHECK(cmp(u"ab", u"abc") == -1 && cmp(u"abc", u"ab") == 1);
    CHECK(cmp(u"\uffff", u"a") == 1 && cmp(u"a", u"\uffff") == -1);
    CHECK(cmp(u"", u"a") == -1 && cmp(u"a", u"") == 1);
    clear_err(e);
    CHECK(call(e, "wcscmp", Args().u(0).u(kB)) == kFail && err(e) == kEinval);  // -1, not "equal"
    clear_err(e);
    CHECK(call(e, "wcscmp", Args().u(kA).u(kUnmapped)) == kFail && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "wcscmp", Args().u(0).u(0)) == kFail && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "wcscmp", Args().u(kUnmapped).u(kB)) == kFail && err(e) == kEinval);

    // wcstombs in the C locale
    put_w(e, kA, u"hello");
    e.mem.write_bytes(kOut, "##########", 11);
    CHECK(call(e, "wcstombs", Args().u(kOut).u(kA).u(10)) == 5u && get_c(e, kOut) == "hello" && e.mem.r8(kOut + 6u) == '#');
    e.mem.write_bytes(kOut, "##########", 11);
    CHECK(call(e, "wcstombs", Args().u(kOut).u(kA).u(3)) == 3u && e.mem.r8(kOut + 2u) == 'l' && e.mem.r8(kOut + 3u) == '#');
    e.mem.write_bytes(kOut, "##########", 11);
    CHECK(call(e, "wcstombs", Args().u(kOut).u(kA).u(5)) == 5u && e.mem.r8(kOut + 5u) == '#');  // no room for the NUL
    e.mem.write_bytes(kOut, "##########", 11);
    CHECK(call(e, "wcstombs", Args().u(kOut).u(kA).u(6)) == 5u && e.mem.r8(kOut + 5u) == 0u);
    CHECK(call(e, "wcstombs", Args().u(0).u(kA).u(0)) == 5u);
    CHECK(call(e, "wcstombs", Args().u(kRo).u(kA).u(0)) == 0u);  // nothing to write
    put_w(e, kB, u"a\u00e9");
    CHECK(call(e, "wcstombs", Args().u(kOut).u(kB).u(10)) == 2u && e.mem.r8(kOut + 1u) == 0xe9u);
    put_w(e, kB, u"a\u0100z");
    clear_err(e);
    CHECK(call(e, "wcstombs", Args().u(kOut).u(kB).u(10)) == kFail && err(e) == kEilseq);
    clear_err(e);
    CHECK(call(e, "wcstombs", Args().u(0).u(kB).u(0)) == kFail && err(e) == kEilseq);
    CHECK(call(e, "wcstombs", Args().u(kOut).u(kB).u(1)) == 1u);  // the bad unit is past n
    clear_err(e);
    CHECK(call(e, "wcstombs", Args().u(kRo).u(kA).u(10)) == kFail && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "wcstombs", Args().u(kEnd - 3u).u(kA).u(10)) == kFail && err(e) == kEinval);  // 6 bytes needed, 3 left
    clear_err(e);
    CHECK(call(e, "wcstombs", Args().u(kOut).u(0).u(10)) == kFail && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "wcstombs", Args().u(kOut).u(kUnmapped).u(10)) == kFail && err(e) == kEinval);
}

// bsearch runs the guest comparator: int cmp(const int* key, const int* elem) { ++calls; return *key - *elem; }
static void test_bsearch(Env& e) {
    Asm cmp;
    cmp.op({0xFF, 0x05}).imm(kData + 0x40u)           // inc dword [calls]
       .op({0x8B, 0x44, 0x24, 0x04, 0x8B, 0x00})      // mov eax, [esp+4]; mov eax, [eax]
       .op({0x8B, 0x4C, 0x24, 0x08, 0x2B, 0x01, 0xC3});  // mov ecx, [esp+8]; sub eax, [ecx]; ret
    e.mem.write_bytes(kCode + 0x300u, cmp.b.data(), static_cast<uint32_t>(cmp.b.size()));
    const uint32_t cmp_at = kCode + 0x300u, key = kBuf + 0x100u;
    const int32_t values[7] = {1, 3, 5, 7, 9, 11, 13};
    for (uint32_t i = 0; i < 7u; ++i) e.mem.w32(kBuf + 4u * i, static_cast<uint32_t>(values[i]));
    auto search = [&](int32_t k, uint32_t num = 7u) {
        e.mem.w32(key, static_cast<uint32_t>(k));
        e.mem.w32(kData + 0x40u, 0u);
        return call(e, "bsearch", Args().u(key).u(kBuf).u(num).u(4).u(cmp_at));
    };
    for (uint32_t i = 0; i < 7u; ++i) {
        CHECK(search(values[i]) == kBuf + 4u * i);
        CHECK(e.mem.r32(kData + 0x40u) >= 1u && e.mem.r32(kData + 0x40u) <= 3u);  // at most ceil(log2(8)) calls
    }
    CHECK(search(0) == 0u && e.mem.r32(kData + 0x40u) == 3u);
    CHECK(search(8) == 0u && search(14) == 0u && search(-5) == 0u);
    CHECK(search(1, 1u) == kBuf && search(3, 1u) == 0u);
    CHECK(search(5, 3u) == kBuf + 8u && search(7, 3u) == 0u);  // the search stays inside num elements
    CHECK(search(1, 0u) == 0u && e.mem.r32(kData + 0x40u) == 0u);  // nothing to compare
    CHECK(e.cpu->reg[ESP] == kStack && e.cpu->call_entry_esps.empty());

    // Argument and range checks happen before the comparator runs.
    e.mem.w32(kData + 0x40u, 0u);
    clear_err(e);
    CHECK(call(e, "bsearch", Args().u(key).u(kBuf).u(7).u(0).u(cmp_at)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "bsearch", Args().u(key).u(kBuf).u(7).u(4).u(0)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "bsearch", Args().u(0).u(kBuf).u(7).u(4).u(cmp_at)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "bsearch", Args().u(key).u(0).u(7).u(4).u(cmp_at)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "bsearch", Args().u(key).u(kUnmapped).u(7).u(4).u(cmp_at)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "bsearch", Args().u(key).u(kEnd - 8u).u(3).u(4).u(cmp_at)) == 0u && err(e) == kEinval);  // 12 bytes, 8 left
    clear_err(e);
    CHECK(call(e, "bsearch", Args().u(key).u(kBuf).u(0x10000).u(0x10000).u(cmp_at)) == 0u && err(e) == kEinval);  // 2^32 bytes
    clear_err(e);
    CHECK(call(e, "bsearch", Args().u(key).u(kBuf).u(0xffffffffu).u(2).u(cmp_at)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "bsearch", Args().u(key).u(0xfffffffcu).u(2).u(4).u(cmp_at)) == 0u && err(e) == kEinval);  // wraps the address space
    CHECK(e.mem.r32(kData + 0x40u) == 0u);
    CHECK(call(e, "bsearch", Args().u(key).u(0).u(0).u(4).u(cmp_at)) == 0u);  // num 0 with a null base is not an error
    // A comparator that always answers "equal" is probed once, at the middle element.
    Asm equal;
    equal.op({0xB8}).imm(0u).op({0xC3});
    e.mem.write_bytes(kCode + 0x400u, equal.b.data(), static_cast<uint32_t>(equal.b.size()));
    CHECK(call(e, "bsearch", Args().u(key).u(kBuf).u(7).u(4).u(kCode + 0x400u)) == kBuf + 12u);
}

// _open_osfhandle adopts a guest file handle into the descriptor table of x86_msvcrt_ext2.h.
static void test_osfhandle(Env& e) {
    Host::FileCall q{Host::FileCall::Kind::CreateA};
    q.path_a = "a.txt";
    q.args[2] = 3u;  // OPEN_EXISTING
    e.fs.call(q);
    CHECK(q.succeeded);
    const uint32_t handle = e.guest->add_file_handle(q.value);
    const uint32_t fd = call(e, "_open_osfhandle", Args().u(handle).u(0x8000));
    CHECK(fd >= 3u && fd != kFail);
    CHECK(e.guest->file_handles.count(handle) == 0);  // the descriptor is the sole owner
    const auto got = msvcrt_ext2_read(*e.guest, *e.cpu, s32(fd), kOut, 5);
    CHECK(got.has_value() && *got == 5 && std::memcmp(e.mem.read_bytes(kOut, 5).data(), "hello", 5) == 0);
    clear_err(e);
    CHECK(call(e, "_open_osfhandle", Args().u(handle).u(0x8000)) == kFail && err(e) == kEbadf);  // no longer a guest handle
    clear_err(e);
    CHECK(call(e, "_open_osfhandle", Args().u(0x1234).u(0x8000)) == kFail && err(e) == kEbadf);
    const uint32_t other = e.guest->add_file_handle(0x9999);
    clear_err(e);
    CHECK(call(e, "_open_osfhandle", Args().u(other).u(0x1)) == kFail && err(e) == kEinval);  // bad flags
    CHECK(e.fs.closes == 0);
    CHECK(msvcrt_ext2_close(*e.guest, *e.cpu, s32(fd)).value_or(-9) == 0 && e.fs.open_files.empty());
    CHECK(e.fs.closes == 1 && e.fs.failed_closes == 0);
    // _close then CloseHandle on the old value: the host handle is closed once, CloseHandle makes no host call.
    const int calls = e.fs.host_calls;
    auto close_handle = e.reg.map.find({"kernel32.dll", Registry::key_sym("CloseHandle")});
    CHECK(close_handle != e.reg.map.end());
    if (close_handle != e.reg.map.end()) {
        e.mem.w32(e.cpu->reg[ESP] + 4u, handle);
        CHECK(close_handle->second.fn(*e.cpu) == 1u);
    }
    CHECK(e.fs.host_calls == calls && e.fs.closes == 1 && e.fs.failed_closes == 0);
    // CloseHandle first: it must not close the host handle the descriptor still uses.
    Host::FileCall again{Host::FileCall::Kind::CreateA};
    again.path_a = "a.txt";
    again.args[2] = 3u;
    e.fs.call(again);
    const uint32_t second = e.guest->add_file_handle(again.value);
    const uint32_t second_fd = call(e, "_open_osfhandle", Args().u(second).u(0x8000));
    CHECK(second_fd != kFail);
    if (close_handle != e.reg.map.end()) {
        e.mem.w32(e.cpu->reg[ESP] + 4u, second);
        CHECK(close_handle->second.fn(*e.cpu) == 1u);
    }
    CHECK(e.fs.closes == 1 && e.fs.failed_closes == 0 && e.fs.open_files.count(again.value) == 1);
    const auto reread = msvcrt_ext2_read(*e.guest, *e.cpu, s32(second_fd), kOut, 5);
    CHECK(reread.has_value() && *reread == 5);
    CHECK(msvcrt_ext2_close(*e.guest, *e.cpu, s32(second_fd)).value_or(-9) == 0);
    CHECK(e.fs.closes == 2 && e.fs.failed_closes == 0);
    // Fill the table, the next call fails with EMFILE, and every descriptor can be released.
    std::vector<uint32_t> fds;
    for (uint32_t i = 0; i < 40u; ++i) {
        const uint32_t h = e.guest->add_file_handle(0xa000u + i);
        const uint32_t next = call(e, "_open_osfhandle", Args().u(h).u(0x8000 | 0x8));
        if (next == kFail) break;
        fds.push_back(next);
    }
    CHECK(fds.size() == 32u && err(e) == 24u);
    for (uint32_t d : fds) CHECK(msvcrt_ext2_close(*e.guest, *e.cpu, s32(d)).has_value());
    CHECK(!msvcrt_ext2_close(*e.guest, *e.cpu, s32(fds[0])).has_value());
}

int main() {
    test_registration();
    {
        auto env = std::make_unique<Env>();
        test_exception(*env);
    }
    test_exception_table_full();
    test_throw();
    {
        auto env = std::make_unique<Env>();
        test_ci(*env);
    }
    {
        auto env = std::make_unique<Env>();
        test_wide_paths(*env);
    }
    {
        auto env = std::make_unique<Env>();
        test_wide_mutations(*env);
    }
    {
        auto env = std::make_unique<Env>();
        test_wide_open(*env);
    }
    {
        auto env = std::make_unique<Env>();
        test_wide_spawn(*env);
    }
    {
        auto env = std::make_unique<Env>();
        test_locale_time(*env);
        test_strings(*env);
        test_fpclass_kbhit(*env);
    }
    {
        auto env = std::make_unique<Env>();
        test_streams(*env);
        test_wcs(*env);
        test_bsearch(*env);
    }
    {
        auto env = std::make_unique<Env>();
        test_osfhandle(*env);
    }
    std::printf("x86-msvcrt-ext3: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
