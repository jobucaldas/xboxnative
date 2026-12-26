// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for the second batch of msvcrt.dll extension routes (x86_msvcrt_ext2.h): all 70 exports must
// be bound as cdecl routes or data, registration must be idempotent and leave a bound name alone, then every route is
// driven through the registry with its guest-memory edge cases. File routes run against a small in-memory host
// (Host::file_call and Host::destructive_file_guard fakes) so that guard decisions and host errors can be forced.
#include <cctype>
#include <optional>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include "../host/x86/x86_msvcrt_ext2.h"
using namespace x86;
namespace ext = x86::msvcrt_ext2;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)
#define NEAR(a, b) CHECK(near_value((a), (b)))

static bool near_value(double a, double b) {
    if (std::isnan(a) || std::isnan(b)) return std::isnan(a) && std::isnan(b);
    if (std::isinf(a) || std::isinf(b)) return a == b;
    return std::fabs(a - b) <= 1e-12 * std::max(1.0, std::fabs(b));
}

struct Expected { const char* name; unsigned argc; };
// Independent copy of the export list and argument slot counts (a double takes two slots).
static const Expected expected_routes[] = {
    {"abs", 1}, {"_access", 2}, {"acos", 2}, {"_assert", 3}, {"atan", 2}, {"atan2", 4}, {"_chsize", 2}, {"cos", 2},
    {"ctime", 1}, {"difftime", 2}, {"__doserrno", 0}, {"_except_handler3", 4}, {"_execlp", 2}, {"_execvp", 2},
    {"exp", 2}, {"fabs", 2}, {"fgetc", 1}, {"fgets", 3}, {"_filbuf", 1}, {"_findclose", 1}, {"_findfirst", 2},
    {"_findnext", 2}, {"_flsbuf", 2}, {"fmod", 4}, {"freopen", 3}, {"fseek", 3}, {"ftell", 1}, {"_ftime", 1},
    {"_ftol", 0}, {"_fullpath", 3}, {"_getcwd", 2}, {"_getpid", 0}, {"gmtime", 1}, {"_isctype", 2}, {"localtime", 1},
    {"log", 2}, {"_lseek", 3}, {"_mkdir", 1}, {"mktime", 1}, {"_open", 3}, {"_pclose", 1}, {"__p__environ", 0},
    {"_popen", 2}, {"pow", 4}, {"_putenv", 1}, {"raise", 1}, {"remove", 1}, {"rename", 2}, {"_rmdir", 1},
    {"_setjmp", 2}, {"_sopen", 4}, {"_splitpath", 5}, {"sqrt", 2}, {"_stat", 2}, {"_strcmpi", 2}, {"strcspn", 2},
    {"_strlwr", 1}, {"strncat", 3}, {"_strnicmp", 3}, {"strpbrk", 2}, {"strspn", 2}, {"strtok", 2}, {"strtol", 3},
    {"_strupr", 1}, {"tan", 2}, {"_unlink", 1}, {"_utime", 2},
};
static const char* const expected_data[] = {"_acmdln", "_adjust_fdiv", "_pctype"};

constexpr uint32_t kStack = 0x2f000;
constexpr uint32_t kA = 0x2d000, kB = 0x2d200, kOut = 0x2d400, kBig = 0x2d800, kStat = 0x2e000, kFind = 0x2e200,
    kTm = 0x2e600, kBuf = 0x2e800, kBuf2 = 0x2ea00, kRo = 0x40000;
constexpr uint32_t kEnd = 0x31000;  // first unmapped address of the main mapping
constexpr uint32_t kEnoent = 2u, kEbadf = 9u, kEnomem = 12u, kEacces = 13u, kEexist = 17u, kEinval = 22u, kEmfile = 24u,
    kEdom = 33u, kErange = 34u, kEnosys = 40u, kEnotempty = 41u, kEof = 0xffffffffu, kFail = 0xffffffffu;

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
    bool allow = true, has_guard = true;
    std::string deny_prefix;  // when set, the guard also refuses absolute paths under it (compared in lower case)
    int closes = 0;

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
                nodes.erase(it);
                ok();
            } else if (q.operation == O::CreateDirectoryA) {
                if (it != nodes.end()) { err(183); return; }
                if (!nodes.count(parent(key))) { err(3); return; }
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
        case K::RemoveDirectoryA: {
            const std::string key = full(q.path_a);
            auto it = nodes.find(key);
            if (it == nodes.end() || !it->second.dir) { err(2); return; }
            if (has_children(key)) { err(145); return; }
            nodes.erase(it);
            ok();
            return;
        }
        case K::Move: {
            const std::string from = full(q.path_a), to = full(q.path2_a);
            if (!nodes.count(from)) { err(2); return; }
            if (nodes.count(to)) { err(183); return; }
            nodes[to] = nodes[from];
            nodes.erase(from);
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
            if (open_files.erase(q.handle)) { ++closes; ok(); } else err(6);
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
        case K::End: {
            if (!open_files.count(q.handle)) { err(6); return; }
            nodes[open_files[q.handle]].data.resize(static_cast<size_t>(positions[q.handle]), '\0');
            ok();
            return;
        }
        case K::SetTime: {
            if (!open_files.count(q.handle)) { err(6); return; }
            Node& n = nodes[open_files[q.handle]];
            auto read = [&q](size_t at) { uint64_t v = 0; for (unsigned i = 0; i < 8; ++i) v |= uint64_t(q.data[at + i]) << (8u * i); return static_cast<int64_t>(v / 10000000ull) - 11644473600ll; };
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
        static_cast<void>(ext::register_routes(*guest));
    }
};

struct Args {
    std::vector<uint32_t> v;
    Args& u(uint32_t x) { v.push_back(x); return *this; }
    Args& d(double x) {
        uint64_t bits = 0;
        std::memcpy(&bits, &x, sizeof bits);
        v.push_back(static_cast<uint32_t>(bits & 0xffffffffu));
        v.push_back(static_cast<uint32_t>(bits >> 32));
        return *this;
    }
};

// Runs a route with its cdecl arguments on the guest stack. The route must leave ESP, its argument slots and the dword
// just past them alone: the caller owns them.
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

static void put_c(Env& e, uint32_t at, const char* s) { e.mem.write_bytes(at, s, static_cast<uint32_t>(std::strlen(s) + 1)); }
static std::string get_c(Env& e, uint32_t at) {
    std::string s;
    for (uint32_t i = 0; i < 4096; ++i) { const char ch = static_cast<char>(e.mem.r8(at + i)); if (!ch) break; s.push_back(ch); }
    return s;
}
static double st0(Env& e) { return static_cast<double>(e.cpu->fpu.get(0)); }
static uint32_t err(Env& e) { return e.mem.r32(e.guest->errno_ptr); }
static void clear_err(Env& e) { e.mem.w32(e.guest->errno_ptr, 0); }
static uint32_t doserr(Env& e) { return e.mem.r32(call(e, "__doserrno")); }
static int32_t s32(uint32_t v) { return static_cast<int32_t>(v); }

static double run_double(Env& e, const char* name, const Args& a) {
    e.cpu->fpu.init();
    call(e, name, a);
    CHECK(!e.cpu->fpu.is_empty(0));
    const double v = st0(e);
    e.cpu->fpu.pop();
    return v;
}

static bool registered(Env& e, const char* name) {
    return e.reg.map.count({"msvcrt.dll", Registry::key_sym(name)}) != 0 || e.reg.data.count({"msvcrt.dll", Registry::key_sym(name)}) != 0;
}

static void test_registration() {
    Env fresh_env;  // register_all() then ext2 inside the constructor
    Env& e = fresh_env;
    CHECK(sizeof expected_routes / sizeof expected_routes[0] == 67 && sizeof expected_data / sizeof expected_data[0] == 3);
    std::set<std::string> names;
    for (const Expected& x : expected_routes) { CHECK(names.insert(x.name).second); CHECK(registered(e, x.name)); }
    for (const char* x : expected_data) { CHECK(names.insert(x).second); CHECK(registered(e, x)); }
    CHECK(names.size() == 70);
    for (const Expected& x : expected_routes) {
        auto it = e.reg.map.find({"msvcrt.dll", Registry::key_sym(x.name)});
        CHECK(it != e.reg.map.end());
        if (it != e.reg.map.end()) { CHECK(it->second.argc == x.argc); CHECK(it->second.conv == Conv::Cdecl); }
    }
    const size_t routes = e.reg.map.size(), data = e.reg.data.size();
    const ext::Report second = ext::register_routes(*e.guest);
    CHECK(second.added == 0 && second.skipped == 70);
    CHECK(e.reg.map.size() == routes && e.reg.data.size() == data);
    register_msvcrt_ext2_routes(*e.guest);
    CHECK(e.reg.map.size() == routes);

    // register_all() already wires all 70 routes; a direct call adds nothing.
    Memory mem; ThunkTable table; Host host; Registry reg;
    mem.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X);
    mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    Guest g(mem, host, reg);
    g.cur_teb = 0x1000;
    g.register_all();
    const ext::Report wired = ext::register_routes(g);
    CHECK(wired.added == 0 && wired.skipped == 70);
    // On a blank registry, pre-bound routes and data stay untouched.
    reg.map.clear();
    reg.data.clear();
    reg.add("msvcrt.dll", "strtol", Conv::Cdecl, 3, [](Cpu&) -> uint32_t { return 0x77u; });
    reg.add_data("msvcrt.dll", "_pctype", 0x1234u);
    const ext::Report first = ext::register_routes(g);
    CHECK(first.added == 68 && first.skipped == 2);
    CHECK(reg.data.at({"msvcrt.dll", "_pctype"}) == 0x1234u);
    Cpu cpu(mem, table);
    cpu.reg[ESP] = kStack;
    CHECK(reg.map.at({"msvcrt.dll", "strtol"}).fn(cpu) == 0x77u);
}

