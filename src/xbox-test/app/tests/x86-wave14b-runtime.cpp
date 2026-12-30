// SPDX-License-Identifier: GPL-3.0-or-later
// Offline checks for the PE32 runtime fixes of issue #579:
//   (1) refcounted aliased MapViewOfFile/UnmapViewOfFile/FlushViewOfFile over one mapping;
//   (2) HeapReAlloc flags (HEAP_REALLOC_IN_PLACE_ONLY, HEAP_ZERO_MEMORY), HeapSize and HeapValidate;
//   (3) ReadFileEx/WriteFileEx, QueueUserAPC and the alertable waits that run the queued APCs;
//   (4) msvcrt.dll!_EH_prolog run through the interpreter;
//   (5) SuspendThread on itself parks a worker body resumably (single-threaded cooperative mode) so the main thread
//       continues, and ResumeThread clears the parked marker, reports the prior count and lets the body run on (#637).
// Runs in-memory i686 code and thunks, so it needs no cross compiler. Built with ASan and UBSan by x86-wave14b-runtime.sh.
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <string>
#include <vector>
#include "../host/x86/x86_play.h"

using namespace x86;

static int failures = 0;
#define EXPECT(c, ...) do { if (!(c)) { ++failures; std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

constexpr uint32_t G = 0x10000;  // allocation granularity
constexpr uint32_t INVALID = 0xffffffffu, SELF = 0xfffffffeu, WAIT_IO = 0xC0u;
constexpr uint32_t P_RW = 0x04, P_XRW = 0x40;
constexpr uint32_t F_COPY = 1, F_WRITE = 2, F_READ = 4, F_EXEC = 0x20;
constexpr uint32_t CODE = 0x40000, RO_PAGE = 0x50000, CELLS = 0x3000;
// Guest code entry points (see Rig::install_code) and the data cells they write.
constexpr uint32_t APC1 = CODE + 0x000, APC3 = CODE + 0x040, APC_SELF = CODE + 0x080, WORKER_APC = CODE + 0x100,
                   WORKER_SUSPEND_PSEUDO = CODE + 0x180, WORKER_SUSPEND_OWN = CODE + 0x1c0, EH_MAIN = CODE + 0x200, IDLE_THREAD = CODE + 0x300;
constexpr uint32_t C_SUM = CELLS + 0x00, C_COUNT = CELLS + 0x04, C_ERR = CELLS + 0x10, C_BYTES = CELLS + 0x14, C_OV = CELLS + 0x18,
                   C_COUNT3 = CELLS + 0x1c, C_SELF = CELLS + 0x20, C_WORKER_WAIT = CELLS + 0x40, C_MARK_PSEUDO = CELLS + 0x50,
                   C_MARK_OWN = CELLS + 0x54, C_OWN_HANDLE = CELLS + 0x60, C_EH_ESP = CELLS + 0x70, C_EH_EBP = CELLS + 0x74,
                   C_EH_EAX = CELLS + 0x78, C_EH_SEH = CELLS + 0x7c;

static void put32(std::vector<uint8_t>& v, uint32_t x) { for (unsigned i = 0; i < 4; ++i) v.push_back(uint8_t(x >> (8 * i))); }

