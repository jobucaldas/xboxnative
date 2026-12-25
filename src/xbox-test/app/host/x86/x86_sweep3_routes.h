// SPDX-License-Identifier: GPL-3.0-or-later
// Sweep #3 PE32 x86 routes (issue #505): the 25 exports that Guest::register_all() does not bind, across dbghelp,
// iphlpapi, kernel32, ole32, setupapi and ws2_32. register_sweep3_routes() runs after register_all(); the
// coordinator wires the call. Existing routes are wrapped in place so their results are mirrored (SetPriorityClass,
// WSAEventSelect, and closesocket in ws2_32.dll and wsock32.dll). Nothing else is edited.
//
// Honest limits, each also stated at its route:
//  - No symbol source exists. SymFromAddr and SymGetSymFromAddr fail with ERROR_NOT_FOUND for an address in a module.
//  - StackWalk unwinds the EBP chain only, reads guest memory directly and ignores the callback routines.
//  - No adapter source exists. GetAdaptersAddresses and if_nametoindex fail with ERROR_NOT_SUPPORTED after argument checks.
//  - No device interface can exist, because SetupDiEnumDeviceInterfaces never returns one. The SetupDi routes validate and fail.
//  - Logical processors come from the GetSystemInfo mask, one core per bit and no SMT. No cache records are reported.
//  - No waitable timer exists (CreateWaitableTimerA fails), so CancelWaitableTimer always sees an invalid handle.
//  - WSAEnumNetworkEvents polls each socket with a host select. FD_CLOSE is never reported and error codes are always 0.
//  - DYNAMIC_TIME_ZONE_INFORMATION carries the GetTimeZoneInformation data with an empty TimeZoneKeyName.
//  - CoMarshalInterThreadInterfaceInStream returns an IStream object. QueryInterface, AddRef and Release work; the other
//    IStream methods return E_NOTIMPL.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>
#include "x86_guest.h"

namespace x86 {
namespace sweep3 {

// Win32 and Winsock error codes (winerror.h, winsock2.h).
constexpr uint32_t kErrInvalidHandle = 6u, kErrNotEnoughMemory = 8u, kErrInvalidParameter = 87u,
    kErrNotSupported = 50u, kErrCallNotImplemented = 120u, kErrInsufficientBuffer = 122u, kErrModNotFound = 126u,
    kErrInvalidAddress = 487u, kErrNoAccess = 998u, kErrNotFound = 1168u, kErrNoMoreItems = 259u,
    kErrInvalidUserBuffer = 1784u, kWsaEfault = 10014u, kWsaEinval = 10022u, kWsaEopnotsupp = 10045u,
    kWsaEnotsock = 10038u, kWsaEafnosupport = 10047u, kWsaNotInitialised = 10093u;

constexpr uint32_t kSocketError = 0xffffffffu, kWaitFailed = 0xffffffffu, kInvalidHandleValue = 0xffffffffu,
    kCurrentProcess = 0xffffffffu, kTimeZoneInvalid = 0xffffffffu;
constexpr uint32_t kHrInvalidArg = 0x80070057u, kHrNoInterface = 0x80004002u, kHrOutOfMemory = 0x8007000Eu;

// Layouts of the 32-bit SDK structures used below (dbghelp.h, timezoneapi.h, winsock2.h, setupapi.h).
constexpr uint32_t kMachineI386 = 0x14cu, kAddrModeFlat = 3u;
constexpr uint32_t kStackFrameSize = 164u, kFrameOffset = 24u, kPcOffset = 0u, kReturnOffset = 12u, kStackOffset = 36u;
constexpr uint32_t kDynamicTimeZoneSize = 432u, kTimeZoneKeyOffset = 172u;   // TIME_ZONE_INFORMATION is 172 bytes
constexpr uint32_t kSpDeviceInterfaceDataSize = 28u, kSpDevInfoDataSize = 28u;  // cbSize + GUID + DWORD + ULONG_PTR
constexpr uint32_t kLogicalProcessorRecordSize = 24u, kSystemInfoSize = 36u, kNetworkEventsSize = 44u;
constexpr uint32_t kRelationProcessorCore = 0u, kRelationNumaNode = 1u, kRelationProcessorPackage = 3u;
constexpr uint32_t kFdRead = 0x01u, kFdWrite = 0x02u, kFdOob = 0x04u, kFdAccept = 0x08u, kFdConnect = 0x10u;
constexpr uint32_t kNormalPriorityClass = 0x20u;
constexpr uint32_t kTextLimit = 64u;  // longer than any IPv6 text form, including an embedded IPv4 suffix
constexpr uint32_t kFuncTableOffset = 48u, kFrameFieldsEnd = 76u;  // STACKFRAME: FuncTableEntry, Params, Far, Virtual
constexpr uint32_t kHrPointer = 0x80004003u, kHrNotImplemented = 0x80004001u, kStreamSize = 16u;

// A marshaled stream object: its refcount, and the IUnknown it holds one reference to (0 once consumed).
struct Stream {
    uint32_t refs = 1;
    uint32_t held = 0;
};

// Mirrors of state owned by other register functions (see the wrappers at the end of register_sweep3_routes).
struct State {
    std::set<uint32_t> sym_processes;        // process handles accepted by SymInitialize
    uint32_t sym_options = 0;
    uint32_t priority_class = kNormalPriorityClass;  // last successful SetPriorityClass value
    bool select_shadow = false;              // WSAEventSelect is bound and mirrored
    std::map<uint32_t, uint32_t> select_masks;  // socket token -> FD_* mask from WSAEventSelect
    std::map<uint32_t, Stream> streams;      // stream object -> refcount and the IUnknown it holds
    std::map<const ThunkTable*, uint32_t> stream_vtables;  // one IStream-shaped vtable per thunk table
};

enum class Text { ok, too_long, unreadable };

// Guest memory checks. Every guest pointer is checked before use because an unmapped access faults the guest.
inline bool readable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_R);
}
inline bool writable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0 && size != 0 && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_W);
}

// Reads a NUL-terminated text argument of at most `max` bytes.
inline Text read_text(Memory& mem, uint32_t p, uint32_t max, std::string& out) {
    out.clear();
    for (uint32_t i = 0; i <= max; ++i) {
        if (!readable(mem, p + i, 1)) return Text::unreadable;
        const char ch = static_cast<char>(mem.r(p + i, 1));
        if (ch == '\0') return Text::ok;
        if (i == max) break;
        out.push_back(ch);
    }
    return Text::too_long;
}

