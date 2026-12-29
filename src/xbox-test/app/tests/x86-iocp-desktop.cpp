// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for the completion port, window station and desktop routes (x86_iocp_desktop.h). Every route is bound by
// Guest::register_all() with its stdcall slot count, and a second registration changes nothing. Each route is then checked against
// its result, its last error, or the state it keeps. Worker bodies are host thunks that run on a worker TEB, as CreateThread does.
#include <cstdio>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <string>
#include <vector>
#include "../host/x86/x86_iocp_desktop.h"
#include "../host/x86/x86_wave6_routes.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

constexpr uint32_t kStack = 0x2f000;
constexpr uint32_t kSentinel = 0xdeadbeefu;
constexpr uint32_t kUnmapped = 0x40000000u, kWrapped = 0xfffffff0u, kReadOnly = 0x50000u;
constexpr uint32_t kInvalid = 0xFFFFFFFFu, kInfinite = 0xFFFFFFFFu;
constexpr uint32_t kErrInvalidHandle = 6u, kErrNotEnoughMemory = 8u, kErrInvalidParameter = 87u;
constexpr uint32_t kErrBusy = 170u, kErrNoAccess = 998u, kWaitTimeout = 258u;
const char* const kKernel = "kernel32.dll", *const kUser = "user32.dll";

// One guest with every route bound by register_all(), and the memory the routes read and write.
struct Rig {
    Memory mem;
    ThunkTable table;
    Host host;
    Registry reg;
    Guest guest;
    Cpu cpu;
    Rig() : guest(mem, host, reg), cpu(mem, table) {
        mem.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X);
        mem.map(kReadOnly, 0x1000, PROT_R);
        mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
        guest.cur_teb = 0x1000;
        cpu.reg[ESP] = kStack;
        cpu.fs_base = 0x1000;
        guest.register_all();
    }
};

struct Outcome { uint32_t ret; uint32_t err; };

// Calls dll!name with the stdcall dwords `args`. The dword just past the arguments must survive the call.
static Outcome invoke(Rig& r, const char* dll, const char* name, std::initializer_list<uint32_t> args) {
    auto it = r.reg.map.find({std::string(dll), Registry::key_sym(name)});
    CHECK(it != r.reg.map.end());
    if (it == r.reg.map.end()) return Outcome{0u, 0u};
    CHECK(args.size() == it->second.argc);
    const uint32_t esp = r.cpu.reg[ESP];
    uint32_t index = 0;
    for (uint32_t v : args) r.mem.w32(esp + 4 + 4 * index++, v);
    r.mem.w32(esp + 4 + 4 * it->second.argc, kSentinel);
    r.mem.w32(r.cpu.fs_base + 0x34, 0u);
    const uint32_t ret = it->second.fn(r.cpu);
    CHECK(r.mem.r32(esp + 4 + 4 * it->second.argc) == kSentinel);
    return Outcome{ret, r.mem.r32(r.cpu.fs_base + 0x34)};
}

// Writes the dwords of a route's arguments at the top of the stack, for a route called from a worker body.
static void set_args(Cpu& c, std::initializer_list<uint32_t> args) {
    uint32_t index = 0;
    for (uint32_t v : args) c.mem.w32(c.reg[ESP] + 4 + 4 * index++, v);
}

static uint32_t buf(Rig& r, uint32_t bytes) {
    const uint32_t p = r.guest.heap.alloc(bytes);
    const std::vector<uint8_t> zero(bytes, 0);
    r.mem.write_bytes(p, zero.data(), bytes);
    return p;
}

static uint32_t text(Rig& r, const char* s) {
    const uint32_t n = uint32_t(std::strlen(s));
    const uint32_t p = buf(r, n + 1);
    r.mem.write_bytes(p, s, n + 1);
    return p;
}

