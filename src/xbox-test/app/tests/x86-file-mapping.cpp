// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device regression checks for file-backed CreateFileMapping/MapViewOfFile: read-only map, offset and
// partial views, FILE_MAP_COPY isolation, write-back on FlushViewOfFile and UnmapViewOfFile, the 0-byte
// file and invalid handle/offset errors, dirty-run write-back that spares concurrent file writes, file position
// preservation, view address reuse, the read-only handle check and the aggregate mapping cap, and that pagefile
// mappings still work. Built with ASan and UBSan
// by x86-file-mapping.sh. The host file layer is an in-memory file with a real file position.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <vector>
#include "../host/x86/x86_play.h"

#if !defined(__linux__) || !defined(__x86_64__)
#error "x86-file-mapping runs off-device on Linux x86-64"
#endif

using namespace x86;

static int failures = 0;
#define EXPECT(c, ...) do { if (!(c)) { ++failures; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static constexpr uint32_t PAGE = Memory::PAGE, TEB = 0x2000, INVALID = 0xffffffffu;
static constexpr uint32_t P_RO = 0x02, P_RW = 0x04, P_WC = 0x08, P_XR = 0x20, P_XRW = 0x40;
static constexpr uint32_t F_COPY = 1, F_WRITE = 2, F_READ = 4, F_EXEC = 0x20;
static constexpr uint32_t G = 0x10000;  // allocation granularity

struct Env {
    Memory mem; ThunkTable table; Host host; Registry reg; Guest guest{mem, host, reg}; Cpu cpu{mem, table};
    std::map<uint64_t, std::vector<uint8_t>> files; std::map<uint64_t, uint64_t> pos;
    unsigned writes = 0;  // host Write calls
    bool fail_writes = false;  // host Write fails without touching the file
    uint32_t last_access = 0;  // access mask of the last CreateFileA
    std::vector<std::pair<uint32_t, uint32_t>> invalidated;
    Env() {
        guest.register_all();
        guest.cur_teb = TEB;
        mem.map(TEB, PAGE, PROT_R | PROT_W);
        cpu.fs_base = TEB; cpu.reg[ESP] = TEB + 0x800;
        guest.invalidate_dbt = [this](uint32_t base, uint32_t size) { invalidated.emplace_back(base, size); };
        host.destructive_file_guard = [](const char*, const std::u16string&) { return true; };
        host.file_call = [this](Host::FileCall& q) {
            if (q.kind == Host::FileCall::Kind::CreateA) {  // every open is a fresh 4 KiB file
                last_access = q.args[0]; const uint64_t n = 0x9000 + files.size();
                files[n] = std::vector<uint8_t>(0x1000, 0x5a); pos[n] = 0; q.value = n; q.succeeded = true; return;
            }
            auto it = files.find(q.handle); if (it == files.end()) { q.error = 6; return; }
            if (q.kind == Host::FileCall::Kind::Close) { q.succeeded = true; return; }  // the contents stay for the assertions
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
                ++writes;
                if (fail_writes) { q.error = 29; break; }
                if (p + q.data.size() > f.size()) f.resize(p + q.data.size());
                std::copy(q.data.begin(), q.data.end(), f.begin() + p);
                q.args[0] = uint32_t(q.data.size()); p += q.data.size(); q.succeeded = true; break;
            default: q.error = 120; break;
            }
        };
    }
    uint32_t add_file(std::vector<uint8_t> bytes, bool writable = true) {
        const uint64_t native = 0x1000 + files.size(); files[native] = std::move(bytes); pos[native] = 0;
        return guest.add_file_handle(native, writable);
    }
    // A write the guest made through its own handle since the mapping was created: it moves the file position.
    void guest_write(uint32_t h, uint64_t offset, uint8_t value) {
        auto& f = files.at(native(h)); if (f.size() <= offset) f.resize(offset + 1);
        f[offset] = value; pos[native(h)] = offset + 1;
    }
    uint32_t call(const char* name, std::initializer_list<uint32_t> args) {
        unsigned i = 0;
        for (uint32_t v : args) mem.w32(cpu.reg[ESP] + 4 + 4 * i++, v);
        mem.w32(TEB + 0x34, 0);
        return reg.map.at({"kernel32.dll", name}).fn(cpu);
    }
    uint32_t err() { return mem.r32(TEB + 0x34); }
    uint32_t create(uint32_t file, uint32_t prot, uint32_t size) { return call("createfilemappinga", {file, 0, prot, 0, size, 0}); }
    uint32_t map(uint32_t m, uint32_t access, uint32_t off = 0, uint32_t bytes = 0) { return call("mapviewoffile", {m, access, 0, off, bytes}); }
    uint64_t native(uint32_t h) { return guest.file_handles.at(h); }
};