struct Rig {
    Memory mem; ThunkTable th; Host host; Registry reg; Guest g{mem, host, reg}; Cpu cpu{mem, th};
    std::map<uint64_t, std::vector<uint8_t>> files; std::map<uint64_t, uint64_t> pos;
    std::vector<std::pair<uint32_t, uint32_t>> invalidated;
    uint32_t t_queue_apc = 0, t_sleep_ex = 0, t_suspend = 0, t_eh_prolog = 0;
    Rig() {
        mem.map(0x1000, 0x30000, PROT_R | PROT_W);
        mem.map(CODE, 0x1000, PROT_R | PROT_W | PROT_X);
        mem.map(RO_PAGE, 0x1000, PROT_R);
        th.base = 0x7FFE0000; map_thunk_page(mem, th);
        cpu.dbt_enabled = false;
        g.cur_teb = 0x1000;
        host.tick_count = [] { return uint64_t(0); };
        g.register_all();
        cpu.reg[ESP] = 0x2f000; cpu.fs_base = 0x1000;
        mem.w32(cpu.fs_base + 0x24, 5);
        g.invalidate_dbt = [this](uint32_t base, uint32_t size) { invalidated.emplace_back(base, size); };
        host.destructive_file_guard = [](const char*, const std::u16string&) { return true; };
        host.file_call = [this](Host::FileCall& q) {
            auto it = files.find(q.handle); if (it == files.end()) { q.error = 6; return; }
            if (q.kind == Host::FileCall::Kind::Close) { q.succeeded = true; return; }
            auto& f = it->second; uint64_t& p = pos[q.handle];
            switch (q.kind) {
            case Host::FileCall::Kind::Size: q.value = uint32_t(f.size()); q.args[1] = uint32_t(f.size() >> 32); q.succeeded = true; break;
            case Host::FileCall::Kind::SeekEx: {
                int64_t base = q.method == 0 ? 0 : q.method == 1 ? int64_t(p) : int64_t(f.size());
                p = uint64_t(base + q.distance); q.position = int64_t(p); q.succeeded = true; break; }
            case Host::FileCall::Kind::Read: {
                const uint32_t n = p >= f.size() ? 0 : uint32_t(std::min<uint64_t>(q.args[0], f.size() - p));
                q.data.assign(f.begin() + std::min<uint64_t>(p, f.size()), f.begin() + std::min<uint64_t>(p, f.size()) + n);
                q.args[1] = n; p += n; q.succeeded = true; break; }
            case Host::FileCall::Kind::Write:
                if (p + q.data.size() > f.size()) f.resize(p + q.data.size());
                std::copy(q.data.begin(), q.data.end(), f.begin() + p);
                q.args[0] = uint32_t(q.data.size()); p += q.data.size(); q.succeeded = true; break;
            default: q.error = 120; break;
            }
        };
        install_code();
    }
    static std::pair<std::string, std::string> key(const char* dll, const char* name) {
        std::string d = dll, n = name;
        for (auto& ch : d) ch = char(std::tolower((unsigned char)ch));
        for (auto& ch : n) ch = char(std::tolower((unsigned char)ch));
        return {d, n};
    }
    uint32_t call(const char* dll, const char* name, std::initializer_list<uint32_t> args) {
        unsigned i = 0;
        for (uint32_t v : args) mem.w32(cpu.reg[ESP] + 4 + 4 * i++, v);
        mem.w32(cpu.fs_base + 0x34, 0);
        return reg.map.at(key(dll, name)).fn(cpu);
    }
    uint32_t k(const char* name, std::initializer_list<uint32_t> args) { return call("kernel32.dll", name, args); }
    uint32_t error() { return mem.r32(cpu.fs_base + 0x34); }
    uint32_t stub(const char* dll, const char* name, Conv conv, unsigned argc) {
        return th.add(Thunk{dll, name, conv, argc, reg.map.at(key(dll, name)).fn});
    }
    // Guest routines: APC1 sums its parameter and counts calls, APC3 records (error, bytes, overlapped), APC_SELF queues itself
    // again, WORKER_APC queues an APC for itself and sleeps alertably, the two WORKER_SUSPEND bodies suspend themselves (parked until ResumeThread), and
    // EH_MAIN runs _EH_prolog and keeps what it left in registers.
    void install_code() {
        t_queue_apc = stub("kernel32.dll", "QueueUserAPC", Conv::Stdcall, 3);
        t_sleep_ex = stub("kernel32.dll", "SleepEx", Conv::Stdcall, 2);
        t_suspend = stub("kernel32.dll", "SuspendThread", Conv::Stdcall, 1);
        t_eh_prolog = stub("msvcrt.dll", "_EH_prolog", Conv::Cdecl, 0);
        auto put = [&](uint32_t at, const std::vector<uint8_t>& code) { mem.write_bytes(at, code.data(), uint32_t(code.size())); };
        auto append = [](std::vector<uint8_t>& v, std::initializer_list<uint8_t> b) { v.insert(v.end(), b); };
        auto call_to = [](std::vector<uint8_t>& v, uint32_t at, uint32_t target) { v.push_back(0xE8); put32(v, target - (at + uint32_t(v.size()) + 4)); };
        auto push_imm = [](std::vector<uint8_t>& v, uint32_t imm) { v.push_back(0x68); put32(v, imm); };
        auto abs_op = [](std::vector<uint8_t>& v, std::initializer_list<uint8_t> op, uint32_t cell) { v.insert(v.end(), op); put32(v, cell); };
        std::vector<uint8_t> c;
        append(c, {0x8B, 0x44, 0x24, 0x04}); abs_op(c, {0x01, 0x05}, C_SUM); abs_op(c, {0xFF, 0x05}, C_COUNT); append(c, {0xC2, 0x04, 0x00});
        put(APC1, c);
        c.clear();
        append(c, {0x8B, 0x44, 0x24, 0x04}); abs_op(c, {0xA3}, C_ERR);
        append(c, {0x8B, 0x44, 0x24, 0x08}); abs_op(c, {0xA3}, C_BYTES);
        append(c, {0x8B, 0x44, 0x24, 0x0C}); abs_op(c, {0xA3}, C_OV);
        abs_op(c, {0xFF, 0x05}, C_COUNT3); append(c, {0xC2, 0x0C, 0x00});
        put(APC3, c);
        c.clear();
        append(c, {0x6A, 0x00}); push_imm(c, SELF); push_imm(c, APC_SELF); call_to(c, APC_SELF, t_queue_apc);
        abs_op(c, {0xFF, 0x05}, C_SELF); append(c, {0xC2, 0x04, 0x00});
        put(APC_SELF, c);
        c.clear();
        append(c, {0x6A, 0x09}); push_imm(c, SELF); push_imm(c, APC1); call_to(c, WORKER_APC, t_queue_apc);
        append(c, {0x6A, 0x01, 0x6A, 0x00}); call_to(c, WORKER_APC, t_sleep_ex);
        abs_op(c, {0xA3}, C_WORKER_WAIT); append(c, {0xC2, 0x04, 0x00});
        put(WORKER_APC, c);
        c.clear();
        push_imm(c, SELF); call_to(c, WORKER_SUSPEND_PSEUDO, t_suspend);
        abs_op(c, {0xC7, 0x05}, C_MARK_PSEUDO); put32(c, 1); append(c, {0xC2, 0x04, 0x00});
        put(WORKER_SUSPEND_PSEUDO, c);
        c.clear();
        abs_op(c, {0xA1}, C_OWN_HANDLE); append(c, {0x50}); call_to(c, WORKER_SUSPEND_OWN, t_suspend);
        abs_op(c, {0xC7, 0x05}, C_MARK_OWN); put32(c, 1); append(c, {0xC2, 0x04, 0x00});
        put(WORKER_SUSPEND_OWN, c);
        c.clear();
        append(c, {0xBD}); put32(c, 0xBBBB0000u); append(c, {0xB8}); put32(c, 0x11223344u); call_to(c, EH_MAIN, t_eh_prolog);
        abs_op(c, {0x89, 0x25}, C_EH_ESP); abs_op(c, {0x89, 0x2D}, C_EH_EBP); abs_op(c, {0xA3}, C_EH_EAX);
        append(c, {0x64, 0xA1, 0x00, 0x00, 0x00, 0x00}); abs_op(c, {0xA3}, C_EH_SEH);
        append(c, {0x89, 0xEC, 0x5D, 0xC3});
        put(EH_MAIN, c);
        put(IDLE_THREAD, {0xC2, 0x04, 0x00});
    }
    uint32_t add_file(std::vector<uint8_t> data, bool writable = true) {
        const uint64_t native = 0x1000 + files.size(); files[native] = std::move(data); pos[native] = 0;
        return g.add_file_handle(native, writable);
    }
    uint64_t native(uint32_t h) { return g.file_handles.at(h); }
};