static uint32_t wide_text(Rig& r, const char16_t* s) {
    uint32_t n = 0;
    while (s[n]) ++n;
    const uint32_t p = buf(r, 2 * (n + 1));
    for (uint32_t i = 0; i <= n; ++i) r.mem.w(p + 2 * i, s[i], 2);
    return p;
}

// Queues a worker body the way CreateThread does. Its start address is a host thunk that runs `fn` on the worker's own TEB.
static void add_worker(Rig& r, uint32_t handle, std::function<uint32_t(Cpu&)> fn) {
    r.guest.thread_ids[handle] = 0x2100u + (handle & 0xffu);
    const uint32_t start = r.table.add(Thunk{"kernel32.dll", "worker", Conv::Stdcall, 1u, std::move(fn)});
    r.guest.pending_threads.push_back({handle, start, 0u});
}

static void check_registration(Rig& r) {
    struct Expect { const char* dll; const char* name; unsigned argc; };
    static const Expect expect[] = {
        {"kernel32.dll", "CreateIoCompletionPort", 4}, {"kernel32.dll", "PostQueuedCompletionStatus", 4},
        {"kernel32.dll", "GetQueuedCompletionStatus", 5}, {"user32.dll", "GetProcessWindowStation", 0},
        {"user32.dll", "OpenWindowStationA", 3}, {"user32.dll", "OpenWindowStationW", 3},
        {"user32.dll", "CreateWindowStationW", 4}, {"user32.dll", "SetProcessWindowStation", 1},
        {"user32.dll", "CloseWindowStation", 1}, {"user32.dll", "GetThreadDesktop", 1},
        {"user32.dll", "OpenInputDesktop", 3}, {"user32.dll", "OpenDesktopA", 4},
        {"user32.dll", "CreateDesktopW", 6}, {"user32.dll", "CloseDesktop", 1},
    };
    for (const auto& e : expect) {
        auto it = r.reg.map.find({std::string(e.dll), Registry::key_sym(e.name)});
        CHECK(it != r.reg.map.end() && it->second.argc == e.argc);
    }
    // A second registration changes nothing, and the wave6 registration that follows keeps these names.
    const size_t before = r.reg.map.size();
    register_iocp_desktop_routes(r.guest);
    register_wave6_routes(r.guest);
    CHECK(r.reg.map.size() == before);
    CHECK(invoke(r, kUser, "GetProcessWindowStation", {}).ret == 0x55000001u);
}

