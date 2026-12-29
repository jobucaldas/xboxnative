// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device checks for the PE32 runtime surface: VirtualQuery image metadata (MEM_IMAGE for the main
// executable, loaded guest DLLs and OS modules), the direction flag guard at host calls and its one-time
// diagnostic, worker eflags isolation, IsProcessorFeaturePresent ids, and load_dll's drive-qualified companion
// lookup and loaded basename fallback. Built with ASan and UBSan by x86-runtime-image-df.sh.
#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>
#include "../host/x86/x86_guest.h"

#if !defined(__linux__) || !defined(__x86_64__)
#error "x86-runtime-image-df runs off-device on Linux x86-64"
#endif

using namespace x86;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

static constexpr uint32_t PAGE = Memory::PAGE, TEB = 0x2000, MBI = 0x2c00;
static constexpr uint32_t MEM_FREE = 0x10000, MEM_COMMIT = 0x1000, MEM_PRIVATE = 0x20000, MEM_IMAGE = 0x1000000;
static constexpr uint32_t PAGE_EXECUTE_WRITECOPY = 0x80;

struct Env {
    Memory mem; ThunkTable table; Host host; Registry reg; Guest guest{mem, host, reg}; Cpu cpu{mem, table};
    using Fn = std::function<uint32_t(Cpu&)>;
    Env() {
        map_thunk_page(mem, table);
        guest.register_all();
        guest.cur_teb = TEB;
        mem.map(TEB, PAGE, PROT_R | PROT_W);
        cpu.fs_base = TEB; cpu.reg[ESP] = TEB + 0x800;
    }
    Fn* route(const char* dll, const char* name) {
        auto it = reg.map.find({dll, name});
        return it == reg.map.end() ? nullptr : &it->second.fn;
    }
    uint32_t call(Fn& fn, std::initializer_list<uint32_t> args) {
        unsigned i = 0;
        for (uint32_t v : args) mem.w32(cpu.reg[ESP] + 4 + 4 * i++, v);
        mem.w32(TEB + 0x34, 0);
        return fn(cpu);
    }
    struct Info { uint32_t base, allocation_base, alloc_protect, size, state, protect, type; };
    Info decode() {
        return {mem.r32(MBI), mem.r32(MBI + 4), mem.r32(MBI + 8), mem.r32(MBI + 12), mem.r32(MBI + 16), mem.r32(MBI + 20), mem.r32(MBI + 24)};
    }
    Info query(uint32_t addr) {
        Fn* q = route("kernel32.dll", "virtualquery");
        if (!q) { CHECK(q != nullptr); return {}; }
        call(*q, {addr, MBI, 28});
        return decode();
    }
    Info query_ex(uint32_t addr) {
        Fn* q = route("kernel32.dll", "virtualqueryex");
        if (!q) { CHECK(q != nullptr); return {}; }
        call(*q, {0xFFFFFFFFu, addr, MBI, 28});
        return decode();
    }
};

// ---- VirtualQuery image metadata ----