static std::vector<uint8_t> pattern(uint32_t n) {
    std::vector<uint8_t> v(n); for (uint32_t i = 0; i < n; ++i) v[i] = uint8_t((i * 7 + (i >> 8) + 1) & 0xff);
    return v;
}

// ---- (1) aliased file views ----
static void test_views() {
    {   // A second view at the same address: unmapping the first leaves the pages to the second.
        Rig r; const uint32_t f = r.add_file(pattern(0x30000));
        const uint32_t m = r.k("CreateFileMappingA", {f, 0, P_RW, 0, 0, 0});
        const uint32_t v = r.k("MapViewOfFile", {m, F_WRITE, 0, 0, 0, 0});
        const uint32_t a = r.k("MapViewOfFile", {m, F_WRITE, 0, 0, 0, 0});
        EXPECT(v && a == v && r.error() == 0, "same-offset alias 0x%x vs 0x%x (error %u)", a, v, r.error());
        r.mem.w8(v + 5, 0x77);
        EXPECT(r.k("UnmapViewOfFile", {v}) == 1 && r.mem.mapped(v) && r.mem.r8(a + 5) == 0x77, "primary unmap first keeps the pages for the alias");
        EXPECT(r.k("UnmapViewOfFile", {a}) == 1 && !r.mem.mapped(v), "last unmap releases the pages");
        EXPECT(r.files[r.native(f)][5] == 0x77, "write-back on the last unmap");
        EXPECT(r.k("UnmapViewOfFile", {v}) == 0 && r.error() == 487, "double unmap of the last view: error %u", r.error());
        EXPECT(r.k("CloseHandle", {m}) == 1 && r.g.mappings.empty(), "mapping is dropped once its handle and views are gone");
    }
    {   // A sub-offset alias, alias unmapped first, FlushViewOfFile through the alias, then a double unmap.
        Rig r; const uint32_t f = r.add_file(pattern(0x30000));
        const uint32_t m = r.k("CreateFileMappingA", {f, 0, P_RW, 0, 0, 0});
        const uint32_t v = r.k("MapViewOfFile", {m, F_WRITE, 0, 0, 0, 0});
        const uint32_t a = r.k("MapViewOfFile", {m, F_WRITE, 0, G, 0x10000, 0});
        EXPECT(a == v + G, "sub-offset alias 0x%x, want 0x%x (error %u)", a, v + G, r.error());
        r.mem.w8(a + 3, 0x66); r.mem.w8(a + 4, 0x99);
        EXPECT(r.k("FlushViewOfFile", {a, 0}) == 1 && r.files[r.native(f)][G + 3] == 0x66 && r.files[r.native(f)][G + 4] == 0x99, "flush through the alias reaches the file");
        EXPECT(r.k("UnmapViewOfFile", {a}) == 1 && r.mem.mapped(v), "alias unmap leaves the primary view");
        EXPECT(r.k("UnmapViewOfFile", {a}) == 0 && r.error() == 487, "double unmap of an alias: error %u", r.error());
        EXPECT(r.k("UnmapViewOfFile", {v}) == 1 && !r.mem.mapped(v), "primary unmap after the alias");
    }
    {   // Primary unmapped first: the alias keeps working, flushes, and the primary address is no longer a live view.
        Rig r; const uint32_t f = r.add_file(pattern(0x30000));
        const uint32_t m = r.k("CreateFileMappingA", {f, 0, P_RW, 0, 0, 0});
        const uint32_t v = r.k("MapViewOfFile", {m, F_WRITE, 0, 0, 0, 0});
        const uint32_t a = r.k("MapViewOfFile", {m, F_WRITE, 0, G, 0x10000, 0});
        EXPECT(r.k("UnmapViewOfFile", {v}) == 1 && r.mem.mapped(a), "primary first keeps the alias pages");
        EXPECT(r.k("UnmapViewOfFile", {v}) == 0 && r.error() == 487, "double unmap of the primary: error %u", r.error());
        r.mem.w8(a + 9, 0x42);
        EXPECT(r.k("FlushViewOfFile", {a, 0x10}) == 1 && r.files[r.native(f)][G + 9] == 0x42, "flush through the surviving alias");
        EXPECT(r.k("FlushViewOfFile", {v, 0}) == 0 && r.error() == 487, "flush of the unmapped primary: error %u", r.error());
        EXPECT(r.k("UnmapViewOfFile", {a}) == 1 && !r.mem.mapped(a) && !r.mem.mapped(v), "last alias releases the pages");
        // The arena is reusable afterwards.
        const uint32_t again = r.k("MapViewOfFile", {m, F_WRITE, 0, 0, 0, 0});
        EXPECT(again == v, "view address 0x%x not reused after full unmap (0x%x)", again, v);
        EXPECT(r.k("UnmapViewOfFile", {again}) == 1, "unmap of the new view");
    }
    {   // A read-only first view is upgraded to writable by a write alias, and flushed on unmap.
        Rig r; const uint32_t f = r.add_file(pattern(0x20000));
        const uint32_t m = r.k("CreateFileMappingA", {f, 0, P_RW, 0, 0, 0});
        const uint32_t v = r.k("MapViewOfFile", {m, F_READ, 0, 0, 0, 0});
        EXPECT(v && !(r.mem.protect_of(v) & PROT_W), "first view is read-only");
        const uint32_t a = r.k("MapViewOfFile", {m, F_WRITE, 0, 0, 0, 0});
        EXPECT(a == v && (r.mem.protect_of(v) & PROT_W), "alias upgrades the pages to writable");
        r.mem.w8(v + 1, 0xaa);
        EXPECT(r.k("UnmapViewOfFile", {v}) == 1 && r.k("UnmapViewOfFile", {a}) == 1 && r.files[r.native(f)][1] == 0xaa, "the upgraded view writes back");
    }
    {   // An executable alias adds PROT_X and invalidates translated code.
        Rig r; const uint32_t f = r.add_file(pattern(0x10000));
        const uint32_t m = r.k("CreateFileMappingA", {f, 0, P_XRW, 0, 0, 0});
        const uint32_t v = r.k("MapViewOfFile", {m, F_READ, 0, 0, 0, 0});
        EXPECT(v && !(r.mem.protect_of(v) & PROT_X), "first view is not executable (error %u)", r.error());
        r.invalidated.clear();
        const uint32_t a = r.k("MapViewOfFile", {m, F_READ | F_EXEC, 0, 0, 0, 0});
        EXPECT(a == v && (r.mem.protect_of(v) & PROT_X) && !r.invalidated.empty() && r.invalidated.back().first == v, "exec alias upgrades and invalidates");
        r.k("UnmapViewOfFile", {a}); r.k("UnmapViewOfFile", {v});
    }
    {   // NtUnmapViewOfSection releases a view too.
        Rig r;
        const uint32_t m = r.k("CreateFileMappingA", {INVALID, 0, P_RW, 0, 0x10000, 0});
        const uint32_t v = r.k("MapViewOfFile", {m, F_WRITE, 0, 0, 0, 0});
        EXPECT(r.call("ntdll.dll", "NtUnmapViewOfSection", {INVALID, v}) == 0 && !r.mem.mapped(v), "NtUnmapViewOfSection unmaps the view");
    }
    {   // Anything an alias cannot share still fails closed.
        auto faults = [](Rig& r, uint32_t m, uint32_t access, uint32_t off, uint32_t bytes, uint32_t base) {
            try { if (base) r.k("MapViewOfFileEx", {m, access, 0, off, bytes, base}); else r.k("MapViewOfFile", {m, access, 0, off, bytes, 0}); }
            catch (const Fault& f) { return f.kind == FaultKind::Unsupported; }
            return false;
        };
        Rig r; const uint32_t f = r.add_file(pattern(0x30000));
        const uint32_t m = r.k("CreateFileMappingA", {f, 0, P_RW, 0, 0, 0});
        const uint32_t v = r.k("MapViewOfFile", {m, F_READ, 0, 0, 0x10000, 0});
        EXPECT(faults(r, m, F_COPY, 0, 0x10000, 0), "FILE_MAP_COPY second view");
        EXPECT(faults(r, m, F_READ, G, 0x10000, 0), "range the first view does not cover");
        EXPECT(faults(r, m, F_READ, 0, 0x20000, 0), "range longer than the first view");
        EXPECT(faults(r, m, F_READ, 0, 0x10000, 0x66000000u), "second view at a fixed address");
        EXPECT(r.k("UnmapViewOfFile", {v}) == 1, "the first view survives the refused ones");
        const uint32_t cv = r.k("MapViewOfFile", {m, F_COPY, 0, 0, 0, 0});
        EXPECT(cv != 0 && faults(r, m, F_READ, 0, 0, 0), "second view over a copy-on-write first view");
        r.k("UnmapViewOfFile", {cv});
    }
}