static std::vector<uint8_t> pattern(uint32_t n) {
    std::vector<uint8_t> v(n); for (uint32_t i = 0; i < n; ++i) v[i] = uint8_t((i * 7 + (i >> 8)) & 0xff);
    return v;
}

static void test_read_only() {
    Env e; const auto data = pattern(0x28000);  // 160 KiB: ends mid-granule
    const uint32_t f = e.add_file(data);
    const uint32_t m = e.create(f, P_RO, 0); EXPECT(m != 0 && e.err() == 0, "CreateFileMapping RO failed (%u)", e.err());
    const uint32_t v = e.map(m, F_READ); EXPECT(v && (v & 0xffffu) == 0, "view 0x%x not 64 KiB aligned", v);
    EXPECT(v && std::equal(data.begin(), data.end(), e.mem.read_bytes(v, uint32_t(data.size())).begin()), "view does not match the file");
    EXPECT(e.call("mapviewoffile", {m, F_WRITE, 0, 0, 0}) == 0 && e.err() == 5, "write view on RO mapping: error %u", e.err());
    EXPECT(e.call("unmapviewoffile", {v}) == 1, "unmap failed");
    EXPECT(!e.mem.mapped(v), "view still mapped after unmap");
    EXPECT(!e.invalidated.empty() && e.invalidated.back().first == v, "unmap did not invalidate the DBT range");
    // A mapping may be larger than a read-only file only if it is writable; a read-only one cannot be.
    EXPECT(e.create(f, P_RO, 0x30000) == 0 && e.err() == 8, "oversized RO mapping: error %u", e.err());
    EXPECT(e.create(f, P_RO, 0x10000001u) == 0 && e.err() == 8, "mapping over the cap: error %u", e.err());
    EXPECT(e.create(f, 0x10, 0) == 0 && e.err() == 87, "bad protection: error %u", e.err());
    EXPECT(e.call("closehandle", {m}) == 1, "CloseHandle(mapping)");
}

static void test_offset_and_partial() {
    Env e; const auto data = pattern(0x30000);
    const uint32_t f = e.add_file(data), m = e.create(f, P_RO, 0);
    const uint32_t v = e.map(m, F_READ, G, 0x1800);
    EXPECT(v != 0, "offset view failed (%u)", e.err());
    EXPECT(v && std::equal(data.begin() + G, data.begin() + G + 0x1800, e.mem.read_bytes(v, 0x1800).begin()), "offset view bytes differ");
    EXPECT(e.call("unmapviewoffile", {v}) == 1, "unmap");
    // A view that runs past the end of the file mapping is rejected, one that ends mid-granule is not.
    EXPECT(e.map(m, F_READ, 2 * G, 0x10001) == 0 && e.err() == 87, "view past mapping end: error %u", e.err());
    EXPECT(e.map(m, F_READ, 0x8000, 0) == 0 && e.err() == 87, "unaligned offset: error %u", e.err());
    EXPECT(e.map(m, F_READ, 0x30000, 0) == 0 && e.err() == 87, "offset at EOF: error %u", e.err());
    EXPECT(e.call("mapviewoffile", {m, F_READ, 1, 0, 0}) == 0 && e.err() == 87, "high offset: error %u", e.err());
    // A writable mapping larger than the file zero-fills past EOF and grows the file to its size.
    const uint32_t g = e.add_file(pattern(0x1800));
    const uint32_t mg = e.create(g, P_RW, 0x4000); EXPECT(mg != 0, "growing mapping failed (%u)", e.err());
    EXPECT(e.files[e.native(g)].size() == 0x4000, "file did not grow to the mapping size");
    const uint32_t vg = e.map(mg, F_READ);
    EXPECT(vg && e.mem.r8(vg + 0x17ff) == pattern(0x1800)[0x17ff] && e.mem.r8(vg + 0x1800) == 0 && e.mem.r8(vg + 0x3fff) == 0, "bytes past EOF are not zero");
    e.call("unmapviewoffile", {vg});
}