static void check_completion_ports(Rig& r) {
    const uint32_t file = r.guest.add_file_handle(1u);  // a guest file handle; the host file is never closed by this test
    const Outcome p1 = invoke(r, kKernel, "CreateIoCompletionPort", {kInvalid, 0u, 7u, 0u});
    CHECK(p1.ret == 0x54000001u && p1.err == 0u);
    const Outcome p2 = invoke(r, kKernel, "CreateIoCompletionPort", {kInvalid, 0u, 0u, 0u});
    CHECK(p2.ret == 0x54000002u && p2.err == 0u);
    CHECK(invoke(r, kKernel, "CreateIoCompletionPort", {kInvalid, p1.ret, 0u, 0u}).err == kErrInvalidParameter);
    const Outcome assoc = invoke(r, kKernel, "CreateIoCompletionPort", {file, p1.ret, 9u, 0u});
    CHECK(assoc.ret == p1.ret && assoc.err == 0u);
    CHECK(invoke(r, kKernel, "CreateIoCompletionPort", {0x1234u, p1.ret, 9u, 0u}).err == kErrInvalidHandle);
    CHECK(invoke(r, kKernel, "CreateIoCompletionPort", {file, 0x1234u, 9u, 0u}).err == kErrInvalidHandle);
    const Outcome with_file = invoke(r, kKernel, "CreateIoCompletionPort", {file, 0u, 5u, 0u});
    CHECK(with_file.ret != 0u && with_file.err == 0u);
    CHECK(invoke(r, kKernel, "CreateIoCompletionPort", {0x1234u, 0u, 5u, 0u}).err == kErrInvalidHandle);

    // FIFO order, then the empty queue: WAIT_TIMEOUT with a NULL lpOverlapped.
    const uint32_t port = p1.ret;
    const uint32_t out_bytes = buf(r, 4), out_key = buf(r, 4), out_ov = buf(r, 4);
    CHECK(invoke(r, kKernel, "PostQueuedCompletionStatus", {port, 1u, 2u, 3u}).ret == 1u);
    CHECK(invoke(r, kKernel, "PostQueuedCompletionStatus", {port, 4u, 5u, 6u}).ret == 1u);
    CHECK(invoke(r, kKernel, "PostQueuedCompletionStatus", {port, 7u, 8u, 9u}).ret == 1u);
    const uint32_t expect_packets[3][3] = {{1u, 2u, 3u}, {4u, 5u, 6u}, {7u, 8u, 9u}};
    for (const auto& p : expect_packets) {
        const Outcome got = invoke(r, kKernel, "GetQueuedCompletionStatus", {port, out_bytes, out_key, out_ov, 0u});
        CHECK(got.ret == 1u && got.err == 0u);
        CHECK(r.mem.r32(out_bytes) == p[0] && r.mem.r32(out_key) == p[1] && r.mem.r32(out_ov) == p[2]);
    }
    r.mem.w32(out_ov, 0xabcdu);
    const Outcome empty = invoke(r, kKernel, "GetQueuedCompletionStatus", {port, out_bytes, out_key, out_ov, 0u});
    CHECK(empty.ret == 0u && empty.err == kWaitTimeout && r.mem.r32(out_ov) == 0u);
    CHECK(invoke(r, kKernel, "GetQueuedCompletionStatus", {port, out_bytes, out_key, out_ov, 1u}).err == kWaitTimeout);

    // Bad pointers and handles. An unwritable lpOverlapped is ERROR_NOACCESS and a NULL one is ERROR_INVALID_PARAMETER.
    CHECK(invoke(r, kKernel, "GetQueuedCompletionStatus", {port, 0u, out_key, out_ov, 0u}).err == kErrInvalidParameter);
    CHECK(invoke(r, kKernel, "GetQueuedCompletionStatus", {port, out_bytes, out_key, 0u, 0u}).err == kErrInvalidParameter);
    CHECK(invoke(r, kKernel, "GetQueuedCompletionStatus", {port, kUnmapped, out_key, out_ov, 0u}).err == kErrNoAccess);
    CHECK(invoke(r, kKernel, "GetQueuedCompletionStatus", {port, out_bytes, out_key, kWrapped, 0u}).err == kErrNoAccess);
    CHECK(invoke(r, kKernel, "GetQueuedCompletionStatus", {port, out_bytes, out_key, kReadOnly, 0u}).err == kErrNoAccess);
    r.mem.w32(out_ov, 0xabcdu);
    const Outcome no_port = invoke(r, kKernel, "GetQueuedCompletionStatus", {0x1234u, out_bytes, out_key, out_ov, 0u});
    CHECK(no_port.ret == 0u && no_port.err == kErrInvalidHandle && r.mem.r32(out_ov) == 0u);
    CHECK(invoke(r, kKernel, "PostQueuedCompletionStatus", {0x1234u, 1u, 2u, 3u}).err == kErrInvalidHandle);

    // CloseHandle closes a port, and a closed port is no longer a valid handle.
    CHECK(invoke(r, kKernel, "CloseHandle", {p2.ret}).ret == 1u);
    CHECK(invoke(r, kKernel, "GetQueuedCompletionStatus", {p2.ret, out_bytes, out_key, out_ov, 0u}).err == kErrInvalidHandle);
}