// ---- (2) heap ----
static uint32_t heap_alloc(Rig& r, uint32_t flags, uint32_t n) { return r.k("HeapAlloc", {0x50000000u, flags, n}); }
static uint32_t heap_realloc(Rig& r, uint32_t flags, uint32_t p, uint32_t n) { return r.k("HeapReAlloc", {0x50000000u, flags, p, n}); }
static uint32_t heap_size(Rig& r, uint32_t p) { return r.k("HeapSize", {0x50000000u, 0, p}); }
static void fill(Rig& r, uint32_t p, uint32_t n, uint8_t v) { std::vector<uint8_t> b(n, v); r.mem.write_bytes(p, b.data(), n); }
static bool all_equal(Rig& r, uint32_t p, uint32_t n, uint8_t v) { for (uint8_t b : r.mem.read_bytes(p, n)) if (b != v) return false; return true; }

static void test_heap() {
    constexpr uint32_t IN_PLACE = 0x10, ZERO = 0x08;
    {   // A live 0-byte block is live for every liveness test, whatever its requested size.
        Rig r;
        const uint32_t p = r.call("ole32.dll", "CoTaskMemAlloc", {0});
        EXPECT(p && r.g.heap.live(p) && r.g.heap.size_of(p) != 0 && r.g.heap.requested_size_of(p) == 0, "CoTaskMemAlloc(0) is a live block");
        const uint32_t q = r.call("ole32.dll", "CoTaskMemRealloc", {p, 16});
        EXPECT(q && r.g.heap.requested_size_of(q) == 16, "CoTaskMemRealloc grows a 0-byte block (0x%x)", q);
        const uint32_t z = r.call("ole32.dll", "CoTaskMemAlloc", {0});
        r.call("ole32.dll", "CoTaskMemFree", {z});
        EXPECT(!r.g.heap.live(z), "CoTaskMemFree releases a 0-byte block");
        const uint32_t h = heap_alloc(r, 0, 0);
        EXPECT(h && heap_size(r, h) == 0 && r.k("HeapValidate", {0x50000000u, 0, h}) == 1, "HeapAlloc(0): size 0, validates");
        const uint32_t g = heap_realloc(r, 0, h, 16);
        EXPECT(g && heap_size(r, g) == 16, "HeapReAlloc of a 0-byte block to 16 bytes");
    }
    {   // HeapSize reports the requested size, HeapValidate accepts a 0-byte live allocation.
        Rig r;
        const uint32_t p = heap_alloc(r, 0, 13), z = heap_alloc(r, 0, 0);
        EXPECT(p && heap_size(r, p) == 13, "HeapSize of 13 bytes is %u", heap_size(r, p));
        EXPECT(z && heap_size(r, z) == 0, "HeapSize of a 0-byte block is %u", heap_size(r, z));
        EXPECT(r.k("HeapValidate", {0x50000000u, 0, z}) == 1, "0-byte block validates");
        EXPECT(r.k("HeapValidate", {0x50000000u, 0, p + 0x100000}) == 0 && r.error() == 487, "unknown block fails validation");
        r.k("HeapFree", {0x50000000u, 0, z});
        EXPECT(r.k("HeapValidate", {0x50000000u, 0, z}) == 0, "freed block fails validation");
        const uint32_t q = heap_realloc(r, 0, p, 0);
        EXPECT(q && heap_size(r, q) == 0 && r.k("HeapValidate", {0x50000000u, 0, q}) == 1, "realloc to 0 bytes stays live");
    }
    {   // In place: fits in the aligned block, absorbs a free neighbour, is blocked by a live one.
        Rig r;
        const uint32_t a = heap_alloc(r, 0, 13), b = heap_alloc(r, 0, 32), c = heap_alloc(r, 0, 32);
        fill(r, a, 13, 0x5a);
        EXPECT(heap_realloc(r, IN_PLACE, a, 16) == a && heap_size(r, a) == 16, "grow into the alignment slack");
        EXPECT(heap_realloc(r, IN_PLACE, a, 4) == a && heap_size(r, a) == 4 && r.mem.r8(a) == 0x5a, "shrink in place");
        r.k("HeapFree", {0x50000000u, 0, b});
        EXPECT(heap_realloc(r, IN_PLACE, a, 40) == a && heap_size(r, a) == 40, "absorb the free neighbour");
        EXPECT(r.mem.r8(a) == 0x5a && r.mem.r8(a + 3) == 0x5a, "data survives growth");
        EXPECT(heap_realloc(r, IN_PLACE, a, 4096) == 0 && r.error() == 8, "blocked growth fails with error %u", r.error());
        EXPECT(heap_size(r, a) == 40 && r.mem.r8(a) == 0x5a && r.g.heap.live(c), "the block is intact after a refused growth");
        EXPECT(heap_realloc(r, IN_PLACE, 0, 8) == 0, "in-place realloc of NULL fails");
        // The leftover of a shrink is a free block the next allocation can use.
        EXPECT(heap_realloc(r, IN_PLACE, a, 8) == a, "shrink leaves a free tail");
        const uint32_t d = heap_alloc(r, 0, 16);
        EXPECT(d == a + 8, "the shrink tail is reusable (0x%x)", d);
    }
    {   // In place at the end of the arena extends the top.
        Rig r;
        const uint32_t a = heap_alloc(r, 0, 24);
        const uint32_t top = r.g.heap.top;
        EXPECT(heap_realloc(r, IN_PLACE, a, 100) == a && r.g.heap.top == a + 104 && top == a + 24, "extend the arena top (top 0x%x)", r.g.heap.top);
        EXPECT(heap_size(r, a) == 100, "size after extending");
        EXPECT(heap_realloc(r, IN_PLACE, a, 0x7fffff00u) == 0 && heap_size(r, a) == 100, "an impossible in-place growth fails");
    }
    {   // HEAP_ZERO_MEMORY clears [old requested, new requested), alignment slack included.
        Rig r;
        const uint32_t a = heap_alloc(r, 0, 13);
        fill(r, a, 16, 0xaa);
        EXPECT(heap_realloc(r, IN_PLACE | ZERO, a, 40) == a, "in-place zeroing growth");
        EXPECT(all_equal(r, a, 13, 0xaa) && all_equal(r, a + 13, 27, 0), "in-place growth zeroes [13, 40) and keeps [0, 13)");
    }
    {   // A moving growth also zeroes the new tail even when the new block held stale bytes.
        Rig r;
        const uint32_t s = heap_alloc(r, 0, 128);
        fill(r, s, 128, 0xcc);
        r.k("HeapFree", {0x50000000u, 0, s});
        const uint32_t a = heap_alloc(r, 0, 13);
        fill(r, a, 13, 0x11);
        const uint32_t guard = heap_alloc(r, 0, 8);
        const uint32_t p = heap_realloc(r, ZERO, a, 100);
        EXPECT(p && p != a && guard, "the block moved");
        EXPECT(all_equal(r, p, 13, 0x11) && all_equal(r, p + 13, 87, 0), "moved growth keeps [0, 13) and zeroes [13, 100)");
        EXPECT(heap_size(r, p) == 100, "size after the move");
    }
}