static void virtual_query_checks() {
    // The running executable: three pages (RX, RX, RW) inside SizeOfImage, one RW page just past it.
    Env e;
    e.guest.image_base = 0x00400000u; e.guest.image_size = 0x3000;
    e.mem.map(0x00400000u, 2 * PAGE, PROT_R | PROT_X);
    e.mem.map(0x00402000u, PAGE, PROT_R | PROT_W);
    e.mem.map(0x00403000u, PAGE, PROT_R | PROT_W);
    auto i = e.query(0x00400000u);
    CHECK(i.type == MEM_IMAGE && i.allocation_base == 0x00400000u && i.alloc_protect == PAGE_EXECUTE_WRITECOPY);
    CHECK(i.state == MEM_COMMIT && i.base == 0x00400000u && i.protect == 0x20 && i.size == 2 * PAGE);  // the two RX pages are one region
    i = e.query(0x00401234u);
    CHECK(i.type == MEM_IMAGE && i.base == 0x00401000u && i.allocation_base == 0x00400000u && i.size == PAGE);
    i = e.query(0x00402000u);
    CHECK(i.type == MEM_IMAGE && i.allocation_base == 0x00400000u && i.protect == 0x04 && i.size == PAGE);  // the RW section stops at SizeOfImage
    i = e.query(0x00403000u);
    CHECK(i.type == MEM_PRIVATE && i.allocation_base == 0x00403000u);
    i = e.query_ex(0x00400000u);
    CHECK(i.type == MEM_IMAGE && i.allocation_base == 0x00400000u && i.alloc_protect == PAGE_EXECUTE_WRITECOPY && i.size == 2 * PAGE);
    i = e.query_ex(0x00403000u);
    CHECK(i.type == MEM_PRIVATE);

    // Unknown SizeOfImage: the 16 MiB window of in_exe_image applies.
    Env u;
    u.guest.image_base = 0x00400000u; u.guest.image_size = 0;
    u.mem.map(0x00400000u, 3 * PAGE, PROT_R | PROT_W);
    i = u.query(0x00402000u);
    CHECK(i.type == MEM_IMAGE && i.allocation_base == 0x00400000u && i.size == PAGE);
    i = u.query(0x00400000u);
    CHECK(i.type == MEM_IMAGE && i.size == 3 * PAGE);

    // A harness with no executable (image_base 0) never reports MEM_IMAGE for a plain mapped page.
    Env z;
    z.mem.map(0x00010000u, 2 * PAGE, PROT_R | PROT_W);
    CHECK(z.guest.image_base == 0);
    i = z.query(0x00010000u);
    CHECK(i.type == MEM_PRIVATE && i.allocation_base == 0x00010000u && i.state == MEM_COMMIT);
    i = z.query(TEB);
    CHECK(i.type == MEM_PRIVATE);

    // A loaded guest DLL, with a section boundary inside it.
    Env d;
    Dll& dll = d.guest.dlls["sample.dll"];
    dll.image.base = 0x30000000u; dll.image.size = 0x3000;
    d.mem.map(0x30000000u, PAGE, PROT_R);
    d.mem.map(0x30001000u, 2 * PAGE, PROT_R | PROT_W);
    i = d.query(0x30001800u);
    CHECK(i.type == MEM_IMAGE && i.base == 0x30001000u && i.allocation_base == 0x30000000u);
    CHECK(i.alloc_protect == PAGE_EXECUTE_WRITECOPY && i.size == 2 * PAGE && i.protect == 0x04);
    i = d.query(0x30000000u);
    CHECK(i.type == MEM_IMAGE && i.allocation_base == 0x30000000u && i.size == PAGE && i.protect == 0x02);
    d.mem.map(0x30003000u, PAGE, PROT_R | PROT_W);  // mapped, past SizeOfImage
    CHECK(d.query(0x30003000u).type == MEM_PRIVATE);
    Dll& empty = d.guest.dlls["zero.dll"];  // an image of unknown size claims nothing
    empty.image.base = 0x31000000u; empty.image.size = 0;
    d.mem.map(0x31000000u, PAGE, PROT_R | PROT_W);
    CHECK(d.query(0x31000000u).type == MEM_PRIVATE);

    // An OS module image.
    Env o;
    const uint32_t handle = o.guest.os_module_handle("kernel32.dll", o.table);
    i = o.query(handle);
    CHECK(i.type == MEM_IMAGE && i.allocation_base == handle && i.alloc_protect == PAGE_EXECUTE_WRITECOPY && i.base == handle);
    CHECK(i.size >= PAGE && i.size <= Guest::kOsModuleStride);
    i = o.query(handle + 0x10);
    CHECK(i.type == MEM_IMAGE && i.base == handle && i.allocation_base == handle);

    // Free memory and VirtualAlloc reservations keep their answers.
    Env f;
    i = f.query(0x50000000u);
    CHECK(i.state == MEM_FREE && i.allocation_base == 0x50000000u);
    Env::Fn* alloc = f.route("kernel32.dll", "virtualalloc");
    CHECK(alloc != nullptr);
    if (alloc) {
        const uint32_t p = f.call(*alloc, {0, 0x2000, 0x3000, 0x04});
        CHECK(p != 0);
        i = f.query(p);
        CHECK(i.type == MEM_PRIVATE && i.allocation_base == p && i.size == 2 * PAGE && i.state == MEM_COMMIT);
    }
}

// ---- Direction flag at host calls ----