// Stdcall slots are dwords. Returns the Win32 error for an SDK structure whose cbSize is not `size`, or 0.
inline uint32_t sized_error(Memory& mem, uint32_t p, uint32_t size) {
    if (!p) return kErrInvalidParameter;
    if (!readable(mem, p, 4) || mem.r(p, 4) != size) return kErrInvalidUserBuffer;
    return 0;
}

// Puts the dwords of a call's stack slots back when the call ends, including when the route throws.
struct StackSlots {
    Memory& mem;
    uint32_t esp;
    std::vector<uint32_t> saved;
    ~StackSlots() {
        for (uint32_t i = 0; i < saved.size(); ++i) mem.w32(esp + 4 + 4 * i, saved[i]);
    }
};

// Calls a route registered as dll!name. The route reads its stdcall arguments from the guest stack, so the slots are
// rewritten first. Each dword they cover is restored afterwards, so the caller's frame is intact whatever its arity.
// Empty when the route is not bound.
inline std::optional<uint32_t> call_route(Guest& g, Cpu& c, const char* dll, const char* name,
                                          std::initializer_list<uint32_t> args) {
    auto it = g.reg.map.find({std::string(dll), Registry::key_sym(name)});
    if (it == g.reg.map.end()) return std::nullopt;
    StackSlots slots{c.mem, c.reg[ESP], {}};
    for (uint32_t i = 0; i < args.size(); ++i) slots.saved.push_back(c.mem.r32(slots.esp + 4 + 4 * i));
    uint32_t index = 0;
    for (uint32_t v : args) c.mem.w32(slots.esp + 4 + 4 * index++, v);
    return it->second.fn(c);
}

// Calls slot `index` of the COM vtable of `unk` (QueryInterface 0, AddRef 1, Release 2).
inline bool com_slot(Memory& mem, uint32_t unk, uint32_t index, uint32_t& fn) {
    if (!readable(mem, unk, 4)) return false;
    const uint32_t vtbl = mem.r32(unk);
    if (!readable(mem, vtbl, 4 * (index + 1))) return false;
    fn = mem.r32(vtbl + 4 * index);
    return fn != 0;
}
inline void com_release(Guest& g, Cpu& c, uint32_t unk) {
    uint32_t fn = 0;
    if (com_slot(g.mem, unk, 2, fn)) static_cast<void>(c.call(fn, {unk}));
}

// A process handle is valid for this surface when it is the current process or an OpenProcess result.
inline bool valid_process(const Guest& g, uint32_t h) { return h == kCurrentProcess || g.process_handles.count(h) != 0; }

// SymInitialize must have accepted the process first; otherwise the dbghelp routes fail with ERROR_INVALID_HANDLE.
inline bool sym_ready(Guest& g, State& st, uint32_t process) {
    if (st.sym_processes.count(process)) return true;
    g.set_last_error(kErrInvalidHandle);
    return false;
}

// Finds the module whose image covers addr. Image extents come from the PE headers in guest memory
// (SizeOfImage in the optional header), since the module table keeps only base addresses.
inline bool module_base_for(Guest& g, uint32_t addr, uint32_t& base_out) {
    for (const auto& module : g.modules) {
        const uint32_t base = module.second;
        if (!readable(g.mem, base, 0x40) || g.mem.r(base, 2) != 0x5a4du) continue;  // "MZ"
        const uint32_t nt = base + g.mem.r32(base + 0x3c);
        if (!readable(g.mem, nt, 0x58) || g.mem.r32(nt) != 0x00004550u) continue;  // "PE\0\0"
        const uint64_t size = g.mem.r32(nt + 80);                                  // OptionalHeader.SizeOfImage
        if (addr >= base && uint64_t(addr) < uint64_t(base) + size) {
            base_out = base;
            return true;
        }
    }
    return false;
}

// ---- dbghelp.dll ----

// Symbol lookup has no symbol source: a module address fails with ERROR_NOT_FOUND, anything else with ERROR_MOD_NOT_FOUND.
inline uint32_t sym_lookup_missing(Guest& g, State& st, uint32_t process, uint64_t addr) {
    if (!sym_ready(g, st, process)) return 0;
    uint32_t base = 0;
    if (addr > 0xffffffffull || !module_base_for(g, uint32_t(addr), base)) {
        g.set_last_error(kErrModNotFound);
        return 0;
    }
    g.set_last_error(kErrNotFound);
    return 0;
}

inline void write_address(Memory& mem, uint32_t at, uint32_t offset) {
    mem.w32(at, offset);
    mem.w(at + 4, 0u, 2);
    mem.w32(at + 8, kAddrModeFlat);
}

// Unwinds one level of the EBP chain from the frame's AddrFrame. The read callbacks and the context are unused:
// guest memory is read directly, which is what the default reader does for the current process.
inline uint32_t stack_walk(Guest& g, Cpu& c) {
    const uint32_t machine = c.arg(0), process = c.arg(1), frame = c.arg(3);
    if (machine != kMachineI386) { g.set_last_error(kErrNotSupported); return 0; }
    if (!valid_process(g, process)) { g.set_last_error(kErrInvalidHandle); return 0; }
    if (!readable(g.mem, frame, kStackFrameSize) || !writable(g.mem, frame, kStackFrameSize)) {
        g.set_last_error(kErrInvalidParameter);
        return 0;
    }
    const uint32_t fp = g.mem.r32(frame + kFrameOffset);
    if (!fp) { g.set_last_error(kErrNoMoreItems); return 0; }
    if (!readable(g.mem, fp, 8)) { g.set_last_error(kErrInvalidAddress); return 0; }
    const uint32_t ret = g.mem.r32(fp + 4);
    if (!ret) { g.set_last_error(kErrNoMoreItems); return 0; }
    // Stacks grow down, so a caller frame sits above this one. Anything else ends the chain here.
    const uint32_t caller_fp = g.mem.r32(fp);
    const uint32_t next_fp = caller_fp > fp ? caller_fp : 0u;
    write_address(g.mem, frame + kPcOffset, ret);
    write_address(g.mem, frame + kReturnOffset,
                  readable(g.mem, next_fp, 8) ? g.mem.r32(next_fp + 4) : 0u);
    write_address(g.mem, frame + kFrameOffset, next_fp);
    write_address(g.mem, frame + kStackOffset, fp + 8);
    // FuncTableEntry, Params, Far and Virtual have no PE32 meaning here, so they are cleared on every step.
    for (uint32_t off = kFuncTableOffset; off < kFrameFieldsEnd; off += 4) g.mem.w32(frame + off, 0u);
    return next_fp ? 1u : 0u;  // the last frame (AddrFrame 0) is reported as FALSE
}