static void test_math(Env& e) {
    CHECK(call(e, "abs", Args().u(static_cast<uint32_t>(-5))) == 5u);
    CHECK(call(e, "abs", Args().u(7)) == 7u);
    CHECK(call(e, "abs", Args().u(0x80000000u)) == 0x80000000u);
    NEAR(run_double(e, "acos", Args().d(0.5)), std::acos(0.5));
    clear_err(e); CHECK(std::isnan(run_double(e, "acos", Args().d(2.0)))); CHECK(err(e) == kEdom);
    NEAR(run_double(e, "atan", Args().d(1.0)), std::atan(1.0));
    NEAR(run_double(e, "atan2", Args().d(1.0).d(-1.0)), std::atan2(1.0, -1.0));
    NEAR(run_double(e, "cos", Args().d(1.0)), std::cos(1.0));
    NEAR(run_double(e, "tan", Args().d(0.5)), std::tan(0.5));
    NEAR(run_double(e, "exp", Args().d(2.0)), std::exp(2.0));
    clear_err(e); CHECK(std::isinf(run_double(e, "exp", Args().d(1000.0)))); CHECK(err(e) == kErange);
    NEAR(run_double(e, "fabs", Args().d(-2.5)), 2.5);
    NEAR(run_double(e, "fmod", Args().d(7.5).d(2.0)), 1.5);
    clear_err(e); CHECK(std::isnan(run_double(e, "fmod", Args().d(1.0).d(0.0)))); CHECK(err(e) == kEdom);
    NEAR(run_double(e, "log", Args().d(10.0)), std::log(10.0));
    clear_err(e); CHECK(std::isinf(run_double(e, "log", Args().d(0.0)))); CHECK(err(e) == kErange);
    clear_err(e); CHECK(std::isnan(run_double(e, "log", Args().d(-1.0)))); CHECK(err(e) == kEdom);
    NEAR(run_double(e, "pow", Args().d(2.0).d(10.0)), 1024.0);
    clear_err(e); CHECK(std::isnan(run_double(e, "pow", Args().d(-8.0).d(0.5)))); CHECK(err(e) == kEdom);
    clear_err(e); CHECK(std::isinf(run_double(e, "pow", Args().d(10.0).d(400.0)))); CHECK(err(e) == kErange);
    NEAR(run_double(e, "sqrt", Args().d(2.0)), std::sqrt(2.0));
    clear_err(e); CHECK(std::isnan(run_double(e, "sqrt", Args().d(-1.0)))); CHECK(err(e) == kEdom);
    NEAR(run_double(e, "difftime", Args().u(10).u(4)), 6.0);
    NEAR(run_double(e, "difftime", Args().u(4).u(10)), -6.0);
    NEAR(run_double(e, "difftime", Args().u(0x80000000u).u(0x7fffffffu)), -4294967295.0);
    e.cpu->reg[EAX] = 0x1234u;  // a double result leaves EAX alone
    e.cpu->fpu.init();
    CHECK(call(e, "sqrt", Args().d(4.0)) == 0x1234u);
    e.cpu->fpu.init();

    // _ftol: ST(0) truncated to EDX:EAX and popped.
    struct Case { double in; uint32_t lo, hi; };
    const Case cases[] = {{3.7, 3u, 0u}, {-3.7, 0xfffffffdu, 0xffffffffu}, {1099511627776.5, 0u, 0x100u}, {0.0, 0u, 0u},
                          {-0.5, 0u, 0u}, {1e30, 0u, 0x80000000u}, {-1e30, 0u, 0x80000000u}, {std::nan(""), 0u, 0x80000000u}};
    for (const Case& k : cases) {
        e.cpu->fpu.init();
        e.cpu->fpu.push(42.0L);
        e.cpu->fpu.push(static_cast<Wide>(k.in));
        e.cpu->reg[EDX] = 0x5555u;
        const uint32_t eax = call(e, "_ftol");
        CHECK(eax == k.lo && e.cpu->reg[EDX] == k.hi);
        CHECK(static_cast<double>(e.cpu->fpu.get(0)) == 42.0 && e.cpu->fpu.is_empty(1));  // the operand was popped
    }
    e.cpu->fpu.init();
    e.cpu->reg[EDX] = 0x5555u;
    CHECK(call(e, "_ftol") == 0u && e.cpu->reg[EDX] == 0x80000000u && e.cpu->fpu.is_empty(0));  // empty stack
}

static void test_strings(Env& e) {
    put_c(e, kA, "HeLLo"); put_c(e, kB, "hello");
    CHECK(call(e, "_strcmpi", Args().u(kA).u(kB)) == 0u);
    put_c(e, kB, "help");
    CHECK(s32(call(e, "_strcmpi", Args().u(kA).u(kB))) == 'l' - 'p');
    CHECK(call(e, "_strcmpi", Args().u(0).u(kB)) == 0x7fffffffu && err(e) == kEinval);
    e.mem.w8(kEnd - 1, 'h');
    CHECK(call(e, "_strcmpi", Args().u(kEnd - 1).u(kB)) == 0x7fffffffu);  // runs off the mapping without a NUL
    CHECK(call(e, "_strnicmp", Args().u(0xffffffffu).u(0xffffffffu).u(5)) == 0x7fffffffu);  // wraps past the address space
    CHECK(call(e, "_strnicmp", Args().u(kB).u(0xfffffffcu).u(0xffffffffu)) == 0x7fffffffu);
    put_c(e, kB, "HELPX");
    CHECK(call(e, "_strnicmp", Args().u(kA).u(kB).u(3)) == 0u);
    CHECK(call(e, "_strnicmp", Args().u(kA).u(kB).u(4)) != 0u);
    CHECK(call(e, "_strnicmp", Args().u(kA).u(kB).u(0)) == 0u);
    put_c(e, kBig, "Mixed Case 123");
    CHECK(call(e, "_strlwr", Args().u(kBig)) == kBig && get_c(e, kBig) == "mixed case 123");
    CHECK(call(e, "_strupr", Args().u(kBig)) == kBig && get_c(e, kBig) == "MIXED CASE 123");
    clear_err(e);
    CHECK(call(e, "_strupr", Args().u(0)) == 0u && err(e) == kEinval);
    clear_err(e);
    CHECK(call(e, "_strlwr", Args().u(kRo)) == 0u && err(e) == kEinval);  // read only page

    put_c(e, kA, "abc123def"); put_c(e, kB, "abc");
    CHECK(call(e, "strspn", Args().u(kA).u(kB)) == 3u);
    put_c(e, kB, "123");
    CHECK(call(e, "strcspn", Args().u(kA).u(kB)) == 3u);
    CHECK(call(e, "strpbrk", Args().u(kA).u(kB)) == kA + 3u);
    put_c(e, kB, "xyz");
    CHECK(call(e, "strpbrk", Args().u(kA).u(kB)) == 0u);
    CHECK(call(e, "strcspn", Args().u(kA).u(kB)) == 9u);
    CHECK(call(e, "strspn", Args().u(kA).u(0)) == 0u);

    // strncat: appends at most n characters and always terminates.
    put_c(e, kA, "ab"); put_c(e, kB, "cdef");
    CHECK(call(e, "strncat", Args().u(kA).u(kB).u(2)) == kA && get_c(e, kA) == "abcd");
    put_c(e, kA, "ab");
    CHECK(call(e, "strncat", Args().u(kA).u(kB).u(100)) == kA && get_c(e, kA) == "abcdef");
    put_c(e, kA, "ab");
    CHECK(call(e, "strncat", Args().u(kA).u(kB).u(0)) == kA && get_c(e, kA) == "ab");
    put_c(e, kA, "ab");
    CHECK(call(e, "strncat", Args().u(kA).u(kB).u(0xffffffffu)) == kA && get_c(e, kA) == "abcdef");  // no wrap on the count
    put_c(e, kEnd - 3, "ab");
    put_c(e, kB, "x");
    clear_err(e);
    CHECK(call(e, "strncat", Args().u(kEnd - 3).u(kB).u(1)) == 0u && err(e) == kEinval && get_c(e, kEnd - 3) == "ab");
    CHECK(call(e, "strncat", Args().u(0).u(kB).u(1)) == 0u);

    // strtok walks one string and keeps its place between calls.
    put_c(e, kA, ",a,b;;c,"); put_c(e, kB, ",;");
    CHECK(call(e, "strtok", Args().u(kA).u(kB)) == kA + 1u && get_c(e, kA + 1u) == "a");
    CHECK(call(e, "strtok", Args().u(0).u(kB)) == kA + 3u && get_c(e, kA + 3u) == "b");
    CHECK(call(e, "strtok", Args().u(0).u(kB)) == kA + 6u && get_c(e, kA + 6u) == "c");
    CHECK(call(e, "strtok", Args().u(0).u(kB)) == 0u);
    CHECK(call(e, "strtok", Args().u(0).u(kB)) == 0u);
    put_c(e, kA, "   ");
    CHECK(call(e, "strtok", Args().u(kA).u(kB)) != 0u);  // blanks are not delimiters here
    put_c(e, kA, ",,");
    CHECK(call(e, "strtok", Args().u(kA).u(kB)) == 0u);
    clear_err(e);
    CHECK(call(e, "strtok", Args().u(kA).u(0)) == 0u && err(e) == kEinval);

    // strtol
    auto strtol = [&](const char* text, uint32_t base, uint32_t& end) {
        put_c(e, kA, text);
        e.mem.w32(kOut, 0xcccccccc);
        clear_err(e);
        const uint32_t v = call(e, "strtol", Args().u(kA).u(kOut).u(base));
        end = e.mem.r32(kOut) - kA;
        return v;
    };
    uint32_t end = 0;
    CHECK(s32(strtol("  -123abc", 10, end)) == -123 && end == 6u && err(e) == 0u);
    CHECK(strtol("0x1F", 0, end) == 31u && end == 4u);
    CHECK(strtol("0x1F", 16, end) == 31u && end == 4u);
    CHECK(strtol("077", 0, end) == 63u && end == 3u);
    CHECK(strtol("0x", 16, end) == 0u && end == 1u);
    CHECK(strtol("zz", 36, end) == 1295u && end == 2u);
    CHECK(strtol("abc", 10, end) == 0u && end == 0u);
    CHECK(strtol("2147483648", 10, end) == 0x7fffffffu && err(e) == kErange && end == 10u);
    CHECK(strtol("-2147483649", 10, end) == 0x80000000u && err(e) == kErange);
    CHECK(strtol("-2147483648", 10, end) == 0x80000000u && err(e) == 0u);
    CHECK(strtol("99999999999999999999999999", 10, end) == 0x7fffffffu && end == 26u);
    CHECK(strtol("1", 1, end) == 0u && err(e) == kEinval && end == 0u);
    CHECK(strtol("1", 37, end) == 0u && err(e) == kEinval);
    CHECK(strtol("1", 0xffffffffu, end) == 0u && err(e) == kEinval);
    put_c(e, kA, "12");
    CHECK(call(e, "strtol", Args().u(kA).u(0).u(10)) == 12u);  // null end pointer is fine
    clear_err(e);
    CHECK(call(e, "strtol", Args().u(0).u(0).u(10)) == 0u && err(e) == kEinval);

    // _splitpath
    auto split = [&](const char* path) {
        put_c(e, kA, path);
        call(e, "_splitpath", Args().u(kA).u(kOut).u(kOut + 0x10).u(kOut + 0x100).u(kOut + 0x200));
        return get_c(e, kOut) + "|" + get_c(e, kOut + 0x10) + "|" + get_c(e, kOut + 0x100) + "|" + get_c(e, kOut + 0x200);
    };
    CHECK(split("C:\\dir\\sub\\file.tar.gz") == "C:|\\dir\\sub\\|file.tar|.gz");
    CHECK(split("file") == "||file|");
    CHECK(split("/a/b.c") == "|/a/|b|.c");
    CHECK(split(".bashrc") == "|||.bashrc");
    CHECK(split("dir.d\\name") == "|dir.d\\|name|");
    put_c(e, kA, "C:\\x\\y.z");
    CHECK(call(e, "_splitpath", Args().u(kA).u(0).u(0).u(kOut).u(0)) == 0u && get_c(e, kOut) == "y");
    clear_err(e);
    call(e, "_splitpath", Args().u(kA).u(kRo).u(0).u(0).u(0));  // read only destination
    CHECK(err(e) == kEinval);

    // character classes
    CHECK((call(e, "_isctype", Args().u('A').u(0x103)) & 0x103u) != 0u);
    CHECK(call(e, "_isctype", Args().u('1').u(0x4)) == 0x4u);
    CHECK(call(e, "_isctype", Args().u(' ').u(0x8)) == 0x8u);
    CHECK(call(e, "_isctype", Args().u('a').u(0x4)) == 0u);
    CHECK(call(e, "_isctype", Args().u(200).u(0xffff)) == 0u && call(e, "_isctype", Args().u(0xffffffffu).u(0xffff)) == 0u);
    const uint32_t slot = e.reg.data.at({"msvcrt.dll", "_pctype"});
    const uint32_t table = e.mem.r32(slot);
    CHECK(table != 0u);
    CHECK(e.mem.r(table - 2u, 2) == 0u);                 // _pctype[-1] (EOF)
    CHECK(e.mem.r(table + 2u * 'A', 2) == 0x181u);       // upper, alpha, hex
    CHECK(e.mem.r(table + 2u * '0', 2) == 0x84u);        // digit, hex
    CHECK(e.mem.r(table + 2u * ' ', 2) == 0x48u);        // space, blank
    CHECK(e.mem.r(table + 2u * 200u, 2) == 0u);
    CHECK(e.mem.r32(e.reg.data.at({"msvcrt.dll", "_adjust_fdiv"})) == 0u);
    CHECK(e.mem.r32(e.reg.data.at({"msvcrt.dll", "_acmdln"})) == e.guest->cmdline_ptr && e.guest->cmdline_ptr != 0u);
}

