// SPDX-License-Identifier: GPL-3.0-or-later
// Offline checks for the wave 11b runtime fixes (issues #562 and #561):
//   (1) kernel32 WriteFile on disk handles: chunking, short and failed writes, 0-byte writes, argument checks;
//   (2) SetEnvironmentVariable accepts a leading '=' name such as "=C:" but rejects "=", "A=B" and "";
//   (3) cooperative worker bodies never sleep wall-clock time on a finite wait that nothing can satisfy;
//   (4) CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS) with Process32First and Process32Next;
//   (5) the DBT leaves the generation of a non-executable data page alone and ends a block at LOOP.
// Runs in-memory i686 code and thunks, so it needs no cross compiler. Built with ASan and UBSan by x86-wave11b-runtime.sh.
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>
#include "../host/x86/x86_play.h"

using namespace x86;

static int failures = 0;
#define EXPECT(c, ...) do { if (!(c)) { ++failures; std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

constexpr uint32_t kChunk = 1u << 24;
constexpr uint32_t kBigBuf = 0x1000000, kBigSize = kChunk + 0x2000;  // a mapping a little over one write chunk

struct Rig {
    Memory mem; ThunkTable th; Host host; Registry reg; Guest g{mem, host, reg}; Cpu cpu{mem, th};
    Rig() {
        mem.map(0x1000, 0x30000, PROT_R | PROT_W);
        mem.map(0x40000, 0x1000, PROT_R | PROT_W | PROT_X);
        mem.map(0x50000, 0x1000, PROT_R);  // readable, not writable
        mem.map(kBigBuf, kBigSize, PROT_R | PROT_W);
        th.base = 0x7FFE0000; map_thunk_page(mem, th);
        cpu.dbt_enabled = false;
        g.cur_teb = 0x1000;
        host.tick_count = [] { return uint64_t(0); };
        g.register_all();
        cpu.reg[ESP] = 0x2f000; cpu.fs_base = 0x1000;
        mem.w32(cpu.fs_base + 0x24, 5);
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
    uint32_t error() { return mem.r32(cpu.fs_base + 0x34); }
};

// Host file layer: handle 77 is writable, handle 78 is read-only. Every Write call is recorded.
struct FakeFiles {
    std::vector<uint32_t> write_sizes;
    std::vector<uint8_t> received;
    uint32_t fail_on_call = 0;     // 1-based Write call that fails with error 112 after taking half its bytes
    uint32_t accept_limit = 0;     // when nonzero, a Write takes at most this many bytes
    void install(Host& host) {
        host.file_call = [this](Host::FileCall& q) {
            if (q.kind != Host::FileCall::Kind::Write) { q.error = 120; return; }
            if (q.handle == 78) { q.error = 5; return; }  // ERROR_ACCESS_DENIED, also for a 0-byte write
            if (q.handle != 77) { q.error = 6; return; }
            write_sizes.push_back(uint32_t(q.data.size()));
            uint32_t take = uint32_t(q.data.size());
            if (accept_limit && take > accept_limit) take = accept_limit;
            if (fail_on_call && write_sizes.size() == fail_on_call) {
                take /= 2;
                received.insert(received.end(), q.data.begin(), q.data.begin() + take);
                q.args[0] = take; q.error = 112; return;
            }
            received.insert(received.end(), q.data.begin(), q.data.begin() + take);
            q.args[0] = take; q.succeeded = true;
        };
    }
};

static void test_write_file() {
    Rig r; FakeFiles files; files.install(r.host);
    const uint32_t rw = r.g.add_file_handle(77, true), ro = r.g.add_file_handle(78, false);
    const uint32_t written = 0x3000, text = 0x3100;
    r.mem.write_bytes(text, "hello", 6);
    auto reset = [&] { files.write_sizes.clear(); files.received.clear(); files.fail_on_call = 0; files.accept_limit = 0; r.mem.w32(written, 0xdeadbeefu); };

    // A small write reaches the host once and reports its byte count.
    reset();
    EXPECT(r.call("kernel32.dll", "WriteFile", {rw, text, 5, written, 0}) == 1 && r.error() == 0 && r.mem.r32(written) == 5, "small write");
    EXPECT(files.write_sizes == std::vector<uint32_t>{5} && std::string(files.received.begin(), files.received.end()) == "hello", "small write payload");

    // More than 16 MiB goes out in 16 MiB chunks and arrives intact.
    reset();
    for (uint32_t i = 0; i < kBigSize; i += 4096) r.mem.w32(kBigBuf + i, i / 4096u + 1u);
    EXPECT(r.call("kernel32.dll", "WriteFile", {rw, kBigBuf, kBigSize, written, 0}) == 1 && r.mem.r32(written) == kBigSize, "multi-chunk write");
    EXPECT(files.write_sizes == (std::vector<uint32_t>{kChunk, 0x2000}), "chunk sizes %zu", files.write_sizes.size());
    bool intact = files.received.size() == kBigSize;
    for (uint32_t i = 0; intact && i < kBigSize; i += 4096) { uint32_t v; std::memcpy(&v, &files.received[i], 4); intact = v == i / 4096u + 1u; }
    EXPECT(intact, "multi-chunk payload differs");

    // A write that fails in its second chunk returns 0 with the host error and reports the bytes already written.
    reset(); files.fail_on_call = 2;
    EXPECT(r.call("kernel32.dll", "WriteFile", {rw, kBigBuf, kBigSize, written, 0}) == 0 && r.error() == 112, "failed second chunk (err %u)", r.error());
    EXPECT(r.mem.r32(written) == kChunk, "partial count %u", r.mem.r32(written));  // the failed chunk is not counted

    // A first chunk the host takes only in part stops the write at that count and still succeeds.
    reset(); files.accept_limit = 1000;
    EXPECT(r.call("kernel32.dll", "WriteFile", {rw, kBigBuf, kBigSize, written, 0}) == 1 && r.mem.r32(written) == 1000 && files.write_sizes.size() == 1, "short write");

    // A 0-byte write still reaches the host, so a read-only handle is refused.
    reset();
    EXPECT(r.call("kernel32.dll", "WriteFile", {rw, text, 0, written, 0}) == 1 && r.mem.r32(written) == 0 && files.write_sizes == std::vector<uint32_t>{0}, "0-byte write on a writable handle");
    reset();
    EXPECT(r.call("kernel32.dll", "WriteFile", {ro, text, 0, written, 0}) == 0 && r.error() == 5, "0-byte write on a read-only handle (err %u)", r.error());
    EXPECT(r.call("kernel32.dll", "WriteFile", {ro, text, 5, written, 0}) == 0 && r.error() == 5, "write on a read-only handle (err %u)", r.error());
    EXPECT(r.call("kernel32.dll", "WriteFile", {rw, text, 5, 0, 0}) == 1, "null lpNumberOfBytesWritten is allowed");

    // Argument checks.
    reset();
    EXPECT(r.call("kernel32.dll", "WriteFile", {rw, text, 5, written, 0x50000}) == 0 && r.error() == 87 && files.write_sizes.empty(), "read-only overlapped is refused");
    EXPECT(r.call("kernel32.dll", "WriteFile", {rw, text, 5, written, 0x90000000u}) == 0 && r.error() == 87 && files.write_sizes.empty(), "unmapped overlapped is refused");
    EXPECT(r.call("kernel32.dll", "WriteFile", {0x4242, text, 5, written, 0}) == 0 && r.error() == 6, "bad handle (err %u)", r.error());
    EXPECT(r.call("kernel32.dll", "WriteFile", {rw, 0x90000000u, 5, written, 0}) == 0 && r.error() == 87 && files.write_sizes.empty(), "unreadable buffer");
    EXPECT(r.call("kernel32.dll", "WriteFile", {rw, 0xfffffff0u, 0x100, written, 0}) == 0 && r.error() == 87, "buffer past 4 GiB");
    EXPECT(r.call("kernel32.dll", "WriteFile", {rw, text, 5, 0x50000, 0}) == 0 && r.error() == 87 && files.write_sizes.empty(), "unwritable count pointer");

    // The console handles keep their behavior.
    EXPECT(r.call("kernel32.dll", "WriteFile", {Host::H_STDOUT, text, 5, written, 0}) == 1 && r.mem.r32(written) == 5 && r.host.out == "hello", "stdout");
    EXPECT(r.call("kernel32.dll", "WriteFile", {Host::H_STDERR, text, 2, written, 0}) == 1 && r.host.err == "he", "stderr");
    EXPECT(r.call("kernel32.dll", "WriteFile", {0x4242, text, 5, written, 0}) == 0, "an unknown handle stays invalid");
}

static void test_environment() {
    Rig r;
    const uint32_t out = 0x3000;
    auto get = [&](const char* name, bool wide) -> uint32_t {
        return wide ? r.call("kernel32.dll", "GetEnvironmentVariableW", {r.g.put_wstr(std::u16string(name, name + std::strlen(name))), out, 64})
                    : r.call("kernel32.dll", "GetEnvironmentVariableA", {r.g.put_str(name), out, 64});
    };
    for (bool wide : {false, true}) {
        const char* api = wide ? "SetEnvironmentVariableW" : "SetEnvironmentVariableA";
        auto put = [&](const char* s) { return wide ? r.g.put_wstr(std::u16string(s, s + std::strlen(s))) : r.g.put_str(s); };
        EXPECT(r.call("kernel32.dll", api, {put("=C:"), put("C:\\work")}) == 1 && r.error() == 0, "%s sets =C:", api);
        EXPECT(get("=C:", wide) == 7, "%s: =C: round-trips", api);
        EXPECT(get("=c:", wide) == 7, "%s: =c: matches without regard to case", api);
        EXPECT(r.call("kernel32.dll", api, {put("=C:"), 0}) == 1 && get("=C:", wide) == 0 && r.error() == 203, "%s deletes =C:", api);
        EXPECT(r.call("kernel32.dll", api, {put("="), put("x")}) == 0 && r.error() == 87, "%s rejects =", api);
        EXPECT(r.call("kernel32.dll", api, {put("A=B"), put("x")}) == 0 && r.error() == 87, "%s rejects A=B", api);
        EXPECT(r.call("kernel32.dll", api, {put("==B"), put("x")}) == 0 && r.error() == 87, "%s rejects ==B", api);
        EXPECT(r.call("kernel32.dll", api, {put(""), put("x")}) == 0 && r.error() == 87, "%s rejects an empty name", api);
    }
    // The block returned by GetEnvironmentStrings carries the "=C:=value" entry and drops it again on delete.
    auto block_has = [&](const char* needle) {
        const uint32_t block = r.call("kernel32.dll", "GetEnvironmentStringsA", {});
        for (uint32_t p = block; r.mem.r8(p); p += uint32_t(r.g.str(p).size()) + 1) if (r.g.str(p) == needle) return true;
        return false;
    };
    r.call("kernel32.dll", "SetEnvironmentVariableA", {r.g.put_str("=D:"), r.g.put_str("D:\\data")});
    EXPECT(block_has("=D:=D:\\data"), "environment block keeps =D:");
    r.call("kernel32.dll", "SetEnvironmentVariableA", {r.g.put_str("=D:"), 0});
    EXPECT(!block_has("=D:=D:\\data"), "environment block drops =D:");
}

// A worker body is simulated by in_thread_body: nothing below it can signal an object, so a finite wait must not sleep.
static void test_worker_waits() {
    using clock = std::chrono::steady_clock;
    auto ms_since = [](clock::time_point t) { return std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - t).count(); };
    {
        Rig r;
        const uint32_t e1 = r.call("kernel32.dll", "CreateEventA", {0, 0, 0, 0}), e2 = r.call("kernel32.dll", "CreateEventA", {0, 0, 0, 0});
        r.mem.w32(0x3000, e1); r.mem.w32(0x3004, e2);
        r.g.in_thread_body = true;
        auto t = clock::now();
        EXPECT(r.call("kernel32.dll", "WaitForSingleObject", {e1, 30000}) == 258u, "worker WaitForSingleObject");
        EXPECT(r.call("kernel32.dll", "WaitForMultipleObjects", {2, 0x3000, 0, 30000}) == 258u, "worker WaitForMultipleObjects any");
        EXPECT(r.call("kernel32.dll", "WaitForMultipleObjects", {2, 0x3000, 1, 30000}) == 258u, "worker WaitForMultipleObjects all");
        EXPECT(ms_since(t) < 100, "worker guest waits took %lld ms", (long long)ms_since(t));
        // queue_wait: a finite wait times out at once, an infinite one parks the body.
        r.g.worker_idle_waits = 0;  // the three waits above are one timeout streak; a fourth would park the body
        t = clock::now();
        EXPECT(!r.g.queue_wait(r.cpu, r.g.condition_queues, 7, 30000, "SleepConditionVariable", nullptr), "worker queue_wait finite");
        EXPECT(ms_since(t) < 100 && r.g.condition_queues[7].waiters == 0, "worker queue_wait took %lld ms", (long long)ms_since(t));
        bool parked = false;
        try { r.g.queue_wait(r.cpu, r.g.condition_queues, 7, 0xffffffffu, "SleepConditionVariable", nullptr); }
        catch (const Guest::ThreadPark&) { parked = true; }
        catch (const Fault&) {}
        EXPECT(parked && r.g.condition_queues[7].waiters == 0, "worker queue_wait infinite did not park");
        r.g.in_thread_body = false;
        // The creator keeps its real wait.
        t = clock::now();
        EXPECT(r.call("kernel32.dll", "WaitForSingleObject", {e1, 60}) == 258u && ms_since(t) >= 50, "creator wait slept %lld ms", (long long)ms_since(t));
        t = clock::now();
        EXPECT(!r.g.queue_wait(r.cpu, r.g.condition_queues, 8, 60, "SleepConditionVariable", nullptr) && ms_since(t) >= 50, "creator queue_wait slept %lld ms", (long long)ms_since(t));
    }
    {
        // Native events: a worker's finite wait is capped at one park slice, the creator's is passed through.
        Rig r;
        std::vector<uint32_t> timeouts;
        r.host.native_events.create = [](bool, bool) { return uintptr_t(0x7100); };
        r.host.native_events.set = [](uintptr_t) {};
        r.host.native_events.wait_multiple = [&](const uintptr_t*, uint32_t, bool, uint32_t t) { timeouts.push_back(t); return 258u; };
        const uint32_t ev = r.call("kernel32.dll", "CreateEventA", {0, 0, 0, 0});
        r.mem.w32(0x3000, ev);
        r.g.in_thread_body = true;
        auto t = clock::now();
        timeouts.clear();
        EXPECT(r.call("kernel32.dll", "WaitForSingleObject", {ev, 30000}) == 258u && timeouts.back() == Host::WORKER_PARK_SLICE_MS, "worker native single wait capped");
        EXPECT(r.call("kernel32.dll", "WaitForMultipleObjects", {1, 0x3000, 0, 30000}) == 258u && timeouts.back() == Host::WORKER_PARK_SLICE_MS, "worker native any wait capped");
        EXPECT(r.call("kernel32.dll", "WaitForMultipleObjects", {1, 0x3000, 1, 30000}) == 258u && timeouts.back() == Host::WORKER_PARK_SLICE_MS, "worker native all wait capped");
        r.g.worker_idle_waits = 0;  // the three waits above are one timeout streak; a fourth would park the body
        EXPECT(r.call("kernel32.dll", "WaitForSingleObject", {ev, 5}) == 258u && timeouts.back() == 5, "a short worker wait keeps its timeout");
        EXPECT(ms_since(t) < 100, "worker native waits took %lld ms", (long long)ms_since(t));
        r.g.in_thread_body = false;
        EXPECT(r.call("kernel32.dll", "WaitForSingleObject", {ev, 30000}) == 258u && timeouts.back() == 30000, "creator native wait passes its timeout through");
        EXPECT(r.call("kernel32.dll", "WaitForMultipleObjects", {1, 0x3000, 0, 30000}) == 258u && timeouts.back() == 30000, "creator native any wait passes its timeout through");
    }
}