static void test_copy_on_write() {
    Env e; const auto data = pattern(0x4000);
    const uint32_t f = e.add_file(data), m = e.create(f, P_WC, 0);
    EXPECT(m != 0, "WRITECOPY mapping failed (%u)", e.err());
    const uint32_t v = e.map(m, F_COPY);
    EXPECT(v && e.mem.r8(v + 5) == data[5], "copy view bytes differ");
    e.mem.w8(v + 5, 0xee); e.mem.w8(v + 0x3000, 0xdd);
    EXPECT(e.call("flushviewoffile", {v, 0}) == 1, "flush on a copy view");
    EXPECT(e.call("unmapviewoffile", {v}) == 1, "unmap");
    EXPECT(e.files[e.native(f)] == data, "FILE_MAP_COPY wrote through to the file");
    const uint32_t v2 = e.map(m, F_READ);
    EXPECT(v2 && e.mem.r8(v2 + 5) == data[5], "copy-on-write change leaked into the mapping");
    e.call("unmapviewoffile", {v2});
}

static void test_write_back() {
    Env e; auto data = pattern(0x20000);
    const uint32_t f = e.add_file(data), m = e.create(f, P_RW, 0);
    EXPECT(m != 0, "RW mapping failed (%u)", e.err());
    uint32_t v = e.map(m, F_WRITE);
    EXPECT(v != 0, "write view failed (%u)", e.err());
    e.mem.w8(v + 3, 0xaa); data[3] = 0xaa;
    EXPECT(e.files[e.native(f)][3] != 0xaa, "write reached the file before any flush");
    EXPECT(e.call("flushviewoffile", {v, 0x1000}) == 1, "FlushViewOfFile failed (%u)", e.err());
    EXPECT(e.files[e.native(f)][3] == 0xaa, "FlushViewOfFile did not write the dirty bytes");
    EXPECT(e.call("flushviewoffile", {0x12340000u, 0}) == 0 && e.err() == 487, "flush of a non-view: error %u", e.err());
    // A partial view at an offset writes to that offset and nowhere else.
    EXPECT(e.call("unmapviewoffile", {v}) == 1, "unmap");
    uint32_t p = e.map(m, F_WRITE, G, 0x1000);
    EXPECT(p != 0, "partial write view failed (%u)", e.err());
    e.mem.w8(p, 0xbb); e.mem.w8(p + 0xfff, 0xcc); data[G] = 0xbb; data[G + 0xfff] = 0xcc;
    EXPECT(e.call("unmapviewoffile", {p}) == 1, "unmap partial");
    EXPECT(e.files[e.native(f)] == data, "UnmapViewOfFile did not write back exactly the partial view");
    EXPECT(e.files[e.native(f)].size() == 0x20000, "write-back changed the file length");
    // A read-only view of a writable mapping does not write back.
    uint32_t r = e.map(m, F_READ); e.mem.protect(r, 0x1000, PROT_R);
    EXPECT(e.call("unmapviewoffile", {r}) == 1, "unmap read view");
    EXPECT(e.files[e.native(f)] == data, "read view changed the file");
    // After the file handle is closed the mapping still maps, and unmap neither crashes nor writes.
    uint32_t w = e.map(m, F_WRITE); e.call("closehandle", {f}); e.mem.w8(w, 0x11);
    EXPECT(e.call("unmapviewoffile", {w}) == 1, "unmap after the file was closed");
    // Executable views are DBT-invalidated on map and on unmap.
    const uint32_t xf = e.add_file(pattern(0x2000)), xm = e.create(xf, P_XRW, 0);
    EXPECT(xm != 0, "EXECUTE_READWRITE mapping failed (%u)", e.err());
    e.invalidated.clear();
    const uint32_t xv = e.map(xm, F_WRITE | F_EXEC);
    EXPECT(xv && (e.mem.protect_of(xv) & PROT_X) && !e.invalidated.empty(), "executable view is not PROT_X or not invalidated");
    e.invalidated.clear(); e.call("unmapviewoffile", {xv});
    EXPECT(!e.invalidated.empty(), "executable view unmap did not invalidate");
    EXPECT(e.map(xm, F_EXEC | F_READ) != 0, "exec read view failed");
    const uint32_t ro = e.create(e.add_file(pattern(0x1000)), P_RO, 0);
    EXPECT(e.map(ro, F_EXEC) == 0 && e.err() == 5, "exec view of a non-exec mapping: error %u", e.err());
    const uint32_t xr = e.create(e.add_file(pattern(0x1000)), P_XR, 0);
    EXPECT(xr != 0, "EXECUTE_READ mapping failed (%u)", e.err());
}