static void test_time(Env& e) {
    e.mem.w32(kBuf, 0);
    uint32_t tm = call(e, "gmtime", Args().u(kBuf));
    CHECK(tm != 0u);
    CHECK(e.mem.r32(tm) == 0u && e.mem.r32(tm + 20) == 70u && e.mem.r32(tm + 24) == 4u && e.mem.r32(tm + 28) == 0u);
    e.mem.w32(kBuf, 951782400u);  // 2000-02-29 00:00:00
    tm = call(e, "gmtime", Args().u(kBuf));
    CHECK(e.mem.r32(tm + 20) == 100u && e.mem.r32(tm + 16) == 1u && e.mem.r32(tm + 12) == 29u);
    CHECK(e.mem.r32(tm + 28) == 59u && e.mem.r32(tm + 24) == 2u);
    CHECK(call(e, "localtime", Args().u(kBuf)) == tm);  // one static buffer, local time is UTC
    e.mem.w32(kBuf, 0x7fffffffu);
    tm = call(e, "gmtime", Args().u(kBuf));
    CHECK(e.mem.r32(tm + 20) == 138u && e.mem.r32(tm + 16) == 0u && e.mem.r32(tm + 12) == 19u && e.mem.r32(tm + 8) == 3u);
    clear_err(e);
    e.mem.w32(kBuf, 0xffffffffu);
    CHECK(call(e, "gmtime", Args().u(kBuf)) == 0u && err(e) == kEinval);
    CHECK(call(e, "gmtime", Args().u(0)) == 0u);
    CHECK(call(e, "gmtime", Args().u(kEnd - 2)) == 0u);  // four bytes do not fit
    CHECK(call(e, "ctime", Args().u(kBuf)) == 0u);
    e.mem.w32(kBuf, 0);
    CHECK(get_c(e, call(e, "ctime", Args().u(kBuf))) == "Thu Jan  1 00:00:00 1970\n");
    e.mem.w32(kBuf, 951782400u + 3661u);
    CHECK(get_c(e, call(e, "ctime", Args().u(kBuf))) == "Tue Feb 29 01:01:01 2000\n");

    // mktime normalises its argument in place.
    auto make = [&](int32_t sec, int32_t min, int32_t hour, int32_t mday, int32_t mon, int32_t year) {
        const int32_t w[9] = {sec, min, hour, mday, mon, year, 0, 0, 7};
        for (uint32_t i = 0; i < 9; ++i) e.mem.w32(kTm + 4u * i, static_cast<uint32_t>(w[i]));
    };
    make(0, 0, 0, 32, 0, 100);  // 32 January 2000 is 1 February 2000
    CHECK(call(e, "mktime", Args().u(kTm)) == 949363200u);
    CHECK(e.mem.r32(kTm + 12) == 1u && e.mem.r32(kTm + 16) == 1u && e.mem.r32(kTm + 24) == 2u && e.mem.r32(kTm + 28) == 31u);
    make(0, 0, 0, 1, 13, 99);  // month 13 of 1999
    CHECK(call(e, "mktime", Args().u(kTm)) == 949363200u);
    make(75, 59, 23, 31, 11, 99);  // 1999-12-31 23:59:75 rolls into the next year
    CHECK(call(e, "mktime", Args().u(kTm)) == 946684800u + 15u);
    clear_err(e);
    make(0, 0, 0, 1, 0, 60);
    CHECK(call(e, "mktime", Args().u(kTm)) == kFail && err(e) == kErange);
    make(0, 0, 0, 20, 0, 138);  // after 2038-01-19 03:14:07
    CHECK(call(e, "mktime", Args().u(kTm)) == kFail);
    CHECK(call(e, "mktime", Args().u(kRo)) == kFail);

    // _ftime: 10 bytes, nothing past them.
    e.mem.w32(kBuf + 12, 0xaaaaaaaau);
    e.mem.w32(kBuf + 8, 0xaaaaaaaau);
    CHECK(call(e, "_ftime", Args().u(kBuf)) == 0u);
    const uint32_t seconds = e.mem.r32(kBuf);
    CHECK(seconds == 0u || seconds > 1000000000u);
    CHECK(e.mem.r(kBuf + 4, 2) < 1000u && e.mem.r(kBuf + 6, 2) == 0u && e.mem.r(kBuf + 8, 2) == 0u);
    CHECK(e.mem.r(kBuf + 10, 2) == 0xaaaau && e.mem.r32(kBuf + 12) == 0xaaaaaaaau);
    clear_err(e);
    call(e, "_ftime", Args().u(kEnd - 8));
    CHECK(err(e) == kEinval);
}

