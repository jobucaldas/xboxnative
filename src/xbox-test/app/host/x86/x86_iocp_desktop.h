// SPDX-License-Identifier: GPL-3.0-or-later
// I/O completion ports, window stations and desktops (issue #590). Each object is a tracked handle with no backend behind it.
//
// Completion ports (kernel32): a port is a FIFO of packets queued by PostQueuedCompletionStatus. GetQueuedCompletionStatus
// takes the oldest packet. When the queue is empty, the main thread first runs the pending worker bodies once, so a worker that
// posts to the port can wake it. A finite wait then gets WAIT_TIMEOUT, and a worker body counts it toward its idle streak. An
// INFINITE wait on an empty queue is never satisfied: a worker body parks on its first such wait, as WaitForSingleObject does, and
// the main thread gets an Unsupported fault. CreateIoCompletionPort records the completion key of each file it associates, but no file operation
// posts a packet, so a recorded key is never delivered. At most 256 ports are open, and each port queues 4096 packets.
//
// Window stations and desktops (user32): handles are tracked, not resolved. A name must be a NUL-terminated string of 1 to 260
// characters, and that is the only check. Each open or create returns a new handle, and no name is looked up. The process window
// station starts as WinSta0 and the thread desktop as Default. The current process station and the default desktop cannot be
// closed (ERROR_BUSY). At most 256 handles of each kind are open, the defaults included.
//
// Every argument range is checked before it is read or written. A range that ends past 4 GiB is refused.
#pragma once
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include "x86_guest.h"