static void test_errors() {
    Env e;
    const uint32_t empty = e.add_file({});
    EXPECT(e.create(empty, P_RO, 0) == 0 && e.err() == 1006, "0-byte file, size 0: error %u (want 1006)", e.err());
    EXPECT(e.create(empty, P_RW, 0) == 0 && e.err() == 1006, "0-byte file RW, size 0: error %u (want 1006)", e.err());
    const uint32_t grown = e.create(empty, P_RW, 0x2000);
    EXPECT(grown != 0 && e.files[e.native(empty)].size() == 0x2000, "0-byte file with an explicit size should map and grow");
    EXPECT(e.create(0x1234, P_RW, 0x1000) == 0 && e.err() == 6, "unknown file handle: error %u", e.err());
    EXPECT(e.map(0x4321, F_READ) == 0 && e.err() == 6, "bad mapping handle: error %u", e.err());
    EXPECT(e.call("unmapviewoffile", {0x12340000u}) == 0 && e.err() == 487, "bad unmap address: error %u", e.err());
    // Pagefile mappings and names keep working beside file-backed ones.
    const uint32_t pm = e.create(INVALID, P_RW, 0x20000);
    EXPECT(pm != 0, "pagefile mapping failed (%u)", e.err());
    const uint32_t pv = e.map(pm, F_WRITE);
    EXPECT(pv && e.mem.r32(pv) == 0, "pagefile view not zero");
    e.mem.w32(pv, 0xdeadbeefu); e.call("unmapviewoffile", {pv});
    const uint32_t pv2 = e.map(pm, F_READ);
    EXPECT(pv2 && e.mem.r32(pv2) == 0xdeadbeefu, "pagefile contents did not survive between views");
    e.call("unmapviewoffile", {pv2});
    const uint32_t name = e.guest.put_str("shared-map");
    const uint32_t nf = e.add_file(pattern(0x1000));
    const uint32_t n1 = e.call("createfilemappinga", {nf, 0, P_RW, 0, 0, name});
    const uint32_t n2 = e.call("createfilemappinga", {nf, 0, P_RW, 0, 0, name});
    EXPECT(n1 != 0 && n2 != 0 && n1 != n2 && e.err() == 183, "named file mapping: second create error %u", e.err());
    const uint32_t n3 = e.call("openfilemappinga", {F_WRITE, 0, name});
    EXPECT(n3 != 0, "OpenFileMapping on a file-backed mapping failed (%u)", e.err());
}