static void check_queue_cap(Rig& r) {
    const uint32_t port = invoke(r, kKernel, "CreateIoCompletionPort", {kInvalid, 0u, 0u, 0u}).ret;
    for (uint32_t i = 0; i < 4096u; ++i) CHECK(invoke(r, kKernel, "PostQueuedCompletionStatus", {port, i, 0u, 0u}).err == 0u);
    const Outcome full = invoke(r, kKernel, "PostQueuedCompletionStatus", {port, 0u, 0u, 0u});
    CHECK(full.ret == 0u && full.err == kErrNotEnoughMemory);
}

static void check_port_cap() {
    Rig r;
    for (uint32_t i = 1; i <= 256u; ++i) {
        const Outcome p = invoke(r, kKernel, "CreateIoCompletionPort", {kInvalid, 0u, 0u, 0u});
        CHECK(p.ret == 0x54000000u + i && p.err == 0u);
    }
    const Outcome full = invoke(r, kKernel, "CreateIoCompletionPort", {kInvalid, 0u, 0u, 0u});
    CHECK(full.ret == 0u && full.err == kErrNotEnoughMemory);
    CHECK(invoke(r, kKernel, "CloseHandle", {0x54000001u}).ret == 1u);
    CHECK(invoke(r, kKernel, "CreateIoCompletionPort", {kInvalid, 0u, 0u, 0u}).ret == 0x54000101u);
}

// Worker bodies. A body that posts or closes runs inside the main thread's wait on an empty queue, as CreateThread's body does.
static void check_worker_bodies(Rig& r) {
    const uint32_t port = invoke(r, kKernel, "CreateIoCompletionPort", {kInvalid, 0u, 0u, 0u}).ret;
    const uint32_t out_bytes = buf(r, 4), out_key = buf(r, 4), out_ov = buf(r, 4);

    // A worker posts to the port while the main thread waits on it: the main thread runs the body and takes the packet.
    add_worker(r, 0x60000001u, [&r, port](Cpu& c) -> uint32_t {
        set_args(c, {port, 7u, 9u, 11u});
        return iocp_desktop::post_queued_completion_status(r.guest, c);
    });
    const Outcome woke = invoke(r, kKernel, "GetQueuedCompletionStatus", {port, out_bytes, out_key, out_ov, kInfinite});
    CHECK(woke.ret == 1u && woke.err == 0u);
    CHECK(r.mem.r32(out_bytes) == 7u && r.mem.r32(out_key) == 9u && r.mem.r32(out_ov) == 11u);

    // A worker closes the port while the main thread waits on it: the wait reports an invalid handle.
    add_worker(r, 0x60000002u, [&r, port](Cpu& c) -> uint32_t {
        set_args(c, {port});
        return r.reg.map.at({std::string(kKernel), Registry::key_sym("CloseHandle")}).fn(c);
    });
    const Outcome closed = invoke(r, kKernel, "GetQueuedCompletionStatus", {port, out_bytes, out_key, out_ov, 0u});
    CHECK(closed.ret == 0u && closed.err == kErrInvalidHandle && r.mem.r32(out_ov) == 0u);

    // A worker body parks on an INFINITE wait it cannot satisfy.
    const uint32_t parked_port = invoke(r, kKernel, "CreateIoCompletionPort", {kInvalid, 0u, 0u, 0u}).ret;
    r.guest.in_thread_body = true;
    bool parked = false;
    try {
        invoke(r, kKernel, "GetQueuedCompletionStatus", {parked_port, out_bytes, out_key, out_ov, kInfinite});
    } catch (const Guest::ThreadPark&) {
        parked = true;
    }
    CHECK(parked);

    // A finite wait in a worker body parks after kMaxWorkerIdleWaits timed-out waits, not before.
    bool parked_timed = false;
    try {
        for (uint32_t i = 0; i < Guest::kMaxWorkerIdleWaits; ++i) {
            CHECK(invoke(r, kKernel, "GetQueuedCompletionStatus", {parked_port, out_bytes, out_key, out_ov, 1u}).err == kWaitTimeout);
        }
    } catch (const Guest::ThreadPark&) {
        parked_timed = true;
    }
    CHECK(parked_timed);
    r.guest.in_thread_body = false;
}