static void test_runtime(Env& e) {
    CHECK(call(e, "_getpid") == Guest::process_id);
    CHECK(call(e, "_except_handler3", Args().u(0).u(0).u(0).u(0)) == 1u);

    // _doserrno is a stable dword that file failures update.
    const uint32_t dos = call(e, "__doserrno");
    CHECK(dos != 0u && call(e, "__doserrno") == dos);

    // _setjmp stores the _setjmp3 layout, returns 0 and pops nothing.
    e.mem.w32(kStack, 0x401234u);
    e.mem.w32(0x1000, 0xaabbccu);
    e.cpu->reg[EBP] = 0x11u; e.cpu->reg[EBX] = 0x22u; e.cpu->reg[EDI] = 0x33u; e.cpu->reg[ESI] = 0x44u;
    CHECK(call(e, "_setjmp", Args().u(kBuf).u(0x9999)) == 0u);
    const uint32_t want[9] = {0x11u, 0x22u, 0x33u, 0x44u, kStack, 0x401234u, 0xaabbccu, 0xffffffffu, 0x56433230u};
    for (uint32_t i = 0; i < 9; ++i) CHECK(e.mem.r32(kBuf + 4u * i) == want[i]);
    clear_err(e);
    CHECK(call(e, "_setjmp", Args().u(kEnd - 16)) == 0u && err(e) == kEinval);  // 36 bytes do not fit
    CHECK(e.mem.r32(kEnd - 16) != 0x11u);

    // _assert and raise end the process with exit code 3.
    put_c(e, kA, "x > 0"); put_c(e, kB, "a.c");
    e.host.err.clear();
    call(e, "_assert", Args().u(kA).u(kB).u(42));
    CHECK(e.cpu->exited && e.cpu->exit_code == 3u && e.host.err == "Assertion failed: x > 0, file a.c, line 42\n");
    e.cpu->exited = false; e.cpu->exit_code = 0; e.host.err.clear();
    e.mem.w8(kEnd - 1, 'x');
    call(e, "_assert", Args().u(0).u(kEnd - 1).u(1));  // bad pointers print placeholders
    CHECK(e.cpu->exited && e.host.err == "Assertion failed: ?, file ?, line 1\n");
    e.cpu->exited = false; e.cpu->exit_code = 0;
    clear_err(e);
    CHECK(call(e, "raise", Args().u(99)) == kFail && err(e) == kEinval && !e.cpu->exited);
    CHECK(call(e, "raise", Args().u(0)) == kFail && !e.cpu->exited);
    call(e, "raise", Args().u(22));
    CHECK(e.cpu->exited && e.cpu->exit_code == 3u);
    e.cpu->exited = false; e.cpu->exit_code = 0;
    call(e, "raise", Args().u(2));
    CHECK(e.cpu->exited && e.cpu->exit_code == 3u);
    e.cpu->exited = false; e.cpu->exit_code = 0;

    // Process and shell spawning is refused, and nothing reaches the host file layer or guard.
    e.fs.guard_log.clear();
    clear_err(e);
    put_c(e, kA, "cmd.exe");
    CHECK(call(e, "_popen", Args().u(kA).u(kB)) == 0u && err(e) == kEacces);
    clear_err(e);
    CHECK(call(e, "_pclose", Args().u(0x1234)) == kFail && err(e) == kEacces);
    clear_err(e);
    CHECK(call(e, "_execlp", Args().u(kA).u(kA)) == kFail && err(e) == kEacces);
    clear_err(e);
    CHECK(call(e, "_execvp", Args().u(kA).u(0)) == kFail && err(e) == kEacces);
    CHECK(e.fs.guard_log.empty() && !e.cpu->exited);

    // Environment
    auto entries = [&e]() {
        std::set<std::string> out;
        const uint32_t slot = call(e, "__p__environ");
        const uint32_t array = slot ? e.mem.r32(slot) : 0u;
        for (uint32_t i = 0; array && i < 5000; ++i) {
            const uint32_t item = e.mem.r32(array + 4u * i);
            if (!item) break;
            out.insert(get_c(e, item));
        }
        return out;
    };
    std::set<std::string> expect;
    for (const auto& item : e.guest->guest_environment) expect.insert(e.guest->guest_environment_names[item.first] + "=" + item.second);
    CHECK(entries() == expect);
    const uint32_t env_slot = call(e, "__p__environ");
    CHECK(call(e, "__p__environ") == env_slot);
    put_c(e, kA, "Ext2Var=value one");
    CHECK(call(e, "_putenv", Args().u(kA)) == 0u);
    expect.insert("Ext2Var=value one");
    CHECK(entries() == expect);
    CHECK(e.guest->guest_environment.count("ext2var") == 1u);
    put_c(e, kA, "EXT2VAR=two");  // names are case insensitive and keep their first spelling
    CHECK(call(e, "_putenv", Args().u(kA)) == 0u);
    expect.erase("Ext2Var=value one"); expect.insert("Ext2Var=two");
    CHECK(entries() == expect);
    put_c(e, kA, "ext2var=");
    CHECK(call(e, "_putenv", Args().u(kA)) == 0u);
    expect.erase("Ext2Var=two");
    CHECK(entries() == expect);
    clear_err(e);
    put_c(e, kA, "NOEQUALS");
    CHECK(call(e, "_putenv", Args().u(kA)) == kFail && err(e) == kEinval);
    put_c(e, kA, "=x");
    CHECK(call(e, "_putenv", Args().u(kA)) == kFail);
    CHECK(call(e, "_putenv", Args().u(0)) == kFail);
    CHECK(entries() == expect);
}

static void test_stdio(Env& e) {
    const uint32_t in = e.guest->file_ptr(0), out = e.guest->file_ptr(1), errs = e.guest->file_ptr(2);
    clear_err(e);
    CHECK(call(e, "fgetc", Args().u(in)) == kEof && err(e) == 0u);
    CHECK(call(e, "fgetc", Args().u(out)) == kEof && err(e) == kEbadf);
    clear_err(e);
    CHECK(call(e, "fgetc", Args().u(0x1234)) == kEof && err(e) == kEbadf);
    clear_err(e);
    CHECK(call(e, "_filbuf", Args().u(in)) == kEof && err(e) == 0u);
    CHECK(call(e, "_filbuf", Args().u(0)) == kEof && err(e) == kEbadf);
    e.mem.w8(kBuf, 'Q');
    clear_err(e);
    CHECK(call(e, "fgets", Args().u(kBuf).u(10).u(in)) == 0u && e.mem.r8(kBuf) == 'Q' && err(e) == 0u);
    CHECK(call(e, "fgets", Args().u(kBuf).u(1).u(in)) == 0u && e.mem.r8(kBuf) == 'Q');  // EOF before any character
    CHECK(call(e, "fgets", Args().u(kBuf).u(0).u(in)) == 0u && err(e) == kEinval);
    CHECK(call(e, "fgets", Args().u(kBuf).u(0xffffffffu).u(in)) == 0u);
    CHECK(call(e, "fgets", Args().u(0).u(5).u(in)) == 0u);
    clear_err(e);
    CHECK(call(e, "fgets", Args().u(kBuf).u(5).u(out)) == 0u && err(e) == kEbadf);
    CHECK(call(e, "fgets", Args().u(kBuf).u(5).u(0x44)) == 0u && err(e) == kEbadf);
    e.host.out.clear(); e.host.err.clear();
    CHECK(call(e, "_flsbuf", Args().u('Z').u(out)) == static_cast<uint32_t>('Z') && e.host.out == "Z");
    CHECK(call(e, "_flsbuf", Args().u(0x141).u(errs)) == 0x41u && e.host.err == "A");
    clear_err(e);
    CHECK(call(e, "_flsbuf", Args().u('Z').u(in)) == kEof && err(e) == kEbadf);
    CHECK(call(e, "_flsbuf", Args().u('Z').u(0)) == kEof && e.host.out == "Z");
    clear_err(e);
    CHECK(call(e, "fseek", Args().u(in).u(0).u(0)) == kFail && err(e) == kEbadf);
    clear_err(e);
    CHECK(call(e, "fseek", Args().u(in).u(0).u(7)) == kFail && err(e) == kEinval);
    CHECK(call(e, "fseek", Args().u(0x1234).u(0).u(0)) == kFail && err(e) == kEbadf);
    CHECK(call(e, "ftell", Args().u(out)) == 0u);
    clear_err(e);
    CHECK(call(e, "ftell", Args().u(0x1234)) == kFail && err(e) == kEbadf);

    // freopen: a write mode reaches the guard, and then fails like fopen.
    put_c(e, kA, "out.txt"); put_c(e, kB, "w");
    e.fs.guard_log.clear();
    clear_err(e);
    CHECK(call(e, "freopen", Args().u(kA).u(kB).u(0x1234)) == 0u && err(e) == kEbadf && e.fs.guard_log.empty());
    e.fs.allow = false;
    CHECK(call(e, "freopen", Args().u(kA).u(kB).u(out)) == 0u && err(e) == kEacces);
    CHECK(e.fs.guard_log.size() == 1u && e.fs.guard_log[0] == "freopen:C:\\Game\\out.txt");
    e.fs.allow = true;
    CHECK(call(e, "freopen", Args().u(kA).u(kB).u(out)) == 0u && err(e) == kEnoent);
    put_c(e, kB, "r");
    e.fs.guard_log.clear();
    CHECK(call(e, "freopen", Args().u(kA).u(kB).u(in)) == 0u && err(e) == kEnoent && e.fs.guard_log.empty());
    e.fs.has_guard = false;
    e.host.destructive_file_guard = nullptr;
    put_c(e, kB, "a+");
    CHECK(call(e, "freopen", Args().u(kA).u(kB).u(out)) == 0u && err(e) == kEacces);  // no guard: fail closed
    CHECK(call(e, "freopen", Args().u(0).u(kB).u(out)) == 0u && err(e) == kEinval);
}