// A guest write to an offset the view never touched survives UnmapViewOfFile and FlushViewOfFile, only the
// modified bytes are written back, an unmodified view writes nothing, and the file position is left alone.
static void test_dirty_runs() {
    Env e; auto data = pattern(0x20000);
    const uint32_t f = e.add_file(data), m = e.create(f, P_RW, 0);
    EXPECT(m != 0, "RW mapping failed (%u)", e.err());
    EXPECT(e.pos[e.native(f)] == 0, "CreateFileMapping moved the file position");
    uint32_t v = e.map(m, F_WRITE);
    e.guest_write(f, 200, 0x77); data[200] = 0x77;
    const uint64_t cursor = e.pos[e.native(f)];
    EXPECT(e.call("flushviewoffile", {v, 0}) == 1 && e.writes == 0, "flush of an unmodified view wrote to the file (%u writes)", e.writes);
    e.mem.w8(v + 3, 0xaa); data[3] = 0xaa;
    EXPECT(e.call("flushviewoffile", {v, 0}) == 1, "flush failed (%u)", e.err());
    EXPECT(e.writes == 1 && e.files[e.native(f)][3] == 0xaa && e.files[e.native(f)][200] == 0x77, "flush wrote more than the modified run (%u writes)", e.writes);
    EXPECT(e.pos[e.native(f)] == cursor, "FlushViewOfFile moved the file position");
    e.mem.w8(v + 0x10000, 0xbb); e.mem.w8(v + 0x10001, 0xbc); e.mem.w8(v + 0x1ffff, 0xcc);
    data[0x10000] = 0xbb; data[0x10001] = 0xbc; data[0x1ffff] = 0xcc;
    e.guest_write(f, 201, 0x78); data[201] = 0x78;
    const unsigned before = e.writes;
    EXPECT(e.call("unmapviewoffile", {v}) == 1, "unmap");
    EXPECT(e.writes == before + 2, "unmap wrote %u runs, want 2", e.writes - before);
    EXPECT(e.files[e.native(f)] == data, "unmap clobbered a concurrent write or lost a modified run");
    EXPECT(e.pos[e.native(f)] == 202, "UnmapViewOfFile moved the file position");
    // A view nothing wrote to costs no host write.
    v = e.map(m, F_WRITE); const unsigned idle = e.writes;
    EXPECT(e.call("unmapviewoffile", {v}) == 1 && e.writes == idle, "unmodified view wrote to the file");
    // The copy the next view starts from holds the bytes that were written back.
    v = e.map(m, F_READ); EXPECT(v && e.mem.r8(v + 3) == 0xaa && e.mem.r8(v + 0x1ffff) == 0xcc, "next view lost the written-back bytes");
    e.call("unmapviewoffile", {v});
}

// Views are placed below 0x7FFD0000, a freed address is reused, and a full arena is ERROR_NOT_ENOUGH_MEMORY.
static void test_view_arena() {
    Env e; const uint32_t m = e.create(e.add_file(pattern(0x2000)), P_RO, 0);
    const uint32_t first = e.map(m, F_READ); EXPECT(first == 0x64000000u, "first view at 0x%x", first);
    EXPECT(e.call("unmapviewoffile", {first}) == 1, "unmap");
    for (unsigned i = 0; i < 8000; ++i) {
        const uint32_t v = e.map(m, F_READ);
        if (v != first) { EXPECT(false, "cycle %u: view 0x%x, want reuse of 0x%x (error %u)", i, v, first, e.err()); return; }
        if (e.call("unmapviewoffile", {v}) != 1) { EXPECT(false, "cycle %u: unmap failed", i); return; }
    }
    // Fill the arena with live views: every one is below 0x7FFD0000 and the first miss is ERROR_NOT_ENOUGH_MEMORY.
    std::vector<uint32_t> views; uint32_t top = 0;
    for (unsigned i = 0; i < 7500; ++i) {
        const uint32_t mi = e.create(INVALID, P_RO, 0x1000); if (!mi) { EXPECT(false, "pagefile mapping %u failed", i); break; }
        const uint32_t v = e.map(mi, F_READ);
        if (!v) { EXPECT(e.err() == 8, "full arena: error %u (want 8)", e.err()); break; }
        EXPECT(v + 0x1000 <= 0x7FFC0000u && v >= 0x64000000u, "view 0x%x outside the arena", v); top = std::max(top, v);
        views.push_back(v);
    }
    EXPECT(views.size() > 6000 && views.size() < 7500, "arena held %zu views", views.size());
    EXPECT(top < 0x7FFC0000u, "a view reached the runtime pages (0x%x)", top);
    // Unmapping one view frees its slot for the next request.
    if (!views.empty()) {
        EXPECT(e.call("unmapviewoffile", {views[3]}) == 1, "unmap");
        const uint32_t mi = e.create(INVALID, P_RO, 0x1000), v = e.map(mi, F_READ);
        EXPECT(v == views[3], "freed slot 0x%x not reused (got 0x%x, error %u)", views[3], v, e.err());
    }
}