static void df_host_call_checks() {
    Memory mem; ThunkTable table; map_thunk_page(mem, table);
    Cpu cpu(mem, table);
    mem.map(0x10000, PAGE, PROT_R | PROT_W);
    bool df_seen_by_handler = true;
    unsigned handler_runs = 0;
    const uint32_t stub = table.add({"probe.dll", "Probe", Conv::Cdecl, 0, [&](Cpu& c) -> uint32_t {
        df_seen_by_handler = (c.eflags & DF) != 0; ++handler_runs; return 7; }});
    struct Report { uint32_t stub, ret; std::string label; };
    std::vector<Report> reports;
    cpu.on_df_at_host_call = [&](uint32_t s, uint32_t r, const std::string& label) { reports.push_back({s, r, label}); };
    auto enter = [&](uint32_t ret_eip, uint32_t flags) {
        cpu.reg[ESP] = 0x10800; mem.w32(0x10800, ret_eip);
        cpu.eip = stub; cpu.eflags = flags;
        cpu.host_call(table.entries[0]);
    };

    enter(0x1234, 2);  // DF clear: nothing is reported, the handler runs, the return is taken
    CHECK(reports.empty() && !cpu.df_at_host_call_logged && handler_runs == 1 && !df_seen_by_handler);
    CHECK(cpu.eip == 0x1234 && cpu.reg[EAX] == 7);

    enter(0x2345, 2 | DF);  // DF set: reported once, cleared before the handler runs
    CHECK(reports.size() == 1 && cpu.df_at_host_call_logged);
    CHECK(reports[0].stub == stub && reports[0].ret == 0x2345 && reports[0].label == "probe.dll!Probe");
    CHECK(handler_runs == 2 && !df_seen_by_handler && !(cpu.eflags & DF) && (cpu.eflags & 2));
    CHECK(cpu.eip == 0x2345);

    enter(0x3456, 2 | DF | CF);  // a repeat still clears DF (and keeps the other flags) without a second report
    CHECK(reports.size() == 1 && handler_runs == 3 && !df_seen_by_handler);
    CHECK(!(cpu.eflags & DF) && (cpu.eflags & CF));

    // No callback installed: DF is cleared and nothing throws.
    Cpu quiet(mem, table);
    quiet.reg[ESP] = 0x10800; mem.w32(0x10800, 0x4567); quiet.eip = stub; quiet.eflags = 2 | DF;
    quiet.host_call(table.entries[0]);
    CHECK(!(quiet.eflags & DF) && quiet.df_at_host_call_logged && quiet.eip == 0x4567 && !df_seen_by_handler);
}

// ---- Worker eflags isolation ----

enum class Exit { Return, ThreadExit, ThreadPark };

static void worker_eflags_checks() {
    for (Exit how : {Exit::Return, Exit::ThreadExit, Exit::ThreadPark}) {
        Env e;
        uint32_t seen = 0;
        const uint32_t body = e.table.add({"probe.dll", "Body", Conv::Stdcall, 1, [&e, &seen, how](Cpu& c) -> uint32_t {
            seen = c.eflags;
            c.eflags |= DF | CF;  // a worker that leaves DF and other flags changed
            if (how == Exit::ThreadExit) { e.guest.thread_exit_code = 5; throw Guest::ThreadExit{}; }
            if (how == Exit::ThreadPark) throw Guest::ThreadPark{};
            return 9; }});
        const uint32_t handle = 0x1234;
        e.guest.thread_ids[handle] = 77;
        e.guest.pending_threads.push_back({handle, body, 0});
        e.cpu.eflags = 2 | ZF | SF;
        e.guest.run_pending_threads(e.cpu);
        CHECK(e.guest.pending_threads.empty());
        CHECK(e.cpu.eflags == (2 | ZF | SF));  // restored: no DF, CF or any other worker flag leaks out
        CHECK(!(seen & DF));                    // the body started with DF clear
        const auto code = e.guest.thread_exit_codes.find(handle);
        if (how == Exit::Return) CHECK(code != e.guest.thread_exit_codes.end() && code->second == 9);
        if (how == Exit::ThreadExit) CHECK(code != e.guest.thread_exit_codes.end() && code->second == 5);
        if (how == Exit::ThreadPark) CHECK(code == e.guest.thread_exit_codes.end());
    }
    // A caller that itself had DF set gets it back untouched.
    Env e;
    const uint32_t body = e.table.add({"probe.dll", "Body", Conv::Stdcall, 1, [](Cpu&) -> uint32_t { return 0; }});
    e.guest.thread_ids[1] = 2;
    e.guest.pending_threads.push_back({1, body, 0});
    e.cpu.eflags = 2 | DF;
    e.guest.run_pending_threads(e.cpu);
    CHECK(e.cpu.eflags == (2 | DF));
}