static void test_files(Env& e) {
    // _access
    put_c(e, kA, "a.txt");
    CHECK(call(e, "_access", Args().u(kA).u(0)) == 0u && call(e, "_access", Args().u(kA).u(6)) == 0u);
    put_c(e, kB, "nope.txt");
    CHECK(call(e, "_access", Args().u(kB).u(0)) == kFail && err(e) == kEnoent && doserr(e) == 2u);
    put_c(e, kB, "ro.txt");
    CHECK(call(e, "_access", Args().u(kB).u(4)) == 0u);
    CHECK(call(e, "_access", Args().u(kB).u(2)) == kFail && err(e) == kEacces);
    CHECK(call(e, "_access", Args().u(kA).u(1)) == kFail && err(e) == kEinval);
    put_c(e, kB, "sub");
    CHECK(call(e, "_access", Args().u(kB).u(2)) == 0u);
    CHECK(call(e, "_access", Args().u(0).u(0)) == kFail && err(e) == kEinval);
    put_c(e, kB, "");
    CHECK(call(e, "_access", Args().u(kB).u(0)) == kFail && err(e) == kEnoent);
    e.mem.write_bytes(kBig, std::string(300, 'x').c_str(), 301);
    CHECK(call(e, "_access", Args().u(kBig).u(0)) == kFail && err(e) == kEnoent && doserr(e) == 206u);  // beyond MAX_PATH
    e.mem.w8(kEnd - 1, 'x');
    CHECK(call(e, "_access", Args().u(kEnd - 1).u(0)) == kFail && err(e) == kEinval);  // unterminated at the mapping end

    // _stat
    e.mem.write_bytes(kStat, std::vector<uint8_t>(40, 0xee).data(), 40);
    CHECK(call(e, "_stat", Args().u(kA).u(kStat)) == 0u);
    CHECK(e.mem.r32(kStat + 20) == 11u && e.mem.r(kStat + 6, 2) == 0x8180u && e.mem.r(kStat + 8, 2) == 1u);
    CHECK(e.mem.r32(kStat + 24) == 1000000100u && e.mem.r32(kStat + 28) == 1000000200u && e.mem.r32(kStat + 32) == 1000000200u);
    CHECK(e.mem.r32(kStat) == 2u && e.mem.r32(kStat + 36) == 0xeeeeeeeeu);
    put_c(e, kB, "sub");
    CHECK(call(e, "_stat", Args().u(kB).u(kStat)) == 0u && e.mem.r(kStat + 6, 2) == 0x41c0u);
    put_c(e, kB, "ro.txt");
    CHECK(call(e, "_stat", Args().u(kB).u(kStat)) == 0u && e.mem.r(kStat + 6, 2) == 0x8100u);
    put_c(e, kB, "run.exe");
    CHECK(call(e, "_stat", Args().u(kB).u(kStat)) == 0u && e.mem.r(kStat + 6, 2) == 0x81c0u);
    put_c(e, kB, "c:\\game\\a.txt");
    CHECK(call(e, "_stat", Args().u(kB).u(kStat)) == 0u && e.mem.r32(kStat + 20) == 11u);
    clear_err(e);
    put_c(e, kB, "*.txt");
    CHECK(call(e, "_stat", Args().u(kB).u(kStat)) == kFail && err(e) == kEnoent);
    put_c(e, kB, "missing");
    CHECK(call(e, "_stat", Args().u(kB).u(kStat)) == kFail && err(e) == kEnoent);
    CHECK(call(e, "_stat", Args().u(kA).u(kEnd - 20)) == kFail && err(e) == kEinval);
    CHECK(call(e, "_stat", Args().u(kA).u(0)) == kFail);

    // Guarded mutations: _mkdir, _rmdir, remove, _unlink, rename.
    e.fs.guard_log.clear();
    put_c(e, kB, "newdir");
    CHECK(call(e, "_mkdir", Args().u(kB)) == 0u && e.fs.nodes.count("c:\\game\\newdir") == 1u);
    CHECK(e.fs.guard_log.size() == 1u && e.fs.guard_log[0] == "_mkdir:C:\\Game\\newdir");
    CHECK(call(e, "_mkdir", Args().u(kB)) == kFail && err(e) == kEexist && doserr(e) == 183u);
    CHECK(call(e, "_rmdir", Args().u(kB)) == 0u && e.fs.nodes.count("c:\\game\\newdir") == 0u);
    put_c(e, kB, "sub");
    CHECK(call(e, "_rmdir", Args().u(kB)) == kFail && err(e) == kEnotempty);
    e.fs.allow = false;
    put_c(e, kB, "denied");
    CHECK(call(e, "_mkdir", Args().u(kB)) == kFail && err(e) == kEacces && doserr(e) == 5u && e.fs.nodes.count("c:\\game\\denied") == 0u);
    put_c(e, kB, "sub");
    CHECK(call(e, "_rmdir", Args().u(kB)) == kFail && err(e) == kEacces);
    CHECK(call(e, "remove", Args().u(kA)) == kFail && err(e) == kEacces && e.fs.nodes.count("c:\\game\\a.txt") == 1u);
    CHECK(call(e, "_unlink", Args().u(kA)) == kFail && err(e) == kEacces && e.fs.nodes.count("c:\\game\\a.txt") == 1u);
    put_c(e, kB, "moved.txt");
    CHECK(call(e, "rename", Args().u(kA).u(kB)) == kFail && err(e) == kEacces && e.fs.nodes.count("c:\\game\\a.txt") == 1u);
    e.fs.allow = true;
    e.fs.guard_log.clear();
    CHECK(call(e, "rename", Args().u(kA).u(kB)) == 0u && e.fs.nodes.count("c:\\game\\moved.txt") == 1u && e.fs.nodes.count("c:\\game\\a.txt") == 0u);
    CHECK(e.fs.guard_log.size() == 2u && e.fs.guard_log[0] == "rename:C:\\Game\\a.txt" && e.fs.guard_log[1] == "rename:C:\\Game\\moved.txt");
    put_c(e, kA, "ro.txt");
    CHECK(call(e, "rename", Args().u(kB).u(kA)) == kFail && err(e) == kEexist);
    CHECK(call(e, "rename", Args().u(kA).u(kA)) == kFail);
    put_c(e, kA, "nothing");
    CHECK(call(e, "rename", Args().u(kA).u(kB)) == kFail && err(e) == kEnoent);
    CHECK(call(e, "remove", Args().u(kB)) == 0u && e.fs.nodes.count("c:\\game\\moved.txt") == 0u);
    CHECK(call(e, "_unlink", Args().u(kB)) == kFail && err(e) == kEnoent);
    put_c(e, kA, "sub");
    CHECK(call(e, "remove", Args().u(kA)) == kFail && err(e) == kEacces);  // a directory is not removable by remove
    e.fs.add("C:\\Game\\a.txt", false, "hello world", 0x80);

    // A missing guard fails closed, and a missing host layer reports ENOSYS.
    const auto saved_guard = e.host.destructive_file_guard;
    e.host.destructive_file_guard = nullptr;
    put_c(e, kA, "a.txt");
    CHECK(call(e, "remove", Args().u(kA)) == kFail && err(e) == kEacces && e.fs.nodes.count("c:\\game\\a.txt") == 1u);
    CHECK(call(e, "_mkdir", Args().u(kA)) == kFail && err(e) == kEacces);
    CHECK(call(e, "_open", Args().u(kA).u(1).u(0x80)) == kFail && err(e) == kEacces);
    CHECK(call(e, "_open", Args().u(kA).u(0).u(0)) != kFail);  // read only open needs no guard
    e.host.destructive_file_guard = saved_guard;
    const auto saved_call = e.host.file_call;
    e.host.file_call = nullptr;
    CHECK(call(e, "_access", Args().u(kA).u(0)) == kFail && err(e) == kEnosys && doserr(e) == 120u);
    CHECK(call(e, "_mkdir", Args().u(kB)) == kFail && err(e) == kEnosys);
    CHECK(call(e, "_open", Args().u(kA).u(0).u(0)) == kFail && err(e) == kEnosys);
    CHECK(call(e, "_getcwd", Args().u(kOut).u(100)) == 0u && err(e) == kEnosys);
    CHECK(call(e, "_findfirst", Args().u(kA).u(kFind)) == kFail && err(e) == kEnosys);
    e.host.file_call = saved_call;

    // _open and _sopen
    e.fs.guard_log.clear();
    const uint32_t first = call(e, "_open", Args().u(kA).u(0x8000).u(0));  // O_RDONLY | O_BINARY: no guard
    CHECK(first != kFail && e.fs.guard_log.empty());
    put_c(e, kB, "new.bin");
    clear_err(e);
    e.fs.allow = false;
    CHECK(call(e, "_open", Args().u(kB).u(0x8000 | 0x100 | 1).u(0x80)) == kFail && err(e) == kEacces);
    CHECK(e.fs.nodes.count("c:\\game\\new.bin") == 0u && e.fs.guard_log.size() == 1u && e.fs.guard_log[0] == "_open:C:\\Game\\new.bin");
    CHECK(call(e, "_open", Args().u(kA).u(1).u(0)) == kFail && err(e) == kEacces);  // write access alone is guarded
    CHECK(call(e, "_open", Args().u(kA).u(0x8 | 0).u(0)) == kFail);                   // O_APPEND too
    e.fs.allow = true;
    const uint32_t wfd = call(e, "_open", Args().u(kB).u(0x8000 | 0x100 | 2).u(0x80));  // create read/write
    CHECK(wfd != kFail && wfd != first && e.fs.nodes.count("c:\\game\\new.bin") == 1u);
    CHECK((e.fs.nodes["c:\\game\\new.bin"].attrs & 1u) == 0u);
    put_c(e, kA, "perm.bin");
    CHECK(call(e, "_open", Args().u(kA).u(0x100 | 1).u(0x100)) != kFail);  // pmode without S_IWRITE: read only file
    CHECK((e.fs.nodes["c:\\game\\perm.bin"].attrs & 1u) == 1u);
    clear_err(e);
    CHECK(call(e, "_open", Args().u(kB).u(0x100 | 0x400 | 1).u(0x80)) == kFail && err(e) == kEexist);  // O_EXCL on an existing file
    put_c(e, kA, "a.txt");
    CHECK(call(e, "_open", Args().u(kA).u(3).u(0)) == kFail && err(e) == kEinval);          // both access bits
    CHECK(call(e, "_open", Args().u(kA).u(0x80000).u(0)) == kFail && err(e) == kEinval);    // unknown flag
    put_c(e, kBig, "gone.txt");
    CHECK(call(e, "_open", Args().u(kBig).u(0).u(0)) == kFail && err(e) == kEnoent);
    CHECK(call(e, "_sopen", Args().u(kA).u(0).u(0x40).u(0)) != kFail);
    CHECK(call(e, "_sopen", Args().u(kA).u(0).u(0x10).u(0)) != kFail);
    CHECK(call(e, "_sopen", Args().u(kA).u(0).u(0x41).u(0)) == kFail && err(e) == kEinval);
    CHECK(call(e, "_sopen", Args().u(kA).u(0).u(0).u(0)) == kFail && err(e) == kEinval);
    CHECK(call(e, "_open", Args().u(0).u(0).u(0)) == kFail && err(e) == kEinval);
    // Append starts at the end of the file.
    put_c(e, kA, "a.txt");
    const uint32_t afd = call(e, "_open", Args().u(kA).u(0x8 | 1).u(0));
    CHECK(afd != kFail && call(e, "_lseek", Args().u(afd).u(0).u(1)) == 11u);

    // _lseek
    CHECK(call(e, "_lseek", Args().u(first).u(6).u(0)) == 6u);
    CHECK(call(e, "_lseek", Args().u(first).u(0).u(2)) == 11u);
    CHECK(call(e, "_lseek", Args().u(first).u(static_cast<uint32_t>(-5)).u(1)) == 6u);
    clear_err(e);
    CHECK(call(e, "_lseek", Args().u(first).u(static_cast<uint32_t>(-100)).u(0)) == kFail && err(e) == kEinval);
    CHECK(call(e, "_lseek", Args().u(first).u(0).u(3)) == kFail && err(e) == kEinval);
    CHECK(call(e, "_lseek", Args().u(99).u(0).u(0)) == kFail && err(e) == kEbadf && doserr(e) == 6u);
    CHECK(call(e, "_lseek", Args().u(1).u(0).u(0)) == kFail && err(e) == kEbadf);  // std descriptors are not in the table

    // _chsize
    CHECK(call(e, "_lseek", Args().u(wfd).u(4).u(0)) == 4u);
    e.fs.guard_log.clear();
    CHECK(call(e, "_chsize", Args().u(wfd).u(100)) == 0u && e.fs.nodes["c:\\game\\new.bin"].data.size() == 100u);
    CHECK(e.fs.guard_log.size() == 1u && e.fs.guard_log[0] == "_chsize:C:\\Game\\new.bin");
    CHECK(call(e, "_lseek", Args().u(wfd).u(0).u(1)) == 4u);  // the file position survives
    CHECK(call(e, "_chsize", Args().u(wfd).u(5)) == 0u && e.fs.nodes["c:\\game\\new.bin"].data.size() == 5u);
    e.fs.allow = false;
    clear_err(e);
    CHECK(call(e, "_chsize", Args().u(wfd).u(50)) == kFail && err(e) == kEacces && e.fs.nodes["c:\\game\\new.bin"].data.size() == 5u);
    e.fs.allow = true;
    CHECK(call(e, "_chsize", Args().u(first).u(3)) == kFail && err(e) == kEacces && e.fs.nodes["c:\\game\\a.txt"].data.size() == 11u);  // read only descriptor
    CHECK(call(e, "_chsize", Args().u(wfd).u(0xffffffffu)) == kFail && err(e) == kEinval);
    CHECK(call(e, "_chsize", Args().u(77).u(1)) == kFail && err(e) == kEbadf);
    e.host.destructive_file_guard = nullptr;
    CHECK(call(e, "_chsize", Args().u(wfd).u(50)) == kFail && err(e) == kEacces);  // no guard: fail closed
    e.host.destructive_file_guard = saved_guard;

    // _utime
    e.mem.w32(kStat, 1100000000u); e.mem.w32(kStat + 4, 1200000000u);
    const int closes = e.fs.closes;
    e.fs.guard_log.clear();
    CHECK(call(e, "_utime", Args().u(kA).u(kStat)) == 0u);
    CHECK(e.fs.nodes["c:\\game\\a.txt"].atime == 1100000000 && e.fs.nodes["c:\\game\\a.txt"].mtime == 1200000000);
    CHECK(e.fs.closes == closes + 1 && e.fs.guard_log.size() == 1u && e.fs.guard_log[0] == "_utime:C:\\Game\\a.txt");
    CHECK(call(e, "_utime", Args().u(kA).u(0)) == 0u && e.fs.nodes["c:\\game\\a.txt"].mtime >= 0);
    e.mem.w32(kStat, 0xffffffffu);
    clear_err(e);
    CHECK(call(e, "_utime", Args().u(kA).u(kStat)) == kFail && err(e) == kEinval);
    e.mem.w32(kStat, 5u);
    e.fs.nodes["c:\\game\\a.txt"].mtime = 77;
    e.fs.allow = false;
    CHECK(call(e, "_utime", Args().u(kA).u(kStat)) == kFail && err(e) == kEacces && e.fs.nodes["c:\\game\\a.txt"].mtime == 77);
    e.fs.allow = true;
    put_c(e, kB, "missing");
    CHECK(call(e, "_utime", Args().u(kB).u(kStat)) == kFail && err(e) == kEnoent);
    CHECK(call(e, "_utime", Args().u(kA).u(kEnd - 4)) == kFail && err(e) == kEinval);
    put_c(e, kB, "sub");
    CHECK(call(e, "_utime", Args().u(kB).u(kStat)) == 0u);  // directories take times too

    // descriptors are capped: fresh environment, 32 opens succeed and the 33rd fails
    {
        Env cap;
        put_c(cap, kA, "a.txt");
        uint32_t ok = 0;
        for (int i = 0; i < 40; ++i) if (call(cap, "_open", Args().u(kA).u(0).u(0)) != kFail) ++ok;
        CHECK(ok == 32u && err(cap) == kEmfile && cap.fs.open_files.size() == 32u);
    }
}