// A writable mapping needs a handle opened for writing; live mappings share a 256 MiB budget.
static void test_access_and_cap() {
    Env e; const uint32_t ro = e.add_file(pattern(0x1000), false);
    EXPECT(e.create(ro, P_RW, 0) == 0 && e.err() == 5, "RW mapping on a read-only handle: error %u (want 5)", e.err());
    EXPECT(e.create(ro, P_XRW, 0) == 0 && e.err() == 5, "XRW mapping on a read-only handle: error %u (want 5)", e.err());
    EXPECT(e.create(ro, P_RO, 0) != 0 && e.create(ro, P_WC, 0) != 0 && e.create(ro, P_XR, 0) != 0, "read-only protections must work on a read-only handle");
    // The three mappings above hold 12 KiB; two just-under-128 MiB ones leave 4 KiB of the budget.
    const uint32_t a = e.add_file(std::vector<uint8_t>(0x8000000 - 0x2000, 1)), b = e.add_file(std::vector<uint8_t>(0x8000000 - 0x2000, 2));
    const uint32_t ma = e.create(a, P_RO, 0), mb = e.create(b, P_RO, 0);
    EXPECT(ma != 0 && mb != 0, "two 128 MiB mappings failed (%u)", e.err());
    const uint32_t c = e.add_file(pattern(0x2000));
    EXPECT(e.create(c, P_RW, 0) == 0 && e.err() == 8, "mapping over the aggregate cap: error %u (want 8)", e.err());
    EXPECT(e.files[e.native(c)].size() == 0x2000 && e.writes == 0, "a refused mapping changed the file");
    e.call("closehandle", {ma});
    EXPECT(e.create(c, P_RW, 0) != 0, "closing a mapping did not release its budget (%u)", e.err());
}

// Pagefile mappings draw on the same 256 MiB budget as file-backed ones, and CloseHandle gives it back.
static void test_pagefile_cap() {
    Env e;
    const uint32_t a = e.create(INVALID, P_RW, 0x8000000), b = e.create(INVALID, P_RW, 0x7FFF000);
    EXPECT(a != 0 && b != 0, "pagefile mappings within the budget failed (%u)", e.err());
    EXPECT(e.create(INVALID, P_RW, 0x2000) == 0 && e.err() == 8, "pagefile mapping over the cap: error %u (want 8)", e.err());
    const uint32_t f = e.add_file(pattern(0x2000));
    EXPECT(e.create(f, P_RW, 0) == 0 && e.err() == 8, "file mapping over a pagefile-filled budget: error %u (want 8)", e.err());
    EXPECT(e.create(INVALID, P_RW, 0x1000) != 0, "a mapping that fits the remaining budget failed (%u)", e.err());
    e.call("closehandle", {a});
    EXPECT(e.create(INVALID, P_RW, 0x2000) != 0, "closing a pagefile mapping did not release its budget (%u)", e.err());
}