// ---- iphlpapi.dll ----

// No adapter source exists, so the table is never built. Arguments are checked first.
inline uint32_t adapters_route(Guest& g, Cpu& c) {
    const uint32_t family = c.arg(0), size_ptr = c.arg(4);
    if (!readable(g.mem, size_ptr, 4)) return kErrInvalidParameter;
    if (family != 0u && family != 2u && family != 23u) return kErrInvalidParameter;  // AF_UNSPEC, AF_INET, AF_INET6
    return kErrNotSupported;
}

inline uint32_t if_nametoindex_route(Guest& g, Cpu& c) {
    std::string name;
    if (read_text(g.mem, c.arg(0), 256, name) != Text::ok) { g.set_last_error(kErrInvalidParameter); return 0; }
    g.set_last_error(kErrNotSupported);  // no adapter names to match
    return 0;
}

// ---- kernel32.dll ----

// Waitable timers are never created (CreateWaitableTimerA fails), so every handle is invalid here.
inline uint32_t cancel_waitable_timer_route(Guest& g) {
    g.set_last_error(kErrInvalidHandle);
    return 0;
}

// Forwards to GetTimeZoneInformation, whose 172-byte prefix is the same structure, and adds the 260-byte tail:
// an empty TimeZoneKeyName and DynamicDaylightTimeDisabled = FALSE.
inline uint32_t dynamic_time_zone_route(Guest& g, Cpu& c) {
    const uint32_t p = c.arg(0);
    if (!p) { g.set_last_error(kErrInvalidParameter); return kTimeZoneInvalid; }
    if (!writable(g.mem, p, kDynamicTimeZoneSize)) { g.set_last_error(kErrNoAccess); return kTimeZoneInvalid; }
    const auto ret = call_route(g, c, "kernel32.dll", "GetTimeZoneInformation", {p});
    if (!ret) { g.set_last_error(kErrCallNotImplemented); return kTimeZoneInvalid; }
    if (*ret == kTimeZoneInvalid) return *ret;
    const std::vector<uint8_t> tail(kDynamicTimeZoneSize - kTimeZoneKeyOffset, 0);
    g.mem.write_bytes(p + kTimeZoneKeyOffset, tail.data(), uint32_t(tail.size()));
    return *ret;
}

// Reports one RelationProcessorCore record per active bit of the GetSystemInfo mask, one NUMA node and one package
// spanning them all. No cache records are reported because the host gives no cache topology.
inline uint32_t logical_processor_route(Guest& g, Cpu& c) {
    const uint32_t buf = c.arg(0), len_ptr = c.arg(1);
    if (!writable(g.mem, len_ptr, 4) || !readable(g.mem, len_ptr, 4)) { g.set_last_error(kErrInvalidParameter); return 0; }
    const uint32_t info = g.heap.alloc(kSystemInfoSize);
    if (!info) { g.set_last_error(kErrNotEnoughMemory); return 0; }
    const auto ok = call_route(g, c, "kernel32.dll", "GetSystemInfo", {info});
    const uint32_t mask = g.mem.r32(info + 16);  // dwActiveProcessorMask
    g.heap.release(info);
    if (!ok) { g.set_last_error(kErrCallNotImplemented); return 0; }
    if (!mask) { g.set_last_error(kErrInvalidParameter); return 0; }

    std::vector<uint32_t> cores;
    for (uint32_t bit = 0; bit < 32; ++bit)
        if (mask & (1u << bit)) cores.push_back(1u << bit);
    const uint32_t records = uint32_t(cores.size()) + 2u;
    const uint32_t bytes = records * kLogicalProcessorRecordSize;
    if (!buf || g.mem.r32(len_ptr) < bytes) {
        g.mem.w32(len_ptr, bytes);
        g.set_last_error(kErrInsufficientBuffer);
        return 0;
    }
    if (!writable(g.mem, buf, bytes)) { g.set_last_error(kErrNoAccess); return 0; }

    // Record: ProcessorMask (4), Relationship (4), union (16). The union is zero: Flags, NodeNumber and the package are all 0.
    std::vector<uint8_t> out(bytes, 0);
    auto put = [&out](uint32_t index, uint32_t proc_mask, uint32_t relationship) {
        uint8_t* rec = out.data() + index * kLogicalProcessorRecordSize;
        for (uint32_t i = 0; i < 4; ++i) {
            rec[i] = uint8_t(proc_mask >> (8 * i));
            rec[4 + i] = uint8_t(relationship >> (8 * i));
        }
    };
    for (size_t i = 0; i < cores.size(); ++i) put(uint32_t(i), cores[i], kRelationProcessorCore);
    put(uint32_t(cores.size()), mask, kRelationNumaNode);
    put(uint32_t(cores.size()) + 1u, mask, kRelationProcessorPackage);
    g.mem.write_bytes(buf, out.data(), bytes);
    g.mem.w32(len_ptr, bytes);
    return 1;
}

inline uint32_t get_priority_class_route(Guest& g, State& st, Cpu& c) {
    if (!valid_process(g, c.arg(0))) { g.set_last_error(kErrInvalidHandle); return 0; }
    return st.priority_class;
}