static void test_paths(Env& e) {
    auto full = [&](const char* rel) {
        put_c(e, kA, rel);
        e.mem.write_bytes(kOut, std::string(64, '\0').c_str(), 64);
        const uint32_t r = call(e, "_fullpath", Args().u(kOut).u(kA).u(64));
        return r ? get_c(e, r) : std::string("<null>");
    };
    CHECK(full("..\\x\\.\\y.txt") == "C:\\x\\y.txt");
    CHECK(full("sub/b.dat") == "C:\\Game\\sub\\b.dat");
    CHECK(full("D:\\a\\..\\..\\b") == "D:\\b");
    CHECK(full("") == "C:\\Game");
    CHECK(full("\\foo") == "C:\\foo");
    CHECK(full("d:foo") == "d:\\foo");
    CHECK(full("c:foo") == "C:\\Game\\foo");
    CHECK(full("\\\\srv\\share\\a\\..\\..\\..\\b") == "\\\\srv\\share\\b");
    CHECK(full("sub\\") == "C:\\Game\\sub\\");
    CHECK(full("a\\..\\..\\..\\..") == "C:\\");
    put_c(e, kA, "sub");
    const uint32_t made = call(e, "_fullpath", Args().u(0).u(kA).u(0));  // null destination allocates
    CHECK(made != 0u && get_c(e, made) == "C:\\Game\\sub");
    e.mem.w32(kOut, 0xaaaaaaaau);
    clear_err(e);
    CHECK(call(e, "_fullpath", Args().u(kOut).u(kA).u(11)) == 0u && err(e) == kErange && e.mem.r32(kOut) == 0xaaaaaaaau);  // needs 12 bytes
    CHECK(call(e, "_fullpath", Args().u(kOut).u(kA).u(12)) == kOut);
    CHECK(call(e, "_fullpath", Args().u(kRo).u(kA).u(64)) == 0u && err(e) == kEinval);
    CHECK(call(e, "_fullpath", Args().u(kEnd - 4).u(kA).u(64)) == 0u && err(e) == kEinval);  // buffer runs off the mapping
    e.mem.w8(kEnd - 1, 'x');
    CHECK(call(e, "_fullpath", Args().u(kOut).u(kEnd - 1).u(64)) == 0u);
    CHECK(call(e, "_fullpath", Args().u(kOut).u(kA).u(0)) == 0u && err(e) == kErange);
    e.mem.write_bytes(kBig, std::string(300, 'x').c_str(), 301);
    CHECK(call(e, "_fullpath", Args().u(kOut).u(kBig).u(64)) == 0u && err(e) == kErange);

    // _getcwd
    CHECK(call(e, "_getcwd", Args().u(kOut).u(100)) == kOut && get_c(e, kOut) == "C:\\Game");
    clear_err(e);
    CHECK(call(e, "_getcwd", Args().u(kOut).u(7)) == 0u && err(e) == kErange);
    CHECK(call(e, "_getcwd", Args().u(kOut).u(8)) == kOut);
    uint32_t heap_copy = call(e, "_getcwd", Args().u(0).u(0));
    CHECK(heap_copy != 0u && get_c(e, heap_copy) == "C:\\Game");
    heap_copy = call(e, "_getcwd", Args().u(0).u(64));
    CHECK(heap_copy != 0u && e.guest->heap.size_of(heap_copy) >= 64u);
    CHECK(call(e, "_getcwd", Args().u(0).u(3)) == 0u && err(e) == kErange);
    CHECK(call(e, "_getcwd", Args().u(0).u(1u << 20)) == 0u && err(e) == kEnomem);
    CHECK(call(e, "_getcwd", Args().u(kOut).u(0)) == 0u && err(e) == kEinval);
    CHECK(call(e, "_getcwd", Args().u(kOut).u(0xffffffffu)) == 0u && err(e) == kEinval);
    CHECK(call(e, "_getcwd", Args().u(kRo).u(64)) == 0u && err(e) == kEinval);
    CHECK(call(e, "_getcwd", Args().u(kEnd - 4).u(64)) == 0u);

    // _findfirst, _findnext, _findclose
    put_c(e, kA, "*.txt");
    e.mem.write_bytes(kFind, std::vector<uint8_t>(284, 0xee).data(), 284);
    const uint32_t h = call(e, "_findfirst", Args().u(kA).u(kFind));
    CHECK(h != kFail && e.fs.searches.size() == 1u);
    CHECK(e.mem.r32(kFind) == 0x80u && get_c(e, kFind + 20) == "a.txt" && e.mem.r32(kFind + 16) == 11u);
    CHECK(e.mem.r32(kFind + 4) == 1000000200u && e.mem.r32(kFind + 8) == 1000000100u && e.mem.r32(kFind + 12) == 1000000200u);
    CHECK(e.mem.r32(kFind + 280) == 0xeeeeeeeeu);
    clear_err(e);
    CHECK(call(e, "_findnext", Args().u(h).u(kRo)) == kFail && err(e) == kEinval);
    CHECK(call(e, "_findnext", Args().u(h).u(kEnd - 100)) == kFail && err(e) == kEinval);  // 280 bytes do not fit
    CHECK(call(e, "_findnext", Args().u(h).u(kFind)) == 0u && get_c(e, kFind + 20) == "ro.txt" && e.mem.r32(kFind) == 0x01u);  // not skipped
    clear_err(e);
    CHECK(call(e, "_findnext", Args().u(h).u(kFind)) == kFail && err(e) == kEnoent);
    CHECK(call(e, "_findclose", Args().u(h)) == 0u && e.fs.searches.empty());
    CHECK(call(e, "_findclose", Args().u(h)) == kFail && err(e) == kEinval);
    CHECK(call(e, "_findnext", Args().u(h).u(kFind)) == kFail && err(e) == kEinval);
    CHECK(call(e, "_findnext", Args().u(0x9999).u(kFind)) == kFail);
    put_c(e, kA, "*.zzz");
    clear_err(e);
    CHECK(call(e, "_findfirst", Args().u(kA).u(kFind)) == kFail && err(e) == kEnoent && e.fs.searches.empty());
    put_c(e, kA, "*.txt");
    CHECK(call(e, "_findfirst", Args().u(kA).u(kEnd - 100)) == kFail && err(e) == kEinval && e.fs.searches.empty());  // 280 bytes do not fit
    CHECK(call(e, "_findfirst", Args().u(kA).u(kRo)) == kFail && e.fs.searches.empty());
    CHECK(call(e, "_findfirst", Args().u(0).u(kFind)) == kFail && err(e) == kEinval);
    // The directory entry itself is reported with its attribute, and 32 searches may be open at once.
    put_c(e, kA, "su*");
    const uint32_t d = call(e, "_findfirst", Args().u(kA).u(kFind));
    CHECK(d != kFail && e.mem.r32(kFind) == 0x10u && get_c(e, kFind + 20) == "sub");
    call(e, "_findclose", Args().u(d));
    put_c(e, kA, "*.txt");
    uint32_t opened = 0;
    for (int i = 0; i < 40; ++i) if (call(e, "_findfirst", Args().u(kA).u(kFind)) != kFail) ++opened;
    CHECK(opened == 32u && err(e) == kEmfile && e.fs.searches.size() == 32u);
}