// GlobalReAlloc with GMEM_ZEROINIT clears from the old requested size, so the alignment slack is cleared as well.
static void test_global_realloc() {
    constexpr uint32_t MOVEABLE = 0x02, ZEROINIT = 0x40;
    {   // Growth inside the same aligned block.
        Rig r; const uint32_t a = r.k("GlobalAlloc", {0, 13});
        fill(r, a, 16, 0xaa);
        EXPECT(r.k("GlobalReAlloc", {a, 16, MOVEABLE | ZEROINIT}) == a, "grow inside the block");
        EXPECT(all_equal(r, a, 13, 0xaa) && all_equal(r, a + 13, 3, 0), "slack [13, 16) is zeroed");
    }
    {   // Absorbing a free neighbour.
        Rig r; const uint32_t a = r.k("GlobalAlloc", {0, 13}), b = r.k("GlobalAlloc", {0, 32}), c = r.k("GlobalAlloc", {0, 8});
        fill(r, a, 16, 0xaa); r.k("GlobalFree", {b});
        EXPECT(r.k("GlobalReAlloc", {a, 40, MOVEABLE | ZEROINIT}) == a && c, "absorb the free neighbour");
        EXPECT(all_equal(r, a, 13, 0xaa) && all_equal(r, a + 13, 27, 0), "[13, 40) is zeroed after absorbing");
    }
    {   // Extending the arena top.
        Rig r; const uint32_t a = r.k("GlobalAlloc", {0, 13});
        fill(r, a, 16, 0xaa);
        EXPECT(r.k("GlobalReAlloc", {a, 100, MOVEABLE | ZEROINIT}) == a, "extend the top");
        EXPECT(all_equal(r, a, 13, 0xaa) && all_equal(r, a + 13, 87, 0), "[13, 100) is zeroed after extending");
    }
    {   // Moving onto stale bytes.
        Rig r;
        const uint32_t s = r.k("GlobalAlloc", {0, 128}); fill(r, s, 128, 0xcc); r.k("GlobalFree", {s});
        const uint32_t a = r.k("GlobalAlloc", {0, 13}), guard = r.k("GlobalAlloc", {0, 8});
        fill(r, a, 16, 0xaa);
        const uint32_t p = r.k("GlobalReAlloc", {a, 100, MOVEABLE | ZEROINIT});
        EXPECT(p && p != a && guard, "the block moved");
        EXPECT(all_equal(r, p, 13, 0xaa) && all_equal(r, p + 13, 87, 0), "[13, 100) is zeroed after a move");
    }
}