// Waits on the handle after signalling the first one. Signalling reuses the existing SetEvent, ReleaseMutex and
// ReleaseSemaphore routes, so their state rules apply. The alertable flag is ignored: APCs are not delivered.
inline uint32_t signal_and_wait_route(Guest& g, Cpu& c) {
    const uint32_t signal = c.arg(0), wait = c.arg(1), ms = c.arg(2);
    auto handle = g.sync_handles.find(signal);
    if (handle == g.sync_handles.end()) { g.set_last_error(kErrInvalidHandle); return kWaitFailed; }
    std::optional<uint32_t> signalled;
    switch (g.sync_objects[handle->second].kind) {
        case Guest::SyncKind::Event: signalled = call_route(g, c, "kernel32.dll", "SetEvent", {signal}); break;
        case Guest::SyncKind::Mutex: signalled = call_route(g, c, "kernel32.dll", "ReleaseMutex", {signal}); break;
        case Guest::SyncKind::Semaphore:
            signalled = call_route(g, c, "kernel32.dll", "ReleaseSemaphore", {signal, 1u, 0u});
            break;
    }
    if (!signalled || !*signalled) return kWaitFailed;
    const auto waited = call_route(g, c, "kernel32.dll", "WaitForSingleObject", {wait, ms});
    return waited ? *waited : kWaitFailed;
}

// RtlCaptureStackBackTrace: frame 0 is the return address into the caller (the dword at ESP), then the EBP chain.
// The count limit is the documented XP-era rule (skip + capture < 63). Code without frame pointers ends the trace early.
inline uint32_t capture_backtrace_route(Guest& g, Cpu& c) {
    const uint32_t skip = c.arg(0), want = c.arg(1), out = c.arg(2), hash_out = c.arg(3);
    if (!want || !out || uint64_t(skip) + want >= 63u) return 0;
    if (!writable(g.mem, out, 4 * want) || !readable(g.mem, c.reg[ESP], 4)) return 0;
    const uint32_t limit = skip + want;
    std::vector<uint32_t> frames{g.mem.r32(c.reg[ESP])};
    uint32_t ebp = c.reg[EBP];
    while (uint32_t(frames.size()) < limit && readable(g.mem, ebp, 8) && (ebp & 3u) == 0u) {
        const uint32_t next = g.mem.r32(ebp), ret = g.mem.r32(ebp + 4);
        if (!ret) break;
        frames.push_back(ret);
        if (next <= ebp) break;  // stacks grow down; a non-increasing link ends the walk
        ebp = next;
    }
    if (uint32_t(frames.size()) <= skip) return 0;
    const uint32_t count = std::min<uint32_t>(uint32_t(frames.size()) - skip, want);
    for (uint32_t i = 0; i < count; ++i) g.mem.w32(out + 4 * i, frames[skip + i]);
    if (writable(g.mem, hash_out, 4)) {
        uint32_t hash = 2166136261u;  // FNV-1a over the captured return addresses; not Windows' hash function
        for (uint32_t i = 0; i < count; ++i)
            for (uint32_t shift = 0; shift < 32; shift += 8) {
                hash ^= (frames[skip + i] >> shift) & 0xffu;
                hash *= 16777619u;
            }
        g.mem.w32(hash_out, hash);
    }
    return count;
}

// ---- ole32.dll ----

// IStream objects are guest blocks with the vtable at offset 0. Their refcount and held IUnknown live in State.
// One vtable serves each ThunkTable. QueryInterface, AddRef and Release are implemented. The other IStream and
// ISequentialStream methods return E_NOTIMPL.
constexpr uint32_t kStreamSlots = 14u;

// IID_IUnknown, IID_IStream and IID_ISequentialStream in guest (little-endian) byte order.
inline bool is_stream_iid(Memory& mem, uint32_t riid) {
    if (!readable(mem, riid, 16)) return false;
    static const uint8_t kIUnknown[16] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46};
    static const uint8_t kIStream[16] = {0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46};
    static const uint8_t kISequentialStream[16] = {0x30, 0x3A, 0x73, 0x0C, 0x1C, 0x2A, 0xCE, 0x11, 0xAD, 0xE5, 0x00, 0xAA, 0x00, 0x44, 0x77, 0x3D};
    const std::vector<uint8_t> id = mem.read_bytes(riid, 16);
    return !std::memcmp(id.data(), kIUnknown, 16) || !std::memcmp(id.data(), kIStream, 16) ||
           !std::memcmp(id.data(), kISequentialStream, 16);
}

inline Stream* find_stream(State& st, uint32_t stm) {
    auto it = st.streams.find(stm);
    return it == st.streams.end() ? nullptr : &it->second;
}

// Drops one reference. The last one releases the held IUnknown, erases the stream and frees its block.
inline uint32_t stream_release(Guest& g, Cpu& c, State& st, uint32_t stm) {
    Stream* s = find_stream(st, stm);
    if (!s) return 0u;
    if (s->refs > 0) --s->refs;
    if (s->refs > 0) return s->refs;
    const uint32_t held = s->held;
    st.streams.erase(stm);
    g.heap.release(stm);
    if (held) com_release(g, c, held);
    return 0u;
}

// Builds the vtable for the calling ThunkTable. A failed slot rolls back the thunks added so far.
inline uint32_t stream_vtable(Guest& g, State& st, Cpu& caller) {
    auto found = st.stream_vtables.find(&caller.thunks);
    if (found != st.stream_vtables.end()) return found->second;
    const size_t before = caller.thunks.entries.size();
    uint32_t slots[kStreamSlots] = {};
    auto add = [&caller](const char* name, uint32_t argc, std::function<uint32_t(Cpu&)> fn) -> uint32_t {
        Thunk t{};
        t.dll = "ole32.dll";
        t.name = name;
        t.conv = Conv::Stdcall;
        t.argc = argc;
        t.fn = std::move(fn);
        return caller.thunks.add(std::move(t));
    };
    try {
        slots[0] = add("IUnknown::QueryInterface", 3, [&g, &st](Cpu& c) -> uint32_t {
            const uint32_t stm = c.arg(0), riid = c.arg(1), ppv = c.arg(2);
            if (!writable(g.mem, ppv, 4)) return kHrPointer;
            g.mem.w32(ppv, 0);
            Stream* s = find_stream(st, stm);
            if (!s) return kHrInvalidArg;
            if (!is_stream_iid(g.mem, riid)) return kHrNoInterface;
            ++s->refs;
            g.mem.w32(ppv, stm);
            return 0u;
        });
        slots[1] = add("IUnknown::AddRef", 1, [&st](Cpu& c) -> uint32_t {
            Stream* s = find_stream(st, c.arg(0));
            return s ? ++s->refs : 0u;
        });
        slots[2] = add("IUnknown::Release", 1, [&g, &st](Cpu& c) -> uint32_t { return stream_release(g, c, st, c.arg(0)); });
        struct Method { const char* name; uint32_t argc; };
        const Method methods[kStreamSlots - 3u] = {
            {"ISequentialStream::Read", 4}, {"ISequentialStream::Write", 4}, {"IStream::Seek", 5},
            {"IStream::SetSize", 3}, {"IStream::CopyTo", 6}, {"IStream::Commit", 2}, {"IStream::Revert", 1},
            {"IStream::LockRegion", 6}, {"IStream::UnlockRegion", 6}, {"IStream::Stat", 3}, {"IStream::Clone", 2}};
        for (uint32_t i = 0; i < kStreamSlots - 3u; ++i)
            slots[3 + i] = add(methods[i].name, methods[i].argc, [](Cpu&) -> uint32_t { return kHrNotImplemented; });
    } catch (...) {
        caller.thunks.truncate(before);
        throw;
    }
    const uint32_t vtable = g.heap.alloc(kStreamSlots * 4u);
    if (!vtable) {
        caller.thunks.truncate(before);
        return 0u;
    }
    for (uint32_t i = 0; i < kStreamSlots; ++i) g.mem.w32(vtable + 4 * i, slots[i]);
    st.stream_vtables[&caller.thunks] = vtable;
    return vtable;
}