// Guard decisions are taken on the absolute path, so a traversal cannot hide from a policy written for absolute paths.
static void test_guard_paths(Env& e) {
    e.fs.deny_prefix = "c:\\protected";
    e.fs.guard_log.clear();
    clear_err(e);
    put_c(e, kA, "sub\\..\\..\\protected\\x.txt");
    CHECK(call(e, "remove", Args().u(kA)) == kFail && err(e) == kEacces && e.fs.nodes.count("c:\\protected\\x.txt") == 1u);
    CHECK(e.fs.guard_log.size() == 1u && e.fs.guard_log[0] == "remove:C:\\protected\\x.txt");
    CHECK(call(e, "_unlink", Args().u(kA)) == kFail && e.fs.nodes.count("c:\\protected\\x.txt") == 1u);
    put_c(e, kB, "../protected/new");
    CHECK(call(e, "_mkdir", Args().u(kB)) == kFail && err(e) == kEacces && e.fs.nodes.count("c:\\protected\\new") == 0u);
    CHECK(call(e, "_open", Args().u(kA).u(1).u(0)) == kFail && err(e) == kEacces);
    CHECK(call(e, "_open", Args().u(kB).u(0x100 | 1).u(0x80)) == kFail && e.fs.nodes.count("c:\\protected\\new") == 0u);
    put_c(e, kB, "a.txt");
    CHECK(call(e, "rename", Args().u(kB).u(kA)) == kFail && err(e) == kEacces && e.fs.nodes.count("c:\\game\\a.txt") == 1u);  // target is guarded
    CHECK(call(e, "rename", Args().u(kA).u(kB)) == kFail && e.fs.nodes.count("c:\\protected\\x.txt") == 1u);               // source is guarded
    e.mem.w32(kStat, 5u); e.mem.w32(kStat + 4, 5u);
    CHECK(call(e, "_utime", Args().u(kA).u(kStat)) == kFail && e.fs.nodes["c:\\protected\\x.txt"].mtime == 1000000200);
    for (const std::string& entry : e.fs.guard_log) CHECK(entry.find("..") == std::string::npos && entry.find('/') == std::string::npos);

    // The same traversal that stays inside the allowed tree is passed through, resolved.
    e.fs.guard_log.clear();
    put_c(e, kA, "sub\\..\\a.txt");
    CHECK(call(e, "remove", Args().u(kA)) == 0u && e.fs.nodes.count("c:\\game\\a.txt") == 0u);
    CHECK(e.fs.guard_log.size() == 1u && e.fs.guard_log[0] == "remove:C:\\Game\\a.txt");
    e.fs.add("C:\\Game\\a.txt", false, "hello world", 0x80);

    // A fully qualified path reaches the guard with its separators and dots normalised.
    e.fs.guard_log.clear();
    put_c(e, kA, "C:/Game/sub/b.dat");
    CHECK(call(e, "remove", Args().u(kA)) == 0u && e.fs.guard_log.size() == 1u && e.fs.guard_log[0] == "remove:C:\\Game\\sub\\b.dat");

    // An unresolvable relative path never reaches the guard and fails with the host's error; no guard fails closed first.
    e.fs.guard_log.clear();
    const auto saved_call = e.host.file_call;
    e.host.file_call = nullptr;
    put_c(e, kA, "rel.txt");
    clear_err(e);
    CHECK(call(e, "remove", Args().u(kA)) == kFail && err(e) == kEnosys && e.fs.guard_log.empty());
    e.host.file_call = saved_call;
    e.fs.deny_prefix.clear();
}