static void check_window_stations(Rig& r) {
    const Outcome current = invoke(r, kUser, "GetProcessWindowStation", {});
    CHECK(current.ret == 0x55000001u && current.err == 0u);
    const uint32_t narrow = text(r, "WinSta0"), wide = wide_text(r, u"WinSta0");
    const Outcome a = invoke(r, kUser, "OpenWindowStationA", {narrow, 0u, 0u});
    CHECK(a.ret == 0x55000002u && a.err == 0u);
    const Outcome w = invoke(r, kUser, "OpenWindowStationW", {wide, 0u, 0u});
    CHECK(w.ret == 0x55000003u && w.err == 0u);
    const Outcome c = invoke(r, kUser, "CreateWindowStationW", {wide, 0u, 0u, 0u});
    CHECK(c.ret == 0x55000004u && c.err == 0u);

    // Names: NULL and empty are ERROR_INVALID_PARAMETER, unreadable is ERROR_NOACCESS, and 261 characters is too long.
    CHECK(invoke(r, kUser, "OpenWindowStationA", {0u, 0u, 0u}).err == kErrInvalidParameter);
    CHECK(invoke(r, kUser, "OpenWindowStationA", {text(r, ""), 0u, 0u}).err == kErrInvalidParameter);
    CHECK(invoke(r, kUser, "OpenWindowStationA", {kUnmapped, 0u, 0u}).err == kErrNoAccess);
    CHECK(invoke(r, kUser, "CreateWindowStationW", {wide_text(r, u""), 0u, 0u, 0u}).err == kErrInvalidParameter);
    CHECK(invoke(r, kUser, "OpenWindowStationA", {text(r, std::string(260, 'a').c_str()), 0u, 0u}).err == 0u);
    CHECK(invoke(r, kUser, "OpenWindowStationA", {text(r, std::string(261, 'a').c_str()), 0u, 0u}).err == kErrInvalidParameter);

    // The process station moves only to an open station, and the current one cannot be closed.
    CHECK(invoke(r, kUser, "SetProcessWindowStation", {a.ret}).ret == 1u);
    CHECK(invoke(r, kUser, "GetProcessWindowStation", {}).ret == a.ret);
    CHECK(invoke(r, kUser, "SetProcessWindowStation", {0x1234u}).err == kErrInvalidHandle);
    CHECK(invoke(r, kUser, "CloseWindowStation", {a.ret}).err == kErrBusy);
    CHECK(invoke(r, kUser, "CloseWindowStation", {0x55000001u}).ret == 1u);
    CHECK(invoke(r, kUser, "CloseWindowStation", {0x55000001u}).err == kErrInvalidHandle);
    CHECK(invoke(r, kUser, "CloseWindowStation", {0u}).err == kErrInvalidHandle);
    CHECK(invoke(r, kUser, "SetProcessWindowStation", {0x55000001u}).err == kErrInvalidHandle);
}