// Allocates a zeroed stream block with the vtable at offset 0 and one reference. The stream takes over `held`.
inline uint32_t new_stream(Guest& g, State& st, uint32_t vtable, uint32_t held) {
    const uint32_t stm = g.heap.alloc(kStreamSize);
    if (!stm) return 0u;
    const std::vector<uint8_t> zero(kStreamSize, uint8_t(0));
    g.mem.write_bytes(stm, zero.data(), kStreamSize);
    g.mem.w32(stm, vtable);
    st.streams[stm] = Stream{1u, held};
    return stm;
}

// The reference from QueryInterface(riid) on unk is the one the stream holds. Failure leaves nothing held.
inline uint32_t co_marshal_route(Guest& g, State& st, Cpu& c) {
    const uint32_t riid = c.arg(0), unk = c.arg(1), out = c.arg(2);
    if (!writable(g.mem, out, 4)) return kHrPointer;
    g.mem.w32(out, 0);
    if (!readable(g.mem, riid, 16) || !unk) return kHrInvalidArg;
    uint32_t query = 0;
    if (!com_slot(g.mem, unk, 0, query)) return kHrInvalidArg;
    const uint32_t vtable = stream_vtable(g, st, c);
    if (!vtable) return kHrOutOfMemory;
    const uint32_t scratch = g.heap.alloc(4);
    if (!scratch) return kHrOutOfMemory;
    g.mem.w32(scratch, 0);
    const uint32_t hr = c.call(query, {unk, riid, scratch});
    const uint32_t held = g.mem.r32(scratch);
    g.heap.release(scratch);
    if (static_cast<int32_t>(hr) < 0) return hr;  // QueryInterface failed and holds nothing
    if (!held) return kHrNoInterface;
    const uint32_t stm = new_stream(g, st, vtable, held);
    if (!stm) {
        com_release(g, c, held);
        return kHrOutOfMemory;
    }
    g.mem.w32(out, stm);
    return 0u;
}

// Consumes the stream on every path once it is known, so invalid riid or ppv still releases it, as Windows does.
inline uint32_t co_get_interface_route(Guest& g, State& st, Cpu& c) {
    const uint32_t stm = c.arg(0), riid = c.arg(1), out = c.arg(2);
    Stream* s = find_stream(st, stm);
    if (!s) return kHrInvalidArg;
    const uint32_t held = s->held;
    uint32_t hr = kHrInvalidArg;
    if (!writable(g.mem, out, 4)) {
        hr = kHrPointer;
    } else {
        g.mem.w32(out, 0);
        uint32_t query = 0;
        if (readable(g.mem, riid, 16))
            hr = (held && com_slot(g.mem, held, 0, query)) ? c.call(query, {held, riid, out}) : kHrNoInterface;
    }
    stream_release(g, c, st, stm);  // the stream's reference goes whether or not the query succeeded
    return hr;
}

// ---- setupapi.dll ----

// The device-set table is private to castle_and_sys. SetupDiGetDeviceInstanceIdA reports ERROR_INVALID_PARAMETER for
// a live set and ERROR_INVALID_HANDLE otherwise, and writes nothing for null buffers, so it serves as the probe.
inline bool setup_set_live(Guest& g, Cpu& c, uint32_t hdev) {
    if (!call_route(g, c, "setupapi.dll", "SetupDiGetDeviceInstanceIdA", {hdev, 0u, 0u, 0u, 0u})) return false;
    return g.mem.r32(g.cur_teb + 0x34) == kErrInvalidParameter;
}

// Device-set handles are validated; then every interface and device lookup fails, since no set holds a device.
inline uint32_t setupdi_interface_detail_w(Guest& g, Cpu& c) {
    const uint32_t hdev = c.arg(0), iface = c.arg(1), required = c.arg(4);
    if (!setup_set_live(g, c, hdev)) { g.set_last_error(kErrInvalidHandle); return 0; }
    if (const uint32_t e = sized_error(g.mem, iface, kSpDeviceInterfaceDataSize)) { g.set_last_error(e); return 0; }
    if (writable(g.mem, required, 4)) g.mem.w32(required, 0);
    g.set_last_error(kErrInvalidParameter);
    return 0;
}

inline uint32_t setupdi_interface_alias_w(Guest& g, Cpu& c) {
    const uint32_t hdev = c.arg(0), iface = c.arg(1), guid = c.arg(2), alias = c.arg(3);
    if (!setup_set_live(g, c, hdev)) { g.set_last_error(kErrInvalidHandle); return 0; }
    if (const uint32_t e = sized_error(g.mem, iface, kSpDeviceInterfaceDataSize)) { g.set_last_error(e); return 0; }
    if (!readable(g.mem, guid, 16)) { g.set_last_error(kErrInvalidParameter); return 0; }
    if (const uint32_t e = sized_error(g.mem, alias, kSpDeviceInterfaceDataSize)) { g.set_last_error(e); return 0; }
    g.set_last_error(kErrInvalidParameter);
    return 0;
}