// CreateFileA decides writability from the access mask: GENERIC_WRITE, MAXIMUM_ALLOWED and GENERIC_ALL allow a writable
// mapping, GENERIC_READ does not.
static void test_create_file_access() {
    Env e; const uint32_t name = e.guest.put_str("a.bin");
    const struct { uint32_t access; bool writable; const char* what; } cases[] = {
        {0x80000000u, false, "GENERIC_READ"}, {0x40000000u, true, "GENERIC_WRITE"}, {0xC0000000u, true, "GENERIC_READ|WRITE"},
        {0x02000000u, true, "MAXIMUM_ALLOWED"}, {0x10000000u, true, "GENERIC_ALL"}, {0x00000002u, true, "FILE_WRITE_DATA"},
        {0x00000004u, true, "FILE_APPEND_DATA"}, {0x00000001u, false, "FILE_READ_DATA"},
    };
    for (const auto& k : cases) {
        const uint32_t h = e.call("createfilea", {name, k.access, 3, 0, 3, 0, 0});
        EXPECT(h != INVALID && e.last_access == k.access, "CreateFileA(%s) failed or lost its access mask", k.what);
        if (h == INVALID) continue;
        const uint32_t m = e.create(h, P_RW, 0);
        if (k.writable) EXPECT(m != 0, "%s: PAGE_READWRITE refused (%u)", k.what, e.err());
        else EXPECT(m == 0 && e.err() == 5, "%s: PAGE_READWRITE gave error %u (want 5)", k.what, e.err());
        EXPECT(e.create(h, P_RO, 0) != 0, "%s: PAGE_READONLY refused (%u)", k.what, e.err());
        EXPECT(e.call("closehandle", {h}) == 1 && !e.guest.writable_file_handles.count(h), "%s: CloseHandle left the handle writable", k.what);
    }
}

// A host write that fails leaves the file, the file position and the snapshot alone, so the next flush writes the same
// dirty bytes; UnmapViewOfFile still unmaps the view when its write-back fails.
static void test_failed_write() {
    Env e; auto data = pattern(0x20000);
    const uint32_t f = e.add_file(data), m = e.create(f, P_RW, 0), v = e.map(m, F_WRITE);
    e.guest_write(f, 200, 0x77); data[200] = 0x77; const uint64_t cursor = e.pos[e.native(f)];
    e.mem.w8(v + 3, 0xaa); e.mem.w8(v + 0x10000, 0xbb); data[3] = 0xaa; data[0x10000] = 0xbb;
    e.fail_writes = true;
    EXPECT(e.call("flushviewoffile", {v, 0}) == 0 && e.err() == 29, "flush with a failing host write: error %u (want 29)", e.err());
    EXPECT(e.pos[e.native(f)] == cursor, "a failed write moved the file position");
    EXPECT(e.files[e.native(f)][3] != 0xaa && e.files[e.native(f)][0x10000] != 0xbb, "a failed write reached the file");
    e.fail_writes = false;
    EXPECT(e.call("flushviewoffile", {v, 0}) == 1, "retry flush failed (%u)", e.err());
    EXPECT(e.files[e.native(f)] == data, "retry flush did not write the dirty bytes (or touched others)");
    EXPECT(e.pos[e.native(f)] == cursor, "the retry moved the file position");
    // Unmap with a failing write-back: the view is gone, the mapping handle still works.
    e.mem.w8(v + 5, 0xcc); e.fail_writes = true;
    EXPECT(e.call("unmapviewoffile", {v}) == 1 && !e.mem.mapped(v), "a failed write-back left the view mapped");
    e.fail_writes = false;
    EXPECT(e.map(m, F_READ) != 0, "mapping unusable after a failed unmap write-back (%u)", e.err());
}

int main() {
    test_read_only();
    test_offset_and_partial();
    test_copy_on_write();
    test_write_back();
    test_errors();
    test_dirty_runs();
    test_view_arena();
    test_access_and_cap();
    test_pagefile_cap();
    test_create_file_access();
    test_failed_write();
    if (failures) { printf("x86-file-mapping: %d failure(s)\n", failures); return 1; }
    printf("x86-file-mapping: ok\n");
    return 0;
}