// _open, msvcrt_ext2_write, _lseek, msvcrt_ext2_read and msvcrt_ext2_close on one descriptor table.
static void test_fd_cycle(Env& e) {
    Guest& g = *e.guest;
    Cpu& cpu = *e.cpu;
    CHECK(!msvcrt_ext2_read(g, cpu, 0, kBuf, 4) && !msvcrt_ext2_write(g, cpu, 1, kBuf, 4) && !msvcrt_ext2_close(g, cpu, 2));
    CHECK(!msvcrt_ext2_read(g, cpu, -1, kBuf, 4) && !msvcrt_ext2_close(g, cpu, 3) && !msvcrt_ext2_write(g, cpu, 99, kBuf, 4));

    put_c(e, kA, "cycle.bin");
    const uint32_t fd = call(e, "_open", Args().u(kA).u(0x8000 | 0x100 | 2).u(0x80));  // O_BINARY | O_CREAT | O_RDWR
    CHECK(fd != kFail);
    const int32_t ifd = static_cast<int32_t>(fd);
    put_c(e, kB, "hello");
    clear_err(e);
    CHECK(msvcrt_ext2_write(g, cpu, ifd, kB, 5) == std::optional<int32_t>(5));
    CHECK(e.fs.nodes["c:\\game\\cycle.bin"].data == "hello");
    CHECK(call(e, "_lseek", Args().u(fd).u(0).u(1)) == 5u);
    CHECK(call(e, "_lseek", Args().u(fd).u(0).u(0)) == 0u);
    e.mem.write_bytes(kOut, std::string(16, 'z').c_str(), 16);
    CHECK(msvcrt_ext2_read(g, cpu, ifd, kOut, 16) == std::optional<int32_t>(5));
    CHECK(std::string(reinterpret_cast<const char*>(e.mem.read_bytes(kOut, 6).data()), 6) == "helloz");  // nothing past the data
    CHECK(msvcrt_ext2_read(g, cpu, ifd, kOut, 16) == std::optional<int32_t>(0));  // end of file
    CHECK(msvcrt_ext2_read(g, cpu, ifd, kOut, 0) == std::optional<int32_t>(0) && msvcrt_ext2_write(g, cpu, ifd, kB, 0) == std::optional<int32_t>(0));

    // Argument checks
    clear_err(e);
    CHECK(msvcrt_ext2_read(g, cpu, ifd, kOut, 0x80000000u) == std::optional<int32_t>(-1) && err(e) == kEinval);
    CHECK(msvcrt_ext2_write(g, cpu, ifd, kB, 0xffffffffu) == std::optional<int32_t>(-1) && err(e) == kEinval);
    clear_err(e);
    CHECK(msvcrt_ext2_read(g, cpu, ifd, kRo, 4) == std::optional<int32_t>(-1) && err(e) == kEinval);  // read only page
    CHECK(msvcrt_ext2_read(g, cpu, ifd, kEnd - 2, 8) == std::optional<int32_t>(-1));                    // runs off the mapping
    CHECK(msvcrt_ext2_read(g, cpu, ifd, 0, 4) == std::optional<int32_t>(-1));
    CHECK(msvcrt_ext2_write(g, cpu, ifd, kEnd - 2, 8) == std::optional<int32_t>(-1) && err(e) == kEinval);
    CHECK(msvcrt_ext2_write(g, cpu, ifd, 0, 4) == std::optional<int32_t>(-1));
    CHECK(e.fs.nodes["c:\\game\\cycle.bin"].data == "hello");

    // Direction follows the open flags.
    put_c(e, kA, "a.txt");
    const uint32_t rfd = call(e, "_open", Args().u(kA).u(0x8000).u(0));  // O_RDONLY
    const uint32_t wfd = call(e, "_open", Args().u(kA).u(0x8000 | 1).u(0));  // O_WRONLY
    CHECK(rfd != kFail && wfd != kFail);
    clear_err(e);
    CHECK(msvcrt_ext2_write(g, cpu, static_cast<int32_t>(rfd), kB, 2) == std::optional<int32_t>(-1) && err(e) == kEbadf);
    clear_err(e);
    CHECK(msvcrt_ext2_read(g, cpu, static_cast<int32_t>(wfd), kOut, 2) == std::optional<int32_t>(-1) && err(e) == kEbadf);
    CHECK(e.fs.nodes["c:\\game\\a.txt"].data == "hello world");
    CHECK(msvcrt_ext2_read(g, cpu, static_cast<int32_t>(rfd), kOut, 5) == std::optional<int32_t>(5) && get_c(e, kOut).substr(0, 5) == "hello");
    CHECK(msvcrt_ext2_close(g, cpu, static_cast<int32_t>(rfd)) == std::optional<int32_t>(0));
    CHECK(msvcrt_ext2_close(g, cpu, static_cast<int32_t>(wfd)) == std::optional<int32_t>(0));

    // O_APPEND writes land at the end whatever the position.
    const uint32_t afd = call(e, "_open", Args().u(kA).u(0x8000 | 0x8 | 1).u(0));
    CHECK(afd != kFail && call(e, "_lseek", Args().u(afd).u(0).u(0)) == 0u);
    put_c(e, kB, "!!");
    CHECK(msvcrt_ext2_write(g, cpu, static_cast<int32_t>(afd), kB, 2) == std::optional<int32_t>(2));
    CHECK(e.fs.nodes["c:\\game\\a.txt"].data == "hello world!!");
    CHECK(msvcrt_ext2_close(g, cpu, static_cast<int32_t>(afd)) == std::optional<int32_t>(0));

    // Close releases the host handle and the slot; the descriptor is then unknown to every helper and to _lseek.
    const size_t open_before = e.fs.open_files.size();
    CHECK(msvcrt_ext2_close(g, cpu, ifd) == std::optional<int32_t>(0));
    CHECK(e.fs.open_files.size() + 1u == open_before);
    CHECK(!msvcrt_ext2_close(g, cpu, ifd) && !msvcrt_ext2_read(g, cpu, ifd, kOut, 1) && !msvcrt_ext2_write(g, cpu, ifd, kB, 1));
    clear_err(e);
    CHECK(call(e, "_lseek", Args().u(fd).u(0).u(0)) == kFail && err(e) == kEbadf);
    const uint32_t again = call(e, "_open", Args().u(kA).u(0).u(0));
    CHECK(again == fd);  // the lowest free slot is reused
    CHECK(msvcrt_ext2_close(g, cpu, static_cast<int32_t>(again)) == std::optional<int32_t>(0));

    // A host failure on close still frees the slot and reports the error.
    const uint32_t doomed = call(e, "_open", Args().u(kA).u(0).u(0));
    e.fs.open_files.clear();
    clear_err(e);
    CHECK(msvcrt_ext2_close(g, cpu, static_cast<int32_t>(doomed)) == std::optional<int32_t>(-1) && err(e) == kEbadf);
    CHECK(!msvcrt_ext2_close(g, cpu, static_cast<int32_t>(doomed)));

    // More than 32 sequential opens succeed once each is closed, and nothing is left open on the host.
    uint32_t ok = 0;
    for (int i = 0; i < 100; ++i) {
        const uint32_t d = call(e, "_open", Args().u(kA).u(0).u(0));
        if (d != kFail && msvcrt_ext2_close(g, cpu, static_cast<int32_t>(d)) == std::optional<int32_t>(0)) ++ok;
    }
    CHECK(ok == 100u && e.fs.open_files.empty());
    // Held descriptors still hit the cap, and freeing one makes room.
    std::vector<uint32_t> held;
    for (int i = 0; i < 40; ++i) { const uint32_t d = call(e, "_open", Args().u(kA).u(0).u(0)); if (d != kFail) held.push_back(d); }
    CHECK(held.size() == 32u && err(e) == kEmfile);
    CHECK(msvcrt_ext2_close(g, cpu, static_cast<int32_t>(held[7])) == std::optional<int32_t>(0));
    CHECK(call(e, "_open", Args().u(kA).u(0).u(0)) == held[7]);

    // Clean up held descriptors, then exercise the wired _write, _read and _close routes end to end.
    for (uint32_t d : held) CHECK(msvcrt_ext2_close(g, cpu, static_cast<int32_t>(d)) == std::optional<int32_t>(0));
    put_c(e, kA, "wired.bin");
    const uint32_t wfd2 = call(e, "_open", Args().u(kA).u(0x8000 | 0x100 | 2).u(0x80));
    CHECK(wfd2 != kFail);
    put_c(e, kB, "wired-ok");
    CHECK(call(e, "_write", Args().u(wfd2).u(kB).u(8)) == 8u);
    CHECK(call(e, "_lseek", Args().u(wfd2).u(0).u(0)) == 0u);
    static const char zeros[8] = {};
    e.mem.write_bytes(kOut, zeros, 8);
    CHECK(call(e, "_read", Args().u(wfd2).u(kOut).u(8)) == 8u && get_c(e, kOut).substr(0, 8) == "wired-ok");
    CHECK(call(e, "_close", Args().u(wfd2)) == 0u);
    clear_err(e);
    CHECK(call(e, "_read", Args().u(wfd2).u(kOut).u(4)) == kFail && err(e) == kEbadf);
    CHECK(call(e, "_close", Args().u(wfd2)) == kFail && err(e) == kEbadf);
}

// _setjmp records its capture where _setjmp3 does, so longjmp applies the same callback-frame check to both.
static bool longjmp_throws(Env& e, uint32_t buf) {
    const uint32_t esp = e.cpu->reg[ESP];
    e.mem.w32(esp + 4u, buf);
    e.mem.w32(esp + 8u, 1u);
    bool threw = false;
    try {
        e.reg.map.at({"msvcrt.dll", "longjmp"}).fn(*e.cpu);
    } catch (const Fault&) {
        threw = true;
    }
    return threw;
}

static void test_setjmp_capture(Env& e) {
    e.mem.w32(kStack, 0x401234u);
    e.cpu->reg[EBP] = 0x11u; e.cpu->reg[EBX] = 0x22u; e.cpu->reg[EDI] = 0x33u; e.cpu->reg[ESI] = 0x44u;
    e.cpu->call_entry_esps.clear();
    constexpr uint32_t kCopy = kBuf2 + 0x100;
    CHECK(call(e, "_setjmp", Args().u(kBuf).u(0)) == 0u);
    CHECK(call(e, "_setjmp3", Args().u(kBuf2).u(0)) == 0u);
    for (uint32_t i = 0; i < 9; ++i) { CHECK(e.mem.r32(kBuf + 4u * i) == e.mem.r32(kBuf2 + 4u * i)); e.mem.w32(kCopy + 4u * i, e.mem.r32(kBuf + 4u * i)); }

    // A host callback frame entered after the capture sits above it: both captures refuse to unwind across it. The
    // callback's entry esp is above the captured esp, so the stack floor alone would let the jump through.
    e.cpu->call_entry_esps.push_back(kStack + 0x800u);
    CHECK(longjmp_throws(e, kBuf));
    CHECK(longjmp_throws(e, kBuf2));
    // An unrecorded copy of the same words has nothing to compare against and passes the floor check.
    const uint32_t saved_esp = e.cpu->reg[ESP];
    CHECK(!longjmp_throws(e, kCopy));
    CHECK(e.cpu->reg[EAX] == 1u && e.cpu->eip == 0x401234u && e.cpu->reg[ESP] == kStack + 4u);
    e.cpu->reg[ESP] = saved_esp;
    e.cpu->call_entry_esps.clear();

    // Captured inside the callback (same depth), the jump is allowed for both.
    e.cpu->call_entry_esps.push_back(kStack + 0x800u);
    CHECK(call(e, "_setjmp", Args().u(kBuf).u(0)) == 0u);
    CHECK(call(e, "_setjmp3", Args().u(kBuf2).u(0)) == 0u);
    CHECK(!longjmp_throws(e, kBuf));
    e.cpu->reg[ESP] = saved_esp;
    CHECK(!longjmp_throws(e, kBuf2));
    e.cpu->reg[ESP] = saved_esp;
    // Leaving that callback and capturing again at depth 0 restores the first behaviour for the recorded buffer.
    e.cpu->call_entry_esps.clear();
    CHECK(call(e, "_setjmp", Args().u(kBuf).u(0)) == 0u);
    e.cpu->call_entry_esps.push_back(kStack + 0x800u);
    CHECK(longjmp_throws(e, kBuf));
    e.cpu->call_entry_esps.clear();
    e.cpu->reg[ESP] = saved_esp;
}

int main() {
    test_registration();
    {
        auto env = std::make_unique<Env>();
        test_math(*env);
        test_strings(*env);
        test_time(*env);
        test_runtime(*env);
        test_stdio(*env);
    }
    {
        auto env = std::make_unique<Env>();
        test_files(*env);
    }
    {
        auto env = std::make_unique<Env>();
        test_paths(*env);
    }
    {
        auto env = std::make_unique<Env>();
        test_guard_paths(*env);
    }
    {
        auto env = std::make_unique<Env>();
        test_fd_cycle(*env);
    }
    {
        auto env = std::make_unique<Env>();
        test_setjmp_capture(*env);
    }
    std::printf("x86-msvcrt-ext2: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