// ---- IsProcessorFeaturePresent ----

static void processor_feature_checks() {
    Env e;
    Env::Fn* fn = e.route("kernel32.dll", "isprocessorfeaturepresent");
    CHECK(fn != nullptr);
    if (!fn) return;
    for (uint32_t id : {2u, 3u, 6u, 8u, 10u, 12u}) CHECK(e.call(*fn, {id}) == 1u);
    for (uint32_t id : {0u, 1u, 4u, 5u, 7u, 9u, 11u, 13u, 14u, 17u, 23u, 36u, 0xFFFFFFFFu}) CHECK(e.call(*fn, {id}) == 0u);
}

// ---- load_dll companion lookup ----

// A PE32 DLL with one readable, writable data section (RVA 0x1000).
// exports: name -> RVA, all outside the export directory so none is a forwarder.
// imports: one descriptor per (dll, symbol); import i's IAT slot is at RVA iat_rva(i).
struct Export { std::string name; uint32_t rva; };
struct Import { std::string dll, sym; };
static uint32_t iat_rva(unsigned i) { return 0x1580 + 0x10 * i; }
static std::vector<uint8_t> make_dll(uint32_t base, const std::string& self, const std::vector<Export>& exports,
                                     const std::vector<Import>& imports) {
    std::vector<uint8_t> f(0x1200, 0);
    auto put = [&f](size_t at, uint32_t v, int n) { for (int i = 0; i < n; ++i) f[at + i] = uint8_t(v >> (8 * i)); };
    auto str = [&f](size_t at, const std::string& v) { std::memcpy(&f[at], v.c_str(), v.size() + 1); };
    auto at = [](uint32_t rva) { return size_t(rva - 0x1000 + 0x200); };  // section RVA 0x1000 is file 0x200
    put(0, 0x5a4d, 2); put(0x3c, 0x80, 4);
    put(0x80, 0x4550, 4); put(0x84, 0x14c, 2); put(0x86, 1, 2); put(0x94, 224, 2); put(0x96, 0x2102, 2);
    const size_t opt = 0x98;
    put(opt, 0x10b, 2); put(opt + 28, base, 4); put(opt + 32, 0x1000, 4); put(opt + 36, 0x200, 4);
    put(opt + 56, 0x2000, 4); put(opt + 60, 0x200, 4); put(opt + 92, 16, 4);
    if (!exports.empty()) { put(opt + 96, 0x1200, 4); put(opt + 100, 40, 4); }
    if (!imports.empty()) { put(opt + 104, 0x1400, 4); put(opt + 108, uint32_t(20 * (imports.size() + 1)), 4); }
    const size_t sec = opt + 224;
    std::memcpy(&f[sec], ".data", 5); put(sec + 8, 0x1000, 4); put(sec + 12, 0x1000, 4);
    put(sec + 16, 0x1000, 4); put(sec + 20, 0x200, 4); put(sec + 36, 0xc0000040u, 4);
    if (!exports.empty()) {
        const size_t n = exports.size(), dir = at(0x1200);
        put(dir + 12, 0x1380, 4); put(dir + 16, 1, 4); put(dir + 20, uint32_t(n), 4); put(dir + 24, uint32_t(n), 4);
        put(dir + 28, 0x1240, 4); put(dir + 32, 0x1260, 4); put(dir + 36, 0x1280, 4);
        for (size_t i = 0; i < n; ++i) {
            put(at(0x1240 + uint32_t(4 * i)), exports[i].rva, 4);
            put(at(0x1260 + uint32_t(4 * i)), 0x12a0 + uint32_t(0x10 * i), 4);
            put(at(0x1280 + uint32_t(2 * i)), uint32_t(i), 2);
            str(at(0x12a0 + uint32_t(0x10 * i)), exports[i].name);
        }
        str(at(0x1380), self);
    }
    for (size_t i = 0; i < imports.size(); ++i) {
        const uint32_t desc = 0x1400 + uint32_t(20 * i), ilt = 0x1500 + uint32_t(0x10 * i), iat = iat_rva(unsigned(i));
        const uint32_t hint = 0x1600 + uint32_t(0x40 * i), dll = hint + 0x20;
        put(at(desc), ilt, 4); put(at(desc) + 12, dll, 4); put(at(desc) + 16, iat, 4);
        put(at(ilt), hint, 4); put(at(iat), hint, 4);
        put(at(hint), 0, 2); str(at(hint + 2), imports[i].sym); str(at(dll), imports[i].dll);
    }
    return f;
}