inline uint32_t setupdi_registry_property_w(Guest& g, Cpu& c) {
    const uint32_t hdev = c.arg(0), devinfo = c.arg(1), regtype = c.arg(3), required = c.arg(6);
    if (!setup_set_live(g, c, hdev)) { g.set_last_error(kErrInvalidHandle); return 0; }
    if (const uint32_t e = sized_error(g.mem, devinfo, kSpDevInfoDataSize)) { g.set_last_error(e); return 0; }
    if (writable(g.mem, regtype, 4)) g.mem.w32(regtype, 0);
    if (writable(g.mem, required, 4)) g.mem.w32(required, 0);
    g.set_last_error(kErrInvalidParameter);
    return 0;
}

inline uint32_t setupdi_open_reg_key_w(Guest& g, Cpu& c) {
    const uint32_t hdev = c.arg(0), iface = c.arg(1);
    if (!setup_set_live(g, c, hdev)) { g.set_last_error(kErrInvalidHandle); return kInvalidHandleValue; }
    if (const uint32_t e = sized_error(g.mem, iface, kSpDeviceInterfaceDataSize)) { g.set_last_error(e); return kInvalidHandleValue; }
    g.set_last_error(kErrInvalidParameter);
    return kInvalidHandleValue;
}

// ---- ws2_32.dll ----

// Dotted quad: four decimal parts of 0-255 with no leading zeros.
inline bool parse_ipv4(const std::string& s, uint8_t* out) {
    size_t pos = 0;
    for (int part = 0; part < 4; ++part) {
        if (part != 0) {
            if (pos >= s.size() || s[pos] != '.') return false;
            ++pos;
        }
        const size_t start = pos;
        uint32_t value = 0;
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9' && pos - start < 3)
            value = value * 10u + uint32_t(s[pos++] - '0');
        const size_t len = pos - start;
        if (len == 0 || value > 255u || (len > 1 && s[start] == '0')) return false;
        out[part] = uint8_t(value);
    }
    return pos == s.size();
}

inline int hex_value(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

// Parses a ':'-separated run of 16-bit groups. The last piece may be a dotted quad when allow_v4 is set.
inline bool parse_v6_groups(const std::string& s, bool allow_v4, uint16_t* words, size_t& count) {
    count = 0;
    if (s.empty()) return true;
    size_t pos = 0;
    for (;;) {
        const size_t next = s.find(':', pos);
        const bool last = next == std::string::npos;
        const std::string piece = s.substr(pos, last ? std::string::npos : next - pos);
        if (piece.empty()) return false;
        if (piece.find('.') != std::string::npos) {
            if (!last || !allow_v4 || count + 2 > 8) return false;
            uint8_t quad[4];
            if (!parse_ipv4(piece, quad)) return false;
            words[count++] = uint16_t((quad[0] << 8) | quad[1]);
            words[count++] = uint16_t((quad[2] << 8) | quad[3]);
        } else {
            if (piece.size() > 4 || count >= 8) return false;
            uint32_t value = 0;
            for (char ch : piece) {
                const int digit = hex_value(ch);
                if (digit < 0) return false;
                value = value * 16u + uint32_t(digit);
            }
            words[count++] = uint16_t(value);
        }
        if (last) return true;
        pos = next + 1;
    }
}

// RFC 4291 text forms: one "::" at most, 1-4 hex digits per group, optional dotted quad as the final 32 bits.
inline bool parse_ipv6(const std::string& s, uint8_t* out) {
    const size_t dc = s.find("::");
    if (dc != std::string::npos && s.find("::", dc + 1) != std::string::npos) return false;
    uint16_t head[8] = {}, tail[8] = {}, words[8] = {};
    size_t nh = 0, nt = 0;
    if (dc == std::string::npos) {
        if (!parse_v6_groups(s, true, head, nh) || nh != 8) return false;
        std::copy(head, head + 8, words);
    } else {
        if (!parse_v6_groups(s.substr(0, dc), false, head, nh)) return false;
        if (!parse_v6_groups(s.substr(dc + 2), true, tail, nt)) return false;
        if (nh + nt > 7) return false;  // "::" stands for at least one group
        std::copy(head, head + nh, words);
        std::copy(tail, tail + nt, words + (8 - nt));
    }
    for (uint32_t i = 0; i < 8; ++i) {
        out[2 * i] = uint8_t(words[i] >> 8);
        out[2 * i + 1] = uint8_t(words[i] & 0xffu);
    }
    return true;
}

inline std::string format_ipv4(const uint8_t* b) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%u.%u.%u.%u", unsigned(b[0]), unsigned(b[1]), unsigned(b[2]), unsigned(b[3]));
    return buf;
}

// RFC 5952 text form: lowercase, no leading zeros, the longest run of two or more zero groups becomes "::"
// (the first one wins a tie). IPv4-mapped addresses end in dotted decimal.
inline std::string format_ipv6(const uint8_t* b) {
    uint16_t w[8];
    for (uint32_t i = 0; i < 8; ++i) w[i] = uint16_t((b[2 * i] << 8) | b[2 * i + 1]);
    if (w[0] == 0 && w[1] == 0 && w[2] == 0 && w[3] == 0 && w[4] == 0 && w[5] == 0xffffu)
        return "::ffff:" + format_ipv4(b + 12);
    int best_start = -1, best_len = 0;
    for (int i = 0; i < 8;) {
        if (w[i] != 0) { ++i; continue; }
        int j = i;
        while (j < 8 && w[j] == 0) ++j;
        if (j - i >= 2 && j - i > best_len) { best_start = i; best_len = j - i; }
        i = j;
    }
    std::string out;
    char buf[8];
    for (int i = 0; i < 8;) {
        if (i == best_start) {
            out += "::";
            i += best_len;
            continue;
        }
        if (!out.empty() && out.back() != ':') out += ':';
        std::snprintf(buf, sizeof buf, "%x", unsigned(w[i]));
        out += buf;
        ++i;
    }
    return out;
}

// Returns 1 on success, 0 for text that is not an address of the family, and -1 with the Winsock error otherwise.
inline uint32_t inet_pton_route(Guest& g, Cpu& c) {
    const uint32_t family = c.arg(0), src = c.arg(1), dst = c.arg(2);
    if (!src || !dst) { g.set_last_error(kWsaEfault); return kSocketError; }
    if (family != 2u && family != 23u) { g.set_last_error(kWsaEafnosupport); return kSocketError; }
    std::string text;
    const Text t = read_text(g.mem, src, kTextLimit, text);
    if (t == Text::unreadable) { g.set_last_error(kWsaEfault); return kSocketError; }
    uint8_t out[16] = {};
    const bool ok = t == Text::ok && (family == 2u ? parse_ipv4(text, out) : parse_ipv6(text, out));
    if (!ok) return 0;
    const uint32_t size = family == 2u ? 4u : 16u;
    if (!writable(g.mem, dst, size)) { g.set_last_error(kWsaEfault); return kSocketError; }
    g.mem.write_bytes(dst, out, size);
    return 1;
}