// ---- (3) APCs and alertable waits ----
static void test_apcs() {
    Rig r;
    const uint32_t ov = 0x3100, buf = 0x3200, src = 0x3300;
    const auto data = pattern(0x100);
    const uint32_t f = r.add_file(data), ro = r.add_file(data, false);
    auto set_ov = [&](uint32_t low, uint32_t high = 0) { for (uint32_t i = 0; i < 20; i += 4) r.mem.w32(ov + i, 0); r.mem.w32(ov + 8, low); r.mem.w32(ov + 12, high); };
    auto reset = [&] { for (uint32_t a = CELLS; a < CELLS + 0x80; a += 4) r.mem.w32(a, 0); r.g.apcs.clear(); };
    auto sleep_alertable = [&] { return r.k("SleepEx", {0, 1}); };

    // ReadFileEx: data lands at once, the completion routine waits for an alertable wait.
    set_ov(0x10);
    EXPECT(r.k("ReadFileEx", {f, buf, 0x20, ov, APC3}) == 1 && r.error() == 0, "ReadFileEx (error %u)", r.error());
    EXPECT(std::equal(data.begin() + 0x10, data.begin() + 0x30, r.mem.read_bytes(buf, 0x20).begin()), "ReadFileEx data");
    EXPECT(r.mem.r32(ov) == 0 && r.mem.r32(ov + 4) == 0x20, "OVERLAPPED Internal/InternalHigh (%u, %u)", r.mem.r32(ov), r.mem.r32(ov + 4));
    EXPECT(r.mem.r32(C_COUNT3) == 0, "the completion routine has not run yet");
    EXPECT(r.k("SleepEx", {0, 0}) == 0 && r.mem.r32(C_COUNT3) == 0, "a non-alertable SleepEx leaves the APC queued");
    EXPECT(sleep_alertable() == WAIT_IO && r.mem.r32(C_COUNT3) == 1, "alertable SleepEx runs the APC");
    EXPECT(r.mem.r32(C_ERR) == 0 && r.mem.r32(C_BYTES) == 0x20 && r.mem.r32(C_OV) == ov, "completion routine arguments");
    EXPECT(sleep_alertable() == 0, "nothing is left to run");
    reset();
    // A read that ends at EOF reports the short count; one that starts at EOF fails and queues nothing.
    set_ov(0xf8);
    EXPECT(r.k("ReadFileEx", {f, buf, 0x10, ov, APC3}) == 1 && r.mem.r32(ov + 4) == 8, "short read at EOF");
    sleep_alertable();
    EXPECT(r.mem.r32(C_BYTES) == 8, "completion bytes at EOF %u", r.mem.r32(C_BYTES));
    reset(); set_ov(0x100);
    EXPECT(r.k("ReadFileEx", {f, buf, 0x10, ov, APC3}) == 0 && r.error() == 38 && r.g.apcs.empty(), "read at EOF: error %u", r.error());
    set_ov(0x10);
    EXPECT(r.k("ReadFileEx", {f, buf, 0x10, ov, 0}) == 1 && r.g.apcs.empty(), "no routine queues no APC");
    EXPECT(r.k("ReadFileEx", {0x4242, buf, 4, ov, APC3}) == 0 && r.error() == 6, "bad handle: error %u", r.error());
    EXPECT(r.k("ReadFileEx", {f, buf, 4, 0, APC3}) == 0 && r.error() == 87, "no OVERLAPPED: error %u", r.error());
    EXPECT(r.k("ReadFileEx", {f, buf, 4, RO_PAGE, APC3}) == 0 && r.error() == 998, "read-only OVERLAPPED: error %u", r.error());
    EXPECT(r.k("ReadFileEx", {f, RO_PAGE, 4, ov, APC3}) == 0 && r.error() == 998 && r.g.apcs.empty(), "read-only buffer: error %u", r.error());

    // WriteFileEx.
    reset(); set_ov(0x20);
    r.mem.write_bytes(src, "abcdefgh", 8);
    EXPECT(r.k("WriteFileEx", {f, src, 8, ov, APC3}) == 1 && r.error() == 0, "WriteFileEx (error %u)", r.error());
    EXPECT(std::equal(r.files[r.native(f)].begin() + 0x20, r.files[r.native(f)].begin() + 0x28, "abcdefgh"), "WriteFileEx data in the file");
    EXPECT(r.mem.r32(ov) == 0 && r.mem.r32(ov + 4) == 8 && r.g.apcs.size() == 1, "WriteFileEx OVERLAPPED and queued APC");
    EXPECT(sleep_alertable() == WAIT_IO && r.mem.r32(C_BYTES) == 8 && r.mem.r32(C_OV) == ov, "WriteFileEx completion");
    EXPECT(r.k("WriteFileEx", {ro, src, 8, ov, APC3}) == 0 && r.error() == 5, "read-only handle: error %u", r.error());
    EXPECT(r.k("WriteFileEx", {0x4242, src, 8, ov, APC3}) == 0 && r.error() == 6, "bad handle: error %u", r.error());
    EXPECT(r.k("WriteFileEx", {f, src, 8, 0, APC3}) == 0 && r.error() == 87, "no OVERLAPPED: error %u", r.error());
    EXPECT(r.k("WriteFileEx", {f, 0x90000000u, 8, ov, APC3}) == 0 && r.error() == 998, "unreadable buffer: error %u", r.error());

    // QueueUserAPC on the current thread, then each alertable wait.
    reset();
    const uint32_t ev = r.k("CreateEventA", {0, 1, 0, 0}), objs = 0x3400;
    r.mem.w32(objs, ev);
    EXPECT(r.k("QueueUserAPC", {APC1, SELF, 5}) == 1 && r.k("QueueUserAPC", {APC1, SELF, 7}) == 1 && r.g.apcs.size() == 2, "two APCs queued");
    EXPECT(r.k("WaitForSingleObjectEx", {ev, 0, 0}) == 258u && r.mem.r32(C_COUNT) == 0, "non-alertable wait leaves them queued");
    EXPECT(r.k("WaitForMultipleObjectsEx", {1, objs, 0, 0, 0}) == 258u && r.mem.r32(C_COUNT) == 0, "non-alertable multiple wait leaves them queued");
    EXPECT(r.call("user32.dll", "MsgWaitForMultipleObjectsEx", {0, 0, 0, 0x4ff, 0}) != WAIT_IO && r.mem.r32(C_COUNT) == 0, "non-alertable MsgWait leaves them queued");
    EXPECT(r.k("WaitForSingleObjectEx", {ev, 0, 1}) == WAIT_IO && r.mem.r32(C_SUM) == 12 && r.mem.r32(C_COUNT) == 2, "WaitForSingleObjectEx runs both in order (sum %u)", r.mem.r32(C_SUM));
    r.k("QueueUserAPC", {APC1, SELF, 1});
    EXPECT(r.k("WaitForMultipleObjectsEx", {1, objs, 0, 0, 1}) == WAIT_IO && r.mem.r32(C_COUNT) == 3, "WaitForMultipleObjectsEx");
    r.k("QueueUserAPC", {APC1, SELF, 1});
    EXPECT(r.call("user32.dll", "MsgWaitForMultipleObjectsEx", {0, 0, 0, 0x4ff, 2}) == WAIT_IO && r.mem.r32(C_COUNT) == 4, "MsgWaitForMultipleObjectsEx with MWMO_ALERTABLE");
    EXPECT(r.k("WaitForSingleObjectEx", {ev, 0, 1}) == 258u, "an empty queue does not end an alertable wait");

    // QueueUserAPC argument and thread checks.
    const uint32_t t = r.k("CreateThread", {0, 0, IDLE_THREAD, 0, 0, 0});
    EXPECT(r.k("QueueUserAPC", {APC1, t, 0}) == 0 && r.error() == 120, "another valid thread: error %u", r.error());
    EXPECT(r.k("QueueUserAPC", {APC1, 0x4242, 0}) == 0 && r.error() == 6, "invalid handle: error %u", r.error());
    EXPECT(r.k("QueueUserAPC", {0, SELF, 0}) == 0 && r.error() == 87, "null routine: error %u", r.error());
    EXPECT(r.g.apcs.empty(), "refused calls queue nothing");

    // The queue is capped; a full drain runs everything that was accepted.
    reset();
    uint32_t accepted = 0;
    for (uint32_t i = 0; i < 4096; ++i) accepted += r.k("QueueUserAPC", {APC1, SELF, 1});
    EXPECT(accepted == 4096, "accepted %u APCs", accepted);
    EXPECT(r.k("QueueUserAPC", {APC1, SELF, 1}) == 0 && r.error() == 8, "APC 4097: error %u", r.error());
    set_ov(0x10);
    EXPECT(r.k("ReadFileEx", {f, buf, 4, ov, APC3}) == 0 && r.error() == 8 && r.g.apcs.size() == 4096, "ReadFileEx on a full queue: error %u", r.error());
    EXPECT(sleep_alertable() == WAIT_IO && r.mem.r32(C_COUNT) == 4096 && r.g.apcs.empty(), "full queue drained (%u ran)", r.mem.r32(C_COUNT));

    // An APC that queues itself again cannot hold the wait forever.
    reset();
    r.k("QueueUserAPC", {APC_SELF, SELF, 0});
    EXPECT(sleep_alertable() == WAIT_IO && r.mem.r32(C_SELF) == 4096 && r.g.apcs.size() == 1, "bounded drain ran %u", r.mem.r32(C_SELF));
    r.g.apcs.clear();

    // Each worker body has its own queue: the creator's APC stays queued while the body runs.
    reset();
    r.mem.w32(C_OWN_HANDLE, 0);
    r.k("QueueUserAPC", {APC1, SELF, 100});
    r.k("CreateThread", {0, 0, WORKER_APC, 0, 0, 0});
    r.k("SwitchToThread", {});
    EXPECT(r.mem.r32(C_WORKER_WAIT) == WAIT_IO && r.mem.r32(C_SUM) == 9 && r.mem.r32(C_COUNT) == 1, "the worker ran only its own APC (sum %u)", r.mem.r32(C_SUM));
    EXPECT(r.g.apcs.size() == 1, "the creator's APC is still queued (%zu)", r.g.apcs.size());
    EXPECT(sleep_alertable() == WAIT_IO && r.mem.r32(C_SUM) == 109, "the creator's APC runs on its own thread (sum %u)", r.mem.r32(C_SUM));
}