using Files = std::map<std::string, std::vector<uint8_t>>;
struct Loader {
    Memory mem; ThunkTable table; Registry reg;
    std::map<std::string, Dll> loaded;
    std::vector<std::string> order, asked, asked_external;
    Loader() { mem.map(0x1000, 0x30000, PROT_R | PROT_W); map_thunk_page(mem, table); }
    DllSource reader(const Files& files, std::vector<std::string>& log) {
        return [&files, &log](const std::string& name) {
            log.push_back(name);
            auto f = files.find(name);
            return f == files.end() ? std::vector<uint8_t>{} : f->second;
        };
    }
    uint32_t slot(const std::string& key, unsigned i) { return mem.r32(loaded.at(key).image.base + iat_rva(i)); }
};
static size_t count(const std::vector<std::string>& v, const std::string& s) { size_t n = 0; for (const auto& e : v) n += e == s; return n; }

static void drive_qualified_checks() {
    Files files = {
        {"c:/ext/ext.dll", make_dll(0x30000000u, "ext.dll", {}, {{"b.dll", "bdata"}})},
        {"c:/ext/ext2.dll", make_dll(0x30010000u, "ext2.dll", {}, {{"b.dll", "bdata"}})},
        {"c:/ext/b.dll", make_dll(0x30020000u, "b.dll", {{"bdata", 0x1100}}, {})},   // the importer's neighbour
        {"b.dll", make_dll(0x30030000u, "b.dll", {{"bdata", 0x1110}}, {})},          // the app-root copy: must lose
    };
    Loader l;
    DllSource source = l.reader(files, l.asked);
    auto external = l.reader(files, l.asked_external);

    // The companion is read through external_source (the host's allowed-folder policy), never through the app source.
    load_dll(l.mem, l.table, l.reg, files["c:/ext/ext.dll"], source, l.loaded, 0, &l.order, nullptr, "c:/ext/ext.dll", nullptr, external);
    CHECK(l.asked_external == (std::vector<std::string>{"c:/ext/b.dll"}));
    CHECK(l.asked.empty());
    CHECK(l.loaded.count("c:/ext/b.dll") && !l.loaded.count("b.dll"));
    CHECK(l.order == (std::vector<std::string>{"c:/ext/b.dll"}));
    CHECK(l.loaded.at("c:/ext/b.dll").host_name == "c:/ext/b.dll");
    CHECK(l.slot("c:/ext/ext.dll", 0) == 0x30020000u + 0x1100);
    CHECK(l.loaded.at("c:/ext/ext.dll").image.unresolved.empty() && l.loaded.at("c:/ext/b.dll").refs == 1);

    // A second importer from the same folder reuses it: one more reference, no second read.
    load_dll(l.mem, l.table, l.reg, files["c:/ext/ext2.dll"], source, l.loaded, 0, &l.order, nullptr, "c:/ext/ext2.dll", nullptr, external);
    CHECK(count(l.asked_external, "c:/ext/b.dll") == 1 && l.asked.empty());
    CHECK(l.loaded.at("c:/ext/b.dll").refs == 2 && l.slot("c:/ext/ext2.dll", 0) == 0x30020000u + 0x1100);
    CHECK(l.order == (std::vector<std::string>{"c:/ext/b.dll"}));

    // external_source refuses the companion: the bare name comes from the app source, as before.
    Loader r;
    DllSource rsource = r.reader(files, r.asked);
    auto refuse = [&r](const std::string& name) { r.asked_external.push_back(name); return std::vector<uint8_t>{}; };
    load_dll(r.mem, r.table, r.reg, files["c:/ext/ext.dll"], rsource, r.loaded, 0, &r.order, nullptr, "c:/ext/ext.dll", nullptr, refuse);
    CHECK(r.asked_external == (std::vector<std::string>{"c:/ext/b.dll"}));
    CHECK(r.asked == (std::vector<std::string>{"b.dll"}));
    CHECK(r.loaded.count("b.dll") && !r.loaded.count("c:/ext/b.dll"));
    CHECK(r.slot("c:/ext/ext.dll", 0) == 0x30030000u + 0x1110);

    // No external_source at all behaves as a refusal and never reaches the app source for the nested name.
    Loader n;
    DllSource nsource = n.reader(files, n.asked);
    load_dll(n.mem, n.table, n.reg, files["c:/ext/ext.dll"], nsource, n.loaded, 0, &n.order, nullptr, "c:/ext/ext.dll");
    CHECK(n.asked == (std::vector<std::string>{"b.dll"}) && n.loaded.count("b.dll") && !n.loaded.count("c:/ext/b.dll"));

    // An app-relative importer still reads its companion through the app source, never external_source.
    Files app = {
        {"bin/a.dll", make_dll(0x30040000u, "a.dll", {}, {{"b.dll", "bdata"}})},
        {"bin/b.dll", make_dll(0x30050000u, "b.dll", {{"bdata", 0x1100}}, {})},
    };
    Loader a;
    DllSource asource = a.reader(app, a.asked);
    auto aexternal = a.reader(app, a.asked_external);
    load_dll(a.mem, a.table, a.reg, app["bin/a.dll"], asource, a.loaded, 0, &a.order, nullptr, "bin/a.dll", nullptr, aexternal);
    CHECK(a.asked == (std::vector<std::string>{"bin/b.dll"}) && a.asked_external.empty());
    CHECK(a.slot("bin/a.dll", 0) == 0x30050000u + 0x1100);

    // A companion of a drive-qualified companion is read the same way (external_source propagates).
    Files chain = {
        {"c:/ext/top.dll", make_dll(0x30060000u, "top.dll", {}, {{"mid.dll", "mfn"}})},
        {"c:/ext/mid.dll", make_dll(0x30070000u, "mid.dll", {{"mfn", 0x1100}}, {{"leaf.dll", "lfn"}})},
        {"c:/ext/leaf.dll", make_dll(0x30080000u, "leaf.dll", {{"lfn", 0x1100}}, {})},
    };
    Loader c;
    DllSource csource = c.reader(chain, c.asked);
    auto cexternal = c.reader(chain, c.asked_external);
    load_dll(c.mem, c.table, c.reg, chain["c:/ext/top.dll"], csource, c.loaded, 0, &c.order, nullptr, "c:/ext/top.dll", nullptr, cexternal);
    CHECK(c.asked_external == (std::vector<std::string>{"c:/ext/mid.dll", "c:/ext/leaf.dll"}) && c.asked.empty());
    CHECK(c.slot("c:/ext/mid.dll", 0) == 0x30080000u + 0x1100);
}