// Returns dst on success, or NULL with the Winsock error. A buffer too small for the text is WSAEINVAL.
inline uint32_t inet_ntop_route(Guest& g, Cpu& c) {
    const uint32_t family = c.arg(0), src = c.arg(1), dst = c.arg(2), size = c.arg(3);
    if (!src || !dst) { g.set_last_error(kWsaEfault); return 0; }
    if (family != 2u && family != 23u) { g.set_last_error(kWsaEafnosupport); return 0; }
    const uint32_t need = family == 2u ? 4u : 16u;
    if (!readable(g.mem, src, need)) { g.set_last_error(kWsaEfault); return 0; }
    const std::vector<uint8_t> bytes = g.mem.read_bytes(src, need);
    const std::string text = family == 2u ? format_ipv4(bytes.data()) : format_ipv6(bytes.data());
    if (size == 0u || uint64_t(text.size()) + 1u > size) { g.set_last_error(kWsaEinval); return 0; }
    const uint32_t length = uint32_t(text.size()) + 1u;
    if (!writable(g.mem, dst, length)) { g.set_last_error(kWsaEfault); return 0; }
    g.mem.write_bytes(dst, text.c_str(), length);
    return dst;
}

inline bool host_select(Host& host, uintptr_t native, int which) {
    Host::SocketCall q{};
    q.kind = Host::SocketCall::Kind::Select;
    q.has_timeout = true;
    q.timeout_sec = 0;
    q.timeout_usec = 0;
    (which == 0 ? q.read_fds : which == 1 ? q.write_fds : q.except_fds).push_back(native);
    host.socket_call(q);
    return q.supported && q.result > 0;
}

// Reports the selected FD_* events that the host select currently sees, then resets the event object.
// FD_CLOSE is not observable through select and is never reported.
inline uint32_t enum_network_events_route(Guest& g, State& st, Cpu& c) {
    const uint32_t sock = c.arg(0), event = c.arg(1), out = c.arg(2);
    if (!g.host.wsa_startup_count) { g.set_last_error(kWsaNotInitialised); return kSocketError; }
    uintptr_t native = ~uintptr_t(0);
    if (!g.host.lookup_socket(sock, native)) { g.set_last_error(kWsaEnotsock); return kSocketError; }
    if (event) {
        auto handle = g.sync_handles.find(event);
        if (handle == g.sync_handles.end() || g.sync_objects[handle->second].kind != Guest::SyncKind::Event) {
            g.set_last_error(kWsaEinval);
            return kSocketError;
        }
    }
    if (!writable(g.mem, out, kNetworkEventsSize)) { g.set_last_error(kWsaEfault); return kSocketError; }
    if (!st.select_shadow) { g.set_last_error(kWsaEopnotsupp); return kSocketError; }  // no bindings to poll
    uint32_t bits = 0;
    auto mask = st.select_masks.find(sock);
    if (mask != st.select_masks.end()) {
        if (!g.host.socket_call) { g.set_last_error(kWsaEopnotsupp); return kSocketError; }
        const uint32_t m = mask->second;
        if ((m & (kFdRead | kFdAccept)) && host_select(g.host, native, 0))
            bits |= m & (kFdRead | kFdAccept);
        if ((m & (kFdWrite | kFdConnect)) && host_select(g.host, native, 1))
            bits |= m & (kFdWrite | kFdConnect);
        if ((m & kFdOob) && host_select(g.host, native, 2)) bits |= kFdOob;
    }
    g.mem.w32(out, bits);
    for (uint32_t i = 0; i < 10; ++i) g.mem.w32(out + 4 + 4 * i, 0u);  // iErrorCode[FD_MAX_EVENTS]
    if (event) static_cast<void>(call_route(g, c, "kernel32.dll", "ResetEvent", {event}));
    return 0;
}

}  // namespace sweep3