// ---- (4) _EH_prolog ----
static void test_eh_prolog() {
    {   // Through the interpreter, the way a VC6 function prolog uses it.
        Rig r;
        r.mem.w32(r.cpu.fs_base, 0x5555aaaau);  // FS:[0], the previous SEH record
        const uint32_t before = r.cpu.reg[ESP];
        r.cpu.call(EH_MAIN, {});
        const uint32_t e = before - 8;  // the return address slot: the sentinel push, then the call
        EXPECT(r.mem.r32(C_EH_ESP) == e - 12, "ESP after the prolog 0x%x, want 0x%x", r.mem.r32(C_EH_ESP), e - 12);
        EXPECT(r.mem.r32(C_EH_EBP) == e, "EBP after the prolog 0x%x, want 0x%x", r.mem.r32(C_EH_EBP), e);
        EXPECT(r.mem.r32(C_EH_SEH) == e - 12, "FS:[0] 0x%x, want 0x%x", r.mem.r32(C_EH_SEH), e - 12);
        EXPECT(r.mem.r32(e - 12) == 0x5555aaaau && r.mem.r32(e - 8) == 0x11223344u && r.mem.r32(e - 4) == 0xFFFFFFFFu, "SEH record {prev, handler, -1}");
        EXPECT(r.mem.r32(e) == 0xBBBB0000u, "saved EBP at [E]: 0x%x", r.mem.r32(e));
        EXPECT(r.mem.r32(C_EH_EAX) == EH_MAIN + 15, "EAX holds the return address: 0x%x", r.mem.r32(C_EH_EAX));
        EXPECT(r.cpu.reg[ESP] == before && r.mem.r32(r.cpu.fs_base) == e - 12, "the caller returns with its stack balanced");
    }
    {   // Called directly: the registers and memory a thunk would see.
        Rig r;
        const uint32_t e = 0x20000;
        r.mem.w32(e, 0x40123); r.mem.w32(r.cpu.fs_base, 0x7777u);
        r.cpu.reg[ESP] = e; r.cpu.reg[EBP] = 0x1111; r.cpu.reg[EAX] = 0x2222;
        const uint32_t ret = r.reg.map.at(Rig::key("msvcrt.dll", "_EH_prolog")).fn(r.cpu);
        EXPECT(ret == 0x40123 && r.cpu.eip == 0x40123 && r.cpu.reg[EAX] == 0x40123 && r.cpu.host_transfer_requested, "returns to the caller");
        EXPECT(r.cpu.reg[EBP] == e && r.cpu.reg[ESP] == e - 12 && r.mem.r32(r.cpu.fs_base) == e - 12, "EBP, ESP and FS:[0]");
        EXPECT(r.mem.r32(e) == 0x1111 && r.mem.r32(e - 4) == 0xFFFFFFFFu && r.mem.r32(e - 8) == 0x2222 && r.mem.r32(e - 12) == 0x7777, "frame contents");
    }
    {   // A stack that cannot hold the record faults instead of writing.
        Rig r; bool faulted = false;
        r.cpu.reg[ESP] = RO_PAGE + 0x10;
        try { r.reg.map.at(Rig::key("msvcrt.dll", "_EH_prolog")).fn(r.cpu); }
        catch (const Fault& f) { faulted = f.kind == FaultKind::AccessViolation; }
        EXPECT(faulted, "an unwritable stack faults");
    }
}