static void test_process_snapshot() {
    Rig r;
    r.g.exe_path = "C:\\games\\sample\\app.exe";
    const uint32_t entry = 0x3000;
    auto fresh = [&](uint32_t size) { for (uint32_t i = 4; i < 296; i += 4) r.mem.w32(entry + i, 0xa5a5a5a5u); r.mem.w32(entry, size); };
    for (uint32_t flags : {1u, 4u, 8u, 0xdu}) EXPECT(r.call("kernel32.dll", "CreateToolhelp32Snapshot", {flags, 0}) == 0xffffffffu && r.error() == 50, "flags %u stay unsupported", flags);
    EXPECT(r.call("kernel32.dll", "CreateToolhelp32Snapshot", {0, 0}) == 0xffffffffu && r.error() == 87, "no flags");
    const uint32_t snap = r.call("kernel32.dll", "CreateToolhelp32Snapshot", {2, 0});
    EXPECT(snap != 0xffffffffu && snap >= 0x79000000u && r.error() == 0, "process snapshot handle");

    // Process32Next on a fresh snapshot returns the first entry, then the list ends.
    fresh(296);
    EXPECT(r.call("kernel32.dll", "Process32Next", {snap, entry}) == 1 && r.error() == 0, "Process32Next on a fresh snapshot");
    EXPECT(r.mem.r32(entry) == 296 && r.mem.r32(entry + 4) == 0 && r.mem.r32(entry + 8) == Host::process_id && r.mem.r32(entry + 12) == 0 &&
           r.mem.r32(entry + 16) == 0 && r.mem.r32(entry + 20) == 1 && r.mem.r32(entry + 24) == 0 && r.mem.r32(entry + 28) == 8 && r.mem.r32(entry + 32) == 0, "entry fields");
    EXPECT(r.g.str(entry + 36) == "app.exe", "exe name %s", r.g.str(entry + 36).c_str());
    EXPECT(r.call("kernel32.dll", "Process32Next", {snap, entry}) == 0 && r.error() == 18, "end of list (err %u)", r.error());
    EXPECT(r.call("kernel32.dll", "Process32Next", {snap, entry}) == 0 && r.error() == 18, "end of list stays");

    // Process32First restarts the list.
    fresh(296);
    EXPECT(r.call("kernel32.dll", "Process32First", {snap, entry}) == 1 && r.error() == 0 && r.g.str(entry + 36) == "app.exe", "Process32First restarts");
    EXPECT(r.call("kernel32.dll", "Process32Next", {snap, entry}) == 0 && r.error() == 18, "one entry only");

    // Argument checks keep the caller's dwSize.
    fresh(100);
    EXPECT(r.call("kernel32.dll", "Process32First", {snap, entry}) == 0 && r.error() == 24 && r.mem.r32(entry) == 100, "short dwSize (err %u)", r.error());
    EXPECT(r.call("kernel32.dll", "Process32Next", {snap, entry}) == 0 && r.error() == 24, "short dwSize on Next");
    fresh(400);
    EXPECT(r.call("kernel32.dll", "Process32First", {snap, entry}) == 1 && r.mem.r32(entry) == 400, "a larger dwSize is kept");
    EXPECT(r.call("kernel32.dll", "Process32First", {snap, 0}) == 0 && r.error() == 998, "null entry (err %u)", r.error());
    EXPECT(r.call("kernel32.dll", "Process32First", {snap, 0x50000}) == 0 && r.error() == 998, "read-only entry (err %u)", r.error());
    EXPECT(r.call("kernel32.dll", "Process32First", {0x1234, entry}) == 0 && r.error() == 6, "not a snapshot (err %u)", r.error());

    // A long image name is cut to 259 characters and stays NUL-terminated.
    r.g.exe_path = "C:\\x\\" + std::string(300, 'n');
    fresh(296);
    EXPECT(r.call("kernel32.dll", "Process32First", {snap, entry}) == 1 && r.g.str(entry + 36) == std::string(259, 'n') && r.mem.r8(entry + 36 + 259) == 0, "long name truncated");
    r.g.exe_path = "plain.exe";
    EXPECT(r.call("kernel32.dll", "Process32First", {snap, entry}) == 1 && r.g.str(entry + 36) == "plain.exe", "name without a directory");

    EXPECT(r.call("kernel32.dll", "CloseHandle", {snap}) == 1, "CloseHandle on the snapshot");
    EXPECT(r.call("kernel32.dll", "Process32First", {snap, entry}) == 0 && r.error() == 6, "closed snapshot is invalid");
    EXPECT(r.g.process_snapshots.empty(), "snapshot table is empty");
}