static void check_desktops(Rig& r) {
    // The thread desktop is Default for every thread this host knows: the running thread, the main thread and a created one.
    CHECK(invoke(r, kUser, "GetThreadDesktop", {0u}).err == kErrInvalidParameter);
    r.mem.w32(r.cpu.fs_base + 0x24u, 0x1234u);
    const Outcome running = invoke(r, kUser, "GetThreadDesktop", {0x1234u});
    CHECK(running.ret == 0x56000001u && running.err == 0u);
    r.mem.w32(TEB_ADDR + 0x24u, 0x4321u);
    CHECK(invoke(r, kUser, "GetThreadDesktop", {0x4321u}).ret == 0x56000001u);
    r.guest.thread_ids[0x60000005u] = 0x2222u;
    CHECK(invoke(r, kUser, "GetThreadDesktop", {0x2222u}).ret == 0x56000001u);
    CHECK(invoke(r, kUser, "GetThreadDesktop", {0x9999u}).err == kErrInvalidParameter);

    const Outcome input = invoke(r, kUser, "OpenInputDesktop", {0u, 0u, 0u});
    CHECK(input.ret == 0x56000002u && input.err == 0u);
    const Outcome da = invoke(r, kUser, "OpenDesktopA", {text(r, "Default"), 0u, 0u, 0u});
    CHECK(da.ret == 0x56000003u && da.err == 0u);
    const Outcome dw = invoke(r, kUser, "CreateDesktopW", {wide_text(r, u"Work"), 0u, 0u, 0u, 0u, 0u});
    CHECK(dw.ret == 0x56000004u && dw.err == 0u);
    CHECK(invoke(r, kUser, "OpenDesktopA", {0u, 0u, 0u, 0u}).err == kErrInvalidParameter);
    CHECK(invoke(r, kUser, "CreateDesktopW", {kUnmapped, 0u, 0u, 0u, 0u, 0u}).err == kErrNoAccess);

    // The default desktop is the thread desktop and stays open. Other desktops close once.
    CHECK(invoke(r, kUser, "CloseDesktop", {0x56000001u}).err == kErrBusy);
    CHECK(invoke(r, kUser, "CloseDesktop", {input.ret}).ret == 1u);
    CHECK(invoke(r, kUser, "CloseDesktop", {input.ret}).err == kErrInvalidHandle);
    CHECK(invoke(r, kUser, "CloseDesktop", {0x1234u}).err == kErrInvalidHandle);
}

static void check_window_caps() {
    Rig r;
    const uint32_t name = text(r, "WinSta0");
    for (uint32_t i = 1; i < 256u; ++i) CHECK(invoke(r, kUser, "OpenWindowStationA", {name, 0u, 0u}).err == 0u);
    const Outcome full = invoke(r, kUser, "OpenWindowStationA", {name, 0u, 0u});
    CHECK(full.ret == 0u && full.err == kErrNotEnoughMemory);
    CHECK(invoke(r, kUser, "CloseWindowStation", {0x55000002u}).ret == 1u);
    CHECK(invoke(r, kUser, "OpenWindowStationA", {name, 0u, 0u}).ret == 0x55000101u);

    const uint32_t desk = text(r, "Default");
    for (uint32_t i = 1; i < 256u; ++i) CHECK(invoke(r, kUser, "OpenDesktopA", {desk, 0u, 0u, 0u}).err == 0u);
    const Outcome desk_full = invoke(r, kUser, "OpenInputDesktop", {0u, 0u, 0u});
    CHECK(desk_full.ret == 0u && desk_full.err == kErrNotEnoughMemory);
    CHECK(invoke(r, kUser, "CloseDesktop", {0x56000002u}).ret == 1u);
    CHECK(invoke(r, kUser, "OpenInputDesktop", {0u, 0u, 0u}).ret == 0x56000101u);
}

// The main thread cannot satisfy an INFINITE wait on an empty port, so the wait faults instead of reporting WAIT_TIMEOUT.
static void check_main_infinite_wait(Rig& r) {
    const uint32_t port = invoke(r, kKernel, "CreateIoCompletionPort", {kInvalid, 0u, 0u, 0u}).ret;
    const uint32_t out_bytes = buf(r, 4), out_key = buf(r, 4), out_ov = buf(r, 4);
    bool faulted = false;
    try {
        invoke(r, kKernel, "GetQueuedCompletionStatus", {port, out_bytes, out_key, out_ov, kInfinite});
    } catch (const Fault& f) {
        faulted = f.kind == FaultKind::Unsupported;
    }
    CHECK(faulted);
}

int main() {
    {
        Rig r;
        check_registration(r);
        check_completion_ports(r);
        check_queue_cap(r);
        check_worker_bodies(r);
        check_main_infinite_wait(r);
        check_window_stations(r);
        check_desktops(r);
    }
    check_port_cap();
    check_window_caps();
    std::printf("x86-iocp-desktop: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