inline void register_sweep3_routes(Guest& g) {
    // Guest::register_all() never binds these exports, so a bound StackWalk means this already ran. A second call
    // would replace the State the wrappers below share and stack a second wrapper on each existing route.
    if (g.reg.map.count({"dbghelp.dll", Registry::key_sym("StackWalk")})) return;
    auto st = std::make_shared<sweep3::State>();

    // dbghelp.dll (8)
    g.reg.add("dbghelp.dll", "StackWalk", Conv::Stdcall, 9, [&g](Cpu& c) -> uint32_t { return sweep3::stack_walk(g, c); });
    g.reg.add("dbghelp.dll", "SymCleanup", Conv::Stdcall, 1, [&g, st](Cpu& c) -> uint32_t {
        if (st->sym_processes.erase(c.arg(0))) return 1u;
        g.set_last_error(sweep3::kErrInvalidHandle);
        return 0u;
    });
    g.reg.add("dbghelp.dll", "SymFromAddr", Conv::Stdcall, 5, [&g, st](Cpu& c) -> uint32_t {
        // DWORD64 Address occupies two slots: low dword first, then high dword.
        return sweep3::sym_lookup_missing(g, *st, c.arg(0), (uint64_t(c.arg(2)) << 32) | c.arg(1));
    });
    g.reg.add("dbghelp.dll", "SymFunctionTableAccess", Conv::Stdcall, 2, [&g, st](Cpu& c) -> uint32_t {
        if (!sweep3::sym_ready(g, *st, c.arg(0))) return 0u;
        g.set_last_error(sweep3::kErrNotFound);  // no function tables for PE32 code
        return 0u;
    });
    g.reg.add("dbghelp.dll", "SymGetModuleBase", Conv::Stdcall, 2, [&g, st](Cpu& c) -> uint32_t {
        if (!sweep3::sym_ready(g, *st, c.arg(0))) return 0u;
        uint32_t base = 0;
        if (!sweep3::module_base_for(g, c.arg(1), base)) { g.set_last_error(sweep3::kErrModNotFound); return 0u; }
        return base;
    });
    g.reg.add("dbghelp.dll", "SymGetSymFromAddr", Conv::Stdcall, 4, [&g, st](Cpu& c) -> uint32_t {
        return sweep3::sym_lookup_missing(g, *st, c.arg(0), c.arg(1));
    });
    g.reg.add("dbghelp.dll", "SymInitialize", Conv::Stdcall, 3, [&g, st](Cpu& c) -> uint32_t {
        const uint32_t process = c.arg(0);
        if (!sweep3::valid_process(g, process)) { g.set_last_error(sweep3::kErrInvalidHandle); return 0u; }
        st->sym_processes.insert(process);
        return 1u;
    });
    g.reg.add("dbghelp.dll", "SymSetOptions", Conv::Stdcall, 1, [st](Cpu& c) -> uint32_t {
        const uint32_t previous = st->sym_options;
        st->sym_options = c.arg(0);
        return previous;
    });

    // iphlpapi.dll (2)
    g.reg.add("iphlpapi.dll", "GetAdaptersAddresses", Conv::Stdcall, 5, [&g](Cpu& c) -> uint32_t { return sweep3::adapters_route(g, c); });
    g.reg.add("iphlpapi.dll", "if_nametoindex", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t { return sweep3::if_nametoindex_route(g, c); });

    // kernel32.dll (6)
    g.reg.add("kernel32.dll", "CancelWaitableTimer", Conv::Stdcall, 1, [&g](Cpu&) -> uint32_t { return sweep3::cancel_waitable_timer_route(g); });
    g.reg.add("kernel32.dll", "GetDynamicTimeZoneInformation", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t { return sweep3::dynamic_time_zone_route(g, c); });
    g.reg.add("kernel32.dll", "GetLogicalProcessorInformation", Conv::Stdcall, 2, [&g](Cpu& c) -> uint32_t { return sweep3::logical_processor_route(g, c); });
    g.reg.add("kernel32.dll", "GetPriorityClass", Conv::Stdcall, 1, [&g, st](Cpu& c) -> uint32_t { return sweep3::get_priority_class_route(g, *st, c); });
    g.reg.add("kernel32.dll", "RtlCaptureStackBackTrace", Conv::Stdcall, 4, [&g](Cpu& c) -> uint32_t { return sweep3::capture_backtrace_route(g, c); });
    g.reg.add("kernel32.dll", "SignalObjectAndWait", Conv::Stdcall, 4, [&g](Cpu& c) -> uint32_t { return sweep3::signal_and_wait_route(g, c); });

    // ole32.dll (2)
    g.reg.add("ole32.dll", "CoGetInterfaceAndReleaseStream", Conv::Stdcall, 3, [&g, st](Cpu& c) -> uint32_t { return sweep3::co_get_interface_route(g, *st, c); });
    g.reg.add("ole32.dll", "CoMarshalInterThreadInterfaceInStream", Conv::Stdcall, 3, [&g, st](Cpu& c) -> uint32_t { return sweep3::co_marshal_route(g, *st, c); });

    // setupapi.dll (4)
    g.reg.add("setupapi.dll", "SetupDiGetDeviceInterfaceAlias", Conv::Stdcall, 4, [&g](Cpu& c) -> uint32_t { return sweep3::setupdi_interface_alias_w(g, c); });
    g.reg.add("setupapi.dll", "SetupDiGetDeviceInterfaceDetailW", Conv::Stdcall, 6, [&g](Cpu& c) -> uint32_t { return sweep3::setupdi_interface_detail_w(g, c); });
    g.reg.add("setupapi.dll", "SetupDiGetDeviceRegistryPropertyW", Conv::Stdcall, 7, [&g](Cpu& c) -> uint32_t { return sweep3::setupdi_registry_property_w(g, c); });
    g.reg.add("setupapi.dll", "SetupDiOpenDeviceInterfaceRegKey", Conv::Stdcall, 4, [&g](Cpu& c) -> uint32_t { return sweep3::setupdi_open_reg_key_w(g, c); });

    // ws2_32.dll (3)
    g.reg.add("ws2_32.dll", "WSAEnumNetworkEvents", Conv::Stdcall, 3, [&g, st](Cpu& c) -> uint32_t { return sweep3::enum_network_events_route(g, *st, c); });
    g.reg.add("ws2_32.dll", "inet_ntop", Conv::Stdcall, 4, [&g](Cpu& c) -> uint32_t { return sweep3::inet_ntop_route(g, c); });
    g.reg.add("ws2_32.dll", "inet_pton", Conv::Stdcall, 3, [&g](Cpu& c) -> uint32_t { return sweep3::inet_pton_route(g, c); });

    // Mirrors of routes whose bookkeeping is private to another register function. Each wrapper keeps the original
    // result and records only what that result already committed. Without the route, its mirror stays unused.
    if (auto it = g.reg.map.find({"kernel32.dll", "setpriorityclass"}); it != g.reg.map.end()) {
        it->second.fn = [st, inner = it->second.fn](Cpu& c) -> uint32_t {
            const uint32_t cls = c.arg(1);
            const uint32_t ok = inner(c);
            if (ok) st->priority_class = cls;
            return ok;
        };
    }
    if (auto it = g.reg.map.find({"ws2_32.dll", "wsaeventselect"}); it != g.reg.map.end()) {
        st->select_shadow = true;
        it->second.fn = [st, inner = it->second.fn](Cpu& c) -> uint32_t {
            const uint32_t sock = c.arg(0), mask = c.arg(2);
            const uint32_t ret = inner(c);
            if (ret == 0) {
                if (mask) st->select_masks[sock] = mask;
                else st->select_masks.erase(sock);
            }
            return ret;
        };
    }
    // wsock32.dll!closesocket is its own registry entry with a copy of the ws2_32 route, so each entry is wrapped.
    for (const char* dll : {"ws2_32.dll", "wsock32.dll"}) {
        if (auto it = g.reg.map.find({dll, "closesocket"}); it != g.reg.map.end()) {
            it->second.fn = [st, inner = it->second.fn](Cpu& c) -> uint32_t {
                const uint32_t sock = c.arg(0);
                const uint32_t ret = inner(c);
                if (ret == 0) st->select_masks.erase(sock);
                return ret;
            };
        }
    }
}

}  // namespace x86