namespace {
constexpr uint32_t CODE = 0x10000, DATA = 0x20000, XPAGE = 0x30000, PAGE = 4096;
struct DbtRig {
    Memory mem; ThunkTable th; Cpu cpu{mem, th};
    DbtRig() {
        mem.map(CODE, PAGE, PROT_R | PROT_W);
        mem.map(DATA, PAGE, PROT_R | PROT_W);
        mem.map(XPAGE, PAGE, PROT_R | PROT_W | PROT_X);
        cpu.dbt_enabled = true;
    }
    void load(const std::vector<uint8_t>& code) {
        mem.protect(CODE, PAGE, PROT_R | PROT_W);
        mem.write_bytes(CODE, code.data(), uint32_t(code.size()));
        mem.protect(CODE, PAGE, PROT_R | PROT_X);
    }
    void run(uint32_t stop) { cpu.eip = CODE; cpu.eflags = 2; cpu.run(stop); }
};
std::vector<uint8_t> store_to(uint32_t target) {  // mov [target],eax ; hlt
    return {0x89, 0x05, uint8_t(target), uint8_t(target >> 8), uint8_t(target >> 16), uint8_t(target >> 24), 0xF4};
}
}  // namespace

static void test_dbt() {
    DbtRig m;
    if (!m.mem.base()) { std::printf("x86-wave11b-runtime: DBT needs reserved-base memory, skipping its checks\n"); return; }
    // An absolute store to a non-executable page leaves the page generation alone, and the cached block is reused.
    m.load(store_to(DATA + 0x40));
    const uint32_t before = m.mem.page_generation(DATA);
    m.cpu.reg[EAX] = 0x11111111u;
    m.run(CODE + 6);
    EXPECT(m.cpu.translated_blocks == 1 && m.mem.r32(DATA + 0x40) == 0x11111111u, "data store translated and executed");
    EXPECT(m.mem.page_generation(DATA) == before, "data page generation moved from %u to %u", before, m.mem.page_generation(DATA));
    const void* const block = m.cpu.dbt_cache.count(CODE) ? m.cpu.dbt_cache.at(CODE).code.get() : nullptr;
    EXPECT(block != nullptr, "block was not cached");
    m.cpu.reg[EAX] = 0x22222222u;
    m.run(CODE + 6);
    EXPECT(m.mem.r32(DATA + 0x40) == 0x22222222u && m.cpu.translated_blocks == 2 && m.cpu.dbt_cache.count(CODE) == 1 &&
           m.cpu.dbt_cache.at(CODE).code.get() == block, "block was translated again");
    EXPECT(m.mem.page_generation(DATA) == before, "data page generation moved on the second run");

    // A store to an executable page still retires the code on it.
    DbtRig x;
    x.load(store_to(XPAGE + 0x40));
    const uint32_t xbefore = x.mem.page_generation(XPAGE);
    x.cpu.reg[EAX] = 0x33333333u;
    x.run(CODE + 6);
    EXPECT(x.mem.r32(XPAGE + 0x40) == 0x33333333u && x.mem.page_generation(XPAGE) > xbefore, "executable page generation did not move");
    // So does a protection change, which is a mem.protect transition.
    const uint32_t pbefore = x.mem.page_generation(XPAGE);
    x.mem.protect(XPAGE, PAGE, PROT_R | PROT_W);
    EXPECT(x.mem.page_generation(XPAGE) != pbefore, "protect did not move the generation");

    // LOOP: mov ecx,3 ; inc eax ; loop back ; hlt. The loop runs to completion and no block reaches past it.
    DbtRig l;
    l.load({0xB9, 3, 0, 0, 0, 0x40, 0xE2, 0xFD, 0xF4});
    l.cpu.reg[EAX] = 0;
    l.run(CODE + 8);
    EXPECT(l.cpu.reg[EAX] == 3 && l.cpu.reg[ECX] == 0 && l.cpu.eip == CODE + 8, "loop result eax=%u ecx=%u", l.cpu.reg[EAX], l.cpu.reg[ECX]);
    bool past = false;
    for (const auto& kv : l.cpu.dbt_cache) past |= kv.first + kv.second.guest_length > CODE + 8;
    EXPECT(!past, "a block extends past the LOOP");
}

int main() {
    test_write_file();
    test_environment();
    test_worker_waits();
    test_process_snapshot();
    test_dbt();
    if (failures) { std::printf("x86-wave11b-runtime: %d check(s) failed\n", failures); return 1; }
    std::printf("x86-wave11b-runtime: WriteFile, =C: environment, worker waits, process snapshot and DBT page generation checks pass\n");
    return 0;
}