// ---- (5) worker SuspendThread ----
static void test_suspend() {
    Rig r;
    EXPECT(r.k("SuspendThread", {SELF}) == 0xFFFFFFFFu && r.error() == 5, "main thread SuspendThread: error %u", r.error());
    EXPECT(r.k("SuspendThread", {0x4242}) == 0xFFFFFFFFu && r.error() == 6, "invalid handle: error %u", r.error());
    const uint32_t a = r.k("CreateThread", {0, 0, WORKER_SUSPEND_PSEUDO, 0, 0, 0});
    const uint32_t b = r.k("CreateThread", {0, 0, WORKER_SUSPEND_OWN, 0, 0, 0});
    r.mem.w32(C_OWN_HANDLE, b);
    EXPECT(r.k("SuspendThread", {a}) == 0xFFFFFFFFu && r.error() == 5, "another thread's handle from the main thread: error %u", r.error());
    r.k("SwitchToThread", {});
    EXPECT(r.mem.r32(C_MARK_PSEUDO) == 0 && r.mem.r32(C_MARK_OWN) == 0, "a self-suspended body does not run on while suspended");
    EXPECT(r.host.err.find("worker suspended itself in single-threaded cooperative mode") != std::string::npos && r.host.err.find("INFINITE") == std::string::npos,
           "park diagnostic names SuspendThread, not an INFINITE wait: %s", r.host.err.c_str());
    EXPECT(r.g.parked_threads.count(a) && r.g.parked_threads.count(b) && r.g.parked_threads.size() == 2, "both workers are parked");
    EXPECT(r.g.find_parked(a) != r.g.parked_workers.end() && r.g.find_parked(b) != r.g.parked_workers.end(),
           "both self-suspended workers keep their context (resumable park)");
    EXPECT(r.cpu.reg[ESP] == 0x2f000 && r.g.current_worker_handle == 0 && !r.g.in_thread_body, "the creator's state is restored");
    // ResumeThread clears the marker and reports the prior suspend count; the body then runs on from its SuspendThread,
    // which returns the prior count 0 (the body returns it), and the other worker stays suspended.
    EXPECT(r.k("ResumeThread", {a}) == 1 && r.k("ResumeThread", {a}) == 0, "ResumeThread of a parked worker: 1, then 0");
    EXPECT(r.k("SwitchToThread", {}) == 1, "the resumed worker ran");
    EXPECT(r.mem.r32(C_MARK_PSEUDO) == 1 && r.mem.r32(C_MARK_OWN) == 0, "ResumeThread runs only the resumed body on");
    EXPECT(r.g.thread_exit_codes.count(a) && r.g.thread_exit_codes[a] == 0 && r.g.find_parked(a) == r.g.parked_workers.end(),
           "the resumed body finished; its SuspendThread returned 0");
    EXPECT(r.cpu.reg[ESP] == 0x2f000 && r.g.current_worker_handle == 0 && !r.g.in_thread_body, "the creator's state is restored after the resume");
    EXPECT(r.k("ResumeThread", {b}) == 1 && r.k("ResumeThread", {b}) == 0, "ResumeThread by own handle: 1, then 0");
    r.k("SwitchToThread", {});
    EXPECT(r.mem.r32(C_MARK_OWN) == 1 && r.g.thread_exit_codes.count(b) && r.g.thread_exit_codes[b] == 0 && r.g.parked_workers.empty(),
           "the worker suspended by its own handle runs on after ResumeThread");
    EXPECT(r.k("ResumeThread", {0x4242}) == 0, "ResumeThread of an unknown thread");
    EXPECT(r.k("SuspendThread", {SELF}) == 0xFFFFFFFFu && r.error() == 5, "main thread still cannot suspend itself: error %u", r.error());
}

int main() {
    test_views();
    test_heap();
    test_global_realloc();
    test_apcs();
    test_eh_prolog();
    test_suspend();
    if (failures) { std::printf("X86-WAVE14B-RUNTIME FAIL: %d check(s) failed\n", failures); return 1; }
    std::printf("X86-WAVE14B-RUNTIME PASS: aliased file views, HeapReAlloc flags and HeapSize, ReadFileEx/WriteFileEx with APCs and alertable waits, _EH_prolog and worker SuspendThread\n");
    return 0;
}