static void basename_fallback_checks() {
    Files files = {
        {"zz/b.dll", make_dll(0x30000000u, "b.dll", {{"bdata", 0x1100}}, {})},
        {"aa/b.dll", make_dll(0x30010000u, "b.dll", {{"bdata", 0x1110}}, {})},
        {"bin/xb.dll", make_dll(0x30020000u, "xb.dll", {{"bdata", 0x1120}}, {})},
        {"b.dll", make_dll(0x30030000u, "b.dll", {{"bdata", 0x1130}}, {})},
        {"root.dll", make_dll(0x30040000u, "root.dll", {}, {{"b.dll", "bdata"}})},
        {"other.dll", make_dll(0x30050000u, "other.dll", {}, {{"b.dll", "bdata"}})},
    };
    // The app root has no b.dll: the bare name answers to a loaded nested module of that file name.
    // zz/b.dll maps first, aa/b.dll second: the lowest map_index wins even though "aa/" sorts first in the table.
    Files no_root = files;
    no_root.erase("b.dll");
    Loader l;
    DllSource source = l.reader(no_root, l.asked);
    load_dll(l.mem, l.table, l.reg, files["zz/b.dll"], source, l.loaded, 0, &l.order, nullptr, "zz/b.dll");
    load_dll(l.mem, l.table, l.reg, files["aa/b.dll"], source, l.loaded, 0, &l.order, nullptr, "aa/b.dll");
    load_dll(l.mem, l.table, l.reg, files["bin/xb.dll"], source, l.loaded, 0, &l.order, nullptr, "bin/xb.dll");  // "xb.dll" is not "b.dll"
    CHECK(l.loaded.at("zz/b.dll").map_index < l.loaded.at("aa/b.dll").map_index);
    CHECK(l.asked.empty());

    load_dll(l.mem, l.table, l.reg, files["root.dll"], source, l.loaded, 0, &l.order, nullptr, "root.dll");
    CHECK(l.asked == (std::vector<std::string>{"b.dll"}));  // the app root is asked first and has nothing
    CHECK(!l.loaded.count("b.dll"));
    CHECK(l.slot("root.dll", 0) == 0x30000000u + 0x1100);
    CHECK(l.loaded.at("zz/b.dll").refs == 2 && l.loaded.at("aa/b.dll").refs == 1 && l.loaded.at("bin/xb.dll").refs == 1);

    load_dll(l.mem, l.table, l.reg, files["other.dll"], source, l.loaded, 0, &l.order, nullptr, "other.dll");
    CHECK(l.loaded.at("zz/b.dll").refs == 3 && l.slot("other.dll", 0) == 0x30000000u + 0x1100);
    CHECK(l.order.empty());  // a reuse is not a new load

    // The app root has a b.dll: it wins over an unrelated loaded subdirectory module and leaves its refcount alone.
    Loader n;
    DllSource nsource = n.reader(files, n.asked);
    load_dll(n.mem, n.table, n.reg, files["zz/b.dll"], nsource, n.loaded, 0, &n.order, nullptr, "zz/b.dll");
    load_dll(n.mem, n.table, n.reg, files["root.dll"], nsource, n.loaded, 0, &n.order, nullptr, "root.dll");
    CHECK(n.asked == (std::vector<std::string>{"b.dll"}) && n.loaded.count("b.dll"));
    CHECK(n.slot("root.dll", 0) == 0x30030000u + 0x1130 && n.loaded.at("b.dll").refs == 1);
    CHECK(n.loaded.at("zz/b.dll").refs == 1);
    CHECK(n.order == (std::vector<std::string>{"b.dll"}));

    // Nothing anywhere: the import stays unresolved and the load still succeeds.
    Loader m;
    DllSource msource = m.reader(no_root, m.asked);
    load_dll(m.mem, m.table, m.reg, files["root.dll"], msource, m.loaded, 0, &m.order, nullptr, "root.dll");
    CHECK(m.asked == (std::vector<std::string>{"b.dll"}) && !m.loaded.count("b.dll") && m.loaded.size() == 1);

    // A loaded bare "b.dll" beats a nested module of the same file name, and takes the one reference.
    Loader b;
    DllSource bsource = b.reader(files, b.asked);
    load_dll(b.mem, b.table, b.reg, files["zz/b.dll"], bsource, b.loaded, 0, &b.order, nullptr, "zz/b.dll");
    load_dll(b.mem, b.table, b.reg, files["b.dll"], bsource, b.loaded, 0, &b.order, nullptr, "b.dll");
    load_dll(b.mem, b.table, b.reg, files["root.dll"], bsource, b.loaded, 0, &b.order, nullptr, "root.dll");
    CHECK(b.loaded.at("b.dll").refs == 2 && b.loaded.at("zz/b.dll").refs == 1);
    CHECK(b.slot("root.dll", 0) == 0x30030000u + 0x1130);
}

int main() {
    virtual_query_checks();
    df_host_call_checks();
    worker_eflags_checks();
    processor_feature_checks();
    drive_qualified_checks();
    basename_fallback_checks();
    if (failures == 0) std::printf("X86-RUNTIME-IMAGE-DF PASS\n");
    return failures ? 1 : 0;
}