namespace x86 {
namespace iocp_desktop {

// Win32 error codes (winerror.h) and wait results (winbase.h).
constexpr uint32_t kErrInvalidHandle = 6u, kErrNotEnoughMemory = 8u, kErrInvalidParameter = 87u;
constexpr uint32_t kErrBusy = 170u, kErrNoAccess = 998u, kWaitTimeout = 258u, kErrAbandonedWait0 = 735u;
constexpr uint32_t kInvalidHandleValue = 0xFFFFFFFFu, kInfinite = 0xFFFFFFFFu;

// Handle values. Each kind has its own base, and the n-th object of a kind is base + n. The defaults are the first of their kind.
constexpr uint32_t kPortBase = 0x54000000u, kStationBase = 0x55000000u, kDesktopBase = 0x56000000u;
constexpr uint32_t kDefaultStation = kStationBase + 1u, kDefaultDesktop = kDesktopBase + 1u;
constexpr size_t kMaxPorts = 256, kMaxWindowHandles = 256;  // live handles of each kind
constexpr size_t kMaxQueuedPackets = 4096;                  // packets queued on one port
constexpr uint64_t kMaxNameChars = 260u;

// Sets the Win32 error and returns `value`.
inline uint32_t fail(Guest& g, uint32_t error, uint32_t value = 0u) {
    g.set_last_error(error);
    return value;
}

// Binds `name` in dll unless it is already bound. A bound name is left as it is.
inline void bind_route(Guest& g, Conv conv, const char* dll, const char* name, unsigned argc, std::function<uint32_t(Cpu&)> fn) {
    if (g.reg.map.count({std::string(dll), Registry::key_sym(name)})) return;
    g.reg.add(dll, name, conv, argc, std::move(fn));
}

// A dword at p is writable. A NULL or wrapped range is not.
inline bool writable_dword(const Memory& mem, uint32_t p) {
    return p != 0u && uint64_t(p) + 4u <= 0x100000000ull && mem.range_accessible(p, 4u, PROT_W);
}

// A NUL-terminated name of 1 to kMaxNameChars characters, narrow or wide. Returns 0 when the name is valid,
// ERROR_INVALID_PARAMETER for a NULL, empty or too long name, and ERROR_NOACCESS for a character that cannot be read.
inline uint32_t check_name(Memory& mem, uint32_t p, bool wide) {
    if (p == 0u) return kErrInvalidParameter;
    const uint64_t unit = wide ? 2u : 1u;
    for (uint64_t i = 0; i <= kMaxNameChars; ++i) {
        const uint64_t at = uint64_t(p) + i * unit;
        if (at + unit > 0x100000000ull || !mem.range_accessible(uint32_t(at), uint32_t(unit), PROT_R)) return kErrNoAccess;
        if (mem.r(uint32_t(at), uint32_t(unit)) == 0u) return i == 0u ? kErrInvalidParameter : 0u;
    }
    return kErrInvalidParameter;
}

// Whether tid names a thread this host knows: the running thread, the main thread, or a thread this surface created.
// A thread that has exited stays known, as its handle does.
inline bool known_thread(Guest& g, Cpu& c, uint32_t tid) {
    if ((c.fs_base && tid == c.mem.r32(c.fs_base + 0x24u)) || tid == g.mem.r32(TEB_ADDR + 0x24u)) return true;
    for (const auto& t : g.thread_ids) {
        if (t.second == tid) return true;
    }
    return false;
}

// The window stations and desktops that are open, and the process station. Shared by the routes of one registration.
struct WindowObjects {
    std::set<uint32_t> stations{kDefaultStation};
    std::set<uint32_t> desktops{kDefaultDesktop};
    uint32_t process_station = kDefaultStation;
    uint32_t station_serial = 1u, desktop_serial = 1u;  // the defaults hold serial 1
};

// A new handle of one kind, base + ++serial. ERROR_NOT_ENOUGH_MEMORY once kMaxWindowHandles handles of the kind are open.
inline uint32_t open_handle(Guest& g, std::set<uint32_t>& live, uint32_t base, uint32_t& serial) {
    if (live.size() >= kMaxWindowHandles) return fail(g, kErrNotEnoughMemory);
    const uint32_t handle = base + ++serial;
    live.insert(handle);
    return fail(g, 0u, handle);
}

// CreateIoCompletionPort(FileHandle, ExistingCompletionPort, CompletionKey, NumberOfConcurrentThreads). A NULL existing port
// creates a port, which also takes FileHandle when it is not INVALID_HANDLE_VALUE. A non-NULL existing port takes only the file.
inline uint32_t create_io_completion_port(Guest& g, Cpu& c) {
    const uint32_t file = c.arg(0), existing = c.arg(1), key = c.arg(2);
    if (existing != 0u) {
        if (file == kInvalidHandleValue) return fail(g, kErrInvalidParameter);
        auto port = g.iocp_ports.find(existing);
        if (port == g.iocp_ports.end() || !g.file_handles.count(file)) return fail(g, kErrInvalidHandle);
        port->second.file_keys[file] = key;
        return fail(g, 0u, existing);
    }
    const bool has_file = file != kInvalidHandleValue;
    if (has_file && !g.file_handles.count(file)) return fail(g, kErrInvalidHandle);
    if (g.iocp_ports.size() >= kMaxPorts) return fail(g, kErrNotEnoughMemory);
    const uint32_t handle = kPortBase + ++g.iocp_serial;
    auto& port = g.iocp_ports[handle];
    if (has_file) port.file_keys[file] = key;
    return fail(g, 0u, handle);
}

// PostQueuedCompletionStatus(CompletionPort, dwNumberOfBytesTransferred, dwCompletionKey, lpOverlapped).
inline uint32_t post_queued_completion_status(Guest& g, Cpu& c) {
    auto port = g.iocp_ports.find(c.arg(0));
    if (port == g.iocp_ports.end()) return fail(g, kErrInvalidHandle);
    if (port->second.queue.size() >= kMaxQueuedPackets) return fail(g, kErrNotEnoughMemory);
    port->second.queue.push_back(Guest::IocpPacket{c.arg(1), c.arg(2), c.arg(3)});
    g.wake_parked_waiters();  // a worker parked in GetQueuedCompletionStatus may dequeue it
    return fail(g, 0u, 1u);
}

// GetQueuedCompletionStatus(CompletionPort, lpNumberOfBytesTransferred, lpCompletionKey, lpOverlapped, dwMilliseconds).
// The oldest packet is returned. An empty queue gives WAIT_TIMEOUT with *lpOverlapped set to NULL, and a finite wait counts
// toward a worker body's idle streak. An INFINITE wait on an empty queue (or repeated timed waits) parks a worker body on its
// first call: resumably when allowed, until a packet is posted, the port is closed (FALSE, ERROR_ABANDONED_WAIT_0) or its
// timeout passes; otherwise the body is abandoned. On the main thread an INFINITE wait pumps the parked workers, which may
// post or close the port, and throws an Unsupported fault when nothing can.
inline uint32_t get_queued_completion_status(Guest& g, Cpu& c) {
    const uint32_t port = c.arg(0), bytes_at = c.arg(1), key_at = c.arg(2), overlapped_at = c.arg(3), timeout = c.arg(4);
    if (!bytes_at || !key_at || !overlapped_at) return fail(g, kErrInvalidParameter);
    auto outputs_writable = [&g, bytes_at, key_at, overlapped_at]() {
        return writable_dword(g.mem, bytes_at) && writable_dword(g.mem, key_at) && writable_dword(g.mem, overlapped_at);
    };
    if (!outputs_writable()) return fail(g, kErrNoAccess);
    if (auto t = g.take_resume_token(c, Guest::WaitKind::Iocp)) {  // a resumed worker whose wait ended without a packet
        g.mem.w32(overlapped_at, 0u);
        return t->abandoned ? fail(g, kErrAbandonedWait0) : fail(g, kWaitTimeout, 0u);
    }
    // A port that is not open gives NULL through lpOverlapped, the same as an empty queue does.
    auto closed = [&g, overlapped_at]() -> uint32_t {
        g.mem.w32(overlapped_at, 0u);
        return fail(g, kErrInvalidHandle);
    };
    auto it = g.iocp_ports.find(port);
    if (it == g.iocp_ports.end()) return closed();
    if (!g.in_thread_body && it->second.queue.empty()) {
        // A pending worker body may post to this port, so it runs once before an empty queue is reported.
        g.run_pending_threads(c);
        // A worker body may have changed the mapping, so the output pointers are checked again before any write.
        if (!outputs_writable()) return fail(g, kErrNoAccess);
        it = g.iocp_ports.find(port);  // a worker body may have closed the port
        if (it == g.iocp_ports.end()) return closed();
    }
    auto& queue = it->second.queue;
    if (!queue.empty()) {
        const Guest::IocpPacket packet = queue.front();
        queue.pop_front();
        g.mem.w32(bytes_at, packet.bytes);
        g.mem.w32(key_at, packet.key);
        g.mem.w32(overlapped_at, packet.overlapped);
        if (g.in_thread_body) g.wait_acquired(0u);
        return fail(g, 0u, 1u);
    }
    g.mem.w32(overlapped_at, 0u);
    c.wait_heartbeat(timeout);
    Guest::WaitDescriptor park; park.kind = Guest::WaitKind::Iocp; park.key = port;
    if (timeout == kInfinite) {
        if (g.in_thread_body && g.resumable_park_allowed(c)) g.park_resumable("GetQueuedCompletionStatus", park, Guest::kInfiniteParkNote);
        if (!g.in_thread_body && g.main_pump_wait(c, [&g, port] {
                auto p = g.iocp_ports.find(port);
                return p == g.iocp_ports.end() || !p->second.queue.empty(); })) {
            if (!g.iocp_ports.count(port)) return fail(g, kErrAbandonedWait0);  // closed while the main thread waited
            return get_queued_completion_status(g, c);                          // a packet is queued now
        }
        g.park_unsatisfiable_worker("GetQueuedCompletionStatus");  // a worker body that cannot park resumably never returns
        throw Fault(FaultKind::Unsupported, c.eip, c.eip,
                    "GetQueuedCompletionStatus: empty infinite wait on handle " + std::to_string(port));
    }
    if (timeout != 0u && !g.in_thread_body) std::this_thread::sleep_for(std::chrono::milliseconds(timeout));
    g.wait_timed_out(timeout, "GetQueuedCompletionStatus", &c, std::move(park));
    return fail(g, kWaitTimeout, 0u);
}

// GetProcessWindowStation(): the window station the process is assigned.
inline uint32_t get_process_window_station(Guest& g, WindowObjects& w) {
    return fail(g, 0u, w.process_station);
}

// SetProcessWindowStation(hWinSta): only an open station can be assigned.
inline uint32_t set_process_window_station(Guest& g, WindowObjects& w, uint32_t station) {
    if (!w.stations.count(station)) return fail(g, kErrInvalidHandle);
    w.process_station = station;
    return fail(g, 0u, 1u);
}

// OpenWindowStationA and OpenWindowStationW(lpszWinSta, fInherit, dwDesiredAccess), and CreateWindowStationW(lpwinsta, dwFlags,
// dwDesiredAccess, lpsa). The name is checked and a new handle is returned.
inline uint32_t open_window_station(Guest& g, WindowObjects& w, uint32_t name, bool wide) {
    const uint32_t bad = check_name(g.mem, name, wide);
    if (bad) return fail(g, bad);
    return open_handle(g, w.stations, kStationBase, w.station_serial);
}

// CloseWindowStation(hWinSta). The process station stays open while it is assigned (ERROR_BUSY).
inline uint32_t close_window_station(Guest& g, WindowObjects& w, uint32_t station) {
    if (!w.stations.count(station)) return fail(g, kErrInvalidHandle);
    if (station == w.process_station) return fail(g, kErrBusy);
    w.stations.erase(station);
    return fail(g, 0u, 1u);
}

// GetThreadDesktop(dwThreadId). Every thread this host knows runs on the default desktop. Thread 0 is no thread. An unknown
// thread id fails with ERROR_INVALID_PARAMETER, a choice of this model: per-thread desktop assignment is not tracked.
inline uint32_t get_thread_desktop(Guest& g, Cpu& c, uint32_t tid) {
    if (tid == 0u || !known_thread(g, c, tid)) return fail(g, kErrInvalidParameter);
    return fail(g, 0u, kDefaultDesktop);
}

// OpenInputDesktop(dwFlags, fInherit, dwDesiredAccess). The input desktop is a new handle, as the other opens are.
inline uint32_t open_input_desktop(Guest& g, WindowObjects& w) {
    return open_handle(g, w.desktops, kDesktopBase, w.desktop_serial);
}

// OpenDesktopA(lpszDesktop, dwFlags, fInherit, dwDesiredAccess) and CreateDesktopW(lpszDesktop, lpszDevice, pDevmode, dwFlags,
// dwDesiredAccess, lpsa). The name is checked and a new handle is returned.
inline uint32_t open_desktop(Guest& g, WindowObjects& w, uint32_t name, bool wide) {
    const uint32_t bad = check_name(g.mem, name, wide);
    if (bad) return fail(g, bad);
    return open_handle(g, w.desktops, kDesktopBase, w.desktop_serial);
}

// CloseDesktop(hDesktop). The default desktop is the thread desktop and cannot be closed (ERROR_BUSY).
inline uint32_t close_desktop(Guest& g, WindowObjects& w, uint32_t desktop) {
    if (!w.desktops.count(desktop)) return fail(g, kErrInvalidHandle);
    if (desktop == kDefaultDesktop) return fail(g, kErrBusy);
    w.desktops.erase(desktop);
    return fail(g, 0u, 1u);
}

}  // namespace iocp_desktop

// Binds the completion port routes of kernel32.dll and the window station and desktop routes of user32.dll. Names that are
// already bound are skipped, so a second call changes nothing. Registering this set before the wave6 and wave12 route sets keeps
// it in charge of these names.
inline void register_iocp_desktop_routes(Guest& g) {
    auto w = std::make_shared<iocp_desktop::WindowObjects>();

    // kernel32.dll (3)
    iocp_desktop::bind_route(g, Conv::Stdcall, "kernel32.dll", "CreateIoCompletionPort", 4u,
        [&g](Cpu& c) -> uint32_t { return iocp_desktop::create_io_completion_port(g, c); });
    iocp_desktop::bind_route(g, Conv::Stdcall, "kernel32.dll", "PostQueuedCompletionStatus", 4u,
        [&g](Cpu& c) -> uint32_t { return iocp_desktop::post_queued_completion_status(g, c); });
    iocp_desktop::bind_route(g, Conv::Stdcall, "kernel32.dll", "GetQueuedCompletionStatus", 5u,
        [&g](Cpu& c) -> uint32_t { return iocp_desktop::get_queued_completion_status(g, c); });

    // user32.dll (11)
    iocp_desktop::bind_route(g, Conv::Stdcall, "user32.dll", "GetProcessWindowStation", 0u,
        [&g, w](Cpu&) -> uint32_t { return iocp_desktop::get_process_window_station(g, *w); });
    iocp_desktop::bind_route(g, Conv::Stdcall, "user32.dll", "OpenWindowStationA", 3u,
        [&g, w](Cpu& c) -> uint32_t { return iocp_desktop::open_window_station(g, *w, c.arg(0), false); });
    iocp_desktop::bind_route(g, Conv::Stdcall, "user32.dll", "OpenWindowStationW", 3u,
        [&g, w](Cpu& c) -> uint32_t { return iocp_desktop::open_window_station(g, *w, c.arg(0), true); });
    iocp_desktop::bind_route(g, Conv::Stdcall, "user32.dll", "CreateWindowStationW", 4u,
        [&g, w](Cpu& c) -> uint32_t { return iocp_desktop::open_window_station(g, *w, c.arg(0), true); });
    iocp_desktop::bind_route(g, Conv::Stdcall, "user32.dll", "SetProcessWindowStation", 1u,
        [&g, w](Cpu& c) -> uint32_t { return iocp_desktop::set_process_window_station(g, *w, c.arg(0)); });
    iocp_desktop::bind_route(g, Conv::Stdcall, "user32.dll", "CloseWindowStation", 1u,
        [&g, w](Cpu& c) -> uint32_t { return iocp_desktop::close_window_station(g, *w, c.arg(0)); });
    iocp_desktop::bind_route(g, Conv::Stdcall, "user32.dll", "GetThreadDesktop", 1u,
        [&g](Cpu& c) -> uint32_t { return iocp_desktop::get_thread_desktop(g, c, c.arg(0)); });
    iocp_desktop::bind_route(g, Conv::Stdcall, "user32.dll", "OpenInputDesktop", 3u,
        [&g, w](Cpu&) -> uint32_t { return iocp_desktop::open_input_desktop(g, *w); });
    iocp_desktop::bind_route(g, Conv::Stdcall, "user32.dll", "OpenDesktopA", 4u,
        [&g, w](Cpu& c) -> uint32_t { return iocp_desktop::open_desktop(g, *w, c.arg(0), false); });
    iocp_desktop::bind_route(g, Conv::Stdcall, "user32.dll", "CreateDesktopW", 6u,
        [&g, w](Cpu& c) -> uint32_t { return iocp_desktop::open_desktop(g, *w, c.arg(0), true); });
    iocp_desktop::bind_route(g, Conv::Stdcall, "user32.dll", "CloseDesktop", 1u,
        [&g, w](Cpu& c) -> uint32_t { return iocp_desktop::close_desktop(g, *w, c.arg(0)); });
}

}  // namespace x86
