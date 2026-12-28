// SPDX-License-Identifier: GPL-3.0-or-later
// DEP policy routes and ntdll stubs: kernel32 SetProcessDEPPolicy and GetProcessDEPPolicy, ntdll NtSetInformationProcess for
// ProcessExecuteFlags (class 0x22), and 17 ntdll names that answer STATUS_NOT_IMPLEMENTED. Argument counts match the stdcall byte
// counts in llvm-mingw's i686 libntdll.a. register_dep_nt_routes() skips every name that is already bound, so a second call
// changes nothing and a route bound earlier is kept.
//
// The DEP state belongs to one Guest. On first use it is taken from g.mem.dep_optin_off: DEP is on unless the image opted out.
// Every change also sets g.mem.dep_optin_off, so the memory model enforces the policy the routes report.
//
// SetProcessDEPPolicy(dwFlags): PROCESS_DEP_ENABLE (0x1) and PROCESS_DEP_DISABLE_ATL_THUNK_EMULATION (0x2) are the only bits. Any
//  other bit, or 0x2 without 0x1, is ERROR_INVALID_PARAMETER (87). Once the policy is permanent or locked by an earlier successful
//  call, a change to it is ERROR_ACCESS_DENIED (5) and nothing changes. While DEP is on and unlocked, turning DEP off is also
//  ERROR_ACCESS_DENIED, but the thunk bit may be set or cleared. Turning DEP on from off is allowed. A successful call locks the
//  policy, sets LastError to 0 and returns 1.
// GetProcessDEPPolicy(hProcess, lpFlags, lpPermanent): hProcess must be the current process pseudo handle (0xFFFFFFFF), else
//  ERROR_INVALID_HANDLE (6). lpFlags and lpPermanent must both be writable 4-byte outputs, else ERROR_INVALID_PARAMETER (87).
//  Both are checked before either is written. lpFlags is 0 (DEP off), 1 (DEP on) or 3 (DEP on with the thunk bit). lpPermanent is 0 or 1.
// NtSetInformationProcess(ProcessHandle, ProcessInformationClass, ProcessInformation, ProcessInformationLength): ProcessHandle must
//  be 0xFFFFFFFF, else STATUS_INVALID_HANDLE. Class 0x22 needs a length of 4 (STATUS_INFO_LENGTH_MISMATCH) and a readable pointer
//  (STATUS_ACCESS_VIOLATION). The value must not set both 0x1 and 0x2, nor any bit above 0x3F (STATUS_INVALID_PARAMETER).
//  Bit 0x1 turns DEP on and bit 0x2 turns it off. Bit 0x4 sets the thunk bit while DEP is on. Bit 0x8 makes the policy permanent.
//  Bits 0x10 and 0x20 are accepted and do nothing. Each call sets the thunk bit from its own 0x4, so a call without 0x4 clears it
//  while DEP is on. While the policy is permanent, a change is STATUS_ACCESS_DENIED (0xC0000022) and nothing changes. Any other
//  class is STATUS_NOT_IMPLEMENTED.
// The 17 ntdll stubs answer STATUS_NOT_IMPLEMENTED. Each zeroes its PHANDLE output when that pointer is writable. Nothing else is
//  written. The PHANDLE is argument 0 for NtCreateEvent, NtCreateFile, NtCreateKey, NtOpenDirectoryObject, NtOpenEvent, NtOpenKey,
//  NtOpenProcess, NtOpenSymbolicLinkObject and NtOpenThread. It is argument 2 for NtOpenProcessToken and argument 3 for
//  NtOpenProcessTokenEx. NtQueryAttributesFile, NtQueryFullAttributesFile, NtQueryObject, NtQuerySymbolicLinkObject,
//  NtQuerySystemInformation and NtSetInformationFile have no PHANDLE, and their buffers are left untouched.
//
// Where this header differs from Windows or from the rules above:
//  - The DEP rules are the ones described here. They were not compared against Wine 10.0 source, because the source pages could not
//    be read for this check.
//  - An unwritable or NULL output in GetProcessDEPPolicy is ERROR_INVALID_PARAMETER, not a fault in the guest.
//  - Bit 0x40 and above are refused. Newer Windows SDKs define bit 0x40 (exception chain validation), which this header does not model.
//  - The thunk bit is stored only while DEP is on. A call that turns DEP off clears it.
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include "x86_guest.h"

namespace x86 {
namespace dep_nt {

// Win32 and NTSTATUS codes.
constexpr uint32_t kErrAccessDenied = 5u, kErrInvalidHandle = 6u, kErrInvalidParameter = 87u;
constexpr uint32_t kStatusSuccess = 0u, kStatusNotImplemented = 0xC0000002u, kStatusInvalidHandle = 0xC0000008u;
constexpr uint32_t kStatusInfoLengthMismatch = 0xC0000004u, kStatusAccessViolation = 0xC0000005u;
constexpr uint32_t kStatusInvalidParameter = 0xC000000Du, kStatusAccessDenied = 0xC0000022u;

// The current process pseudo handle, and the ProcessExecuteFlags class.
constexpr uint32_t kCurrentProcess = 0xFFFFFFFFu, kProcessExecuteFlags = 0x22u;

// SetProcessDEPPolicy bits, and the ProcessExecuteFlags bits.
constexpr uint32_t kDepEnable = 0x1u, kDepDisableAtl = 0x2u, kDepFlagsMask = 0x3u;
constexpr uint32_t kExecDisable = 0x1u, kExecEnable = 0x2u, kExecDisableThunk = 0x4u, kExecPermanent = 0x8u, kExecValidMask = 0x3Fu;

// Guest pointers are checked before use. A range that ends past 4 GiB is refused.
inline bool readable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0u && size != 0u && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_R);
}
inline bool writable(const Memory& mem, uint32_t addr, uint32_t size) {
    return addr != 0u && size != 0u && uint64_t(addr) + size <= 0x100000000ull && mem.range_accessible(addr, size, PROT_W);
}

// Clears a pointer-sized output when it is writable. A NULL or unwritable output is left alone.
inline void clear_pointer(Memory& mem, uint32_t p) {
    if (writable(mem, p, 4u)) mem.w32(p, 0u);
}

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

// The DEP policy of one Guest. `enabled` is DEP on. `atl_disabled` is the thunk bit and is only set while DEP is on. `permanent`
// is set by MEM_EXECUTE_OPTION_PERMANENT. `locked` is set by a successful SetProcessDEPPolicy.
struct DepPolicy {
    bool initialized = false;
    bool enabled = true;
    bool atl_disabled = false;
    bool permanent = false;
    bool locked = false;
};

// The first use takes DEP from the image: on unless the image opted out of DEP.
inline void init_policy(const Memory& mem, DepPolicy& p) {
    if (p.initialized) return;
    p.initialized = true;
    p.enabled = !mem.dep_optin_off;
}

// The flags as GetProcessDEPPolicy reports them: 0 for DEP off, 1 for DEP on, 3 for DEP on with the thunk bit.
inline uint32_t policy_flags(const DepPolicy& p) {
    return p.enabled ? (p.atl_disabled ? 3u : 1u) : 0u;
}

// Stores a new DEP state and keeps the memory model in step with it. The thunk bit is cleared when DEP is off.
inline void set_policy(Memory& mem, DepPolicy& p, bool enabled, bool atl_disabled) {
    p.enabled = enabled;
    p.atl_disabled = enabled && atl_disabled;
    mem.dep_optin_off = !enabled;
}

// SetProcessDEPPolicy. A change that is refused leaves the state as it was. A valid call locks the policy.
inline uint32_t set_process_dep_policy(Guest& g, Cpu& c, DepPolicy& p) {
    const uint32_t flags = c.arg(0u);
    if ((flags & ~kDepFlagsMask) != 0u || ((flags & kDepDisableAtl) != 0u && (flags & kDepEnable) == 0u)) {
        return fail(g, kErrInvalidParameter);
    }
    init_policy(g.mem, p);
    const bool enable = (flags & kDepEnable) != 0u, atl = (flags & kDepDisableAtl) != 0u;
    if (p.permanent || p.locked) {
        if (enable != p.enabled || atl != p.atl_disabled) return fail(g, kErrAccessDenied);
    } else if (p.enabled && !enable) {
        return fail(g, kErrAccessDenied);
    }
    set_policy(g.mem, p, enable, atl);
    p.locked = true;
    return fail(g, 0u, 1u);
}

// GetProcessDEPPolicy. Both outputs are checked before either is written.
inline uint32_t get_process_dep_policy(Guest& g, Cpu& c, DepPolicy& p) {
    const uint32_t process = c.arg(0u), flags_out = c.arg(1u), permanent_out = c.arg(2u);
    if (process != kCurrentProcess) return fail(g, kErrInvalidHandle);
    if (!writable(g.mem, flags_out, 4u) || !writable(g.mem, permanent_out, 4u)) return fail(g, kErrInvalidParameter);
    init_policy(g.mem, p);
    g.mem.w32(flags_out, policy_flags(p));
    g.mem.w32(permanent_out, p.permanent ? 1u : 0u);
    return fail(g, 0u, 1u);
}

// NtSetInformationProcess for ProcessExecuteFlags. Any other class is STATUS_NOT_IMPLEMENTED.
inline uint32_t nt_set_information_process(Guest& g, Cpu& c, DepPolicy& p) {
    const uint32_t process = c.arg(0u), klass = c.arg(1u), info = c.arg(2u), length = c.arg(3u);
    if (process != kCurrentProcess) return kStatusInvalidHandle;
    if (klass != kProcessExecuteFlags) return kStatusNotImplemented;
    if (length != 4u) return kStatusInfoLengthMismatch;
    if (!readable(g.mem, info, 4u)) return kStatusAccessViolation;
    const uint32_t v = g.mem.r32(info);
    if ((v & kExecDisable) != 0u && (v & kExecEnable) != 0u) return kStatusInvalidParameter;
    if ((v & ~kExecValidMask) != 0u) return kStatusInvalidParameter;
    init_policy(g.mem, p);
    bool enabled = p.enabled;
    if ((v & kExecDisable) != 0u) {
        enabled = true;
    } else if ((v & kExecEnable) != 0u) {
        enabled = false;
    }
    const bool atl = enabled && (v & kExecDisableThunk) != 0u;
    if (p.permanent && (enabled != p.enabled || atl != p.atl_disabled)) return kStatusAccessDenied;
    set_policy(g.mem, p, enabled, atl);
    p.permanent = p.permanent || (v & kExecPermanent) != 0u;
    return kStatusSuccess;
}

// STATUS_NOT_IMPLEMENTED. The PHANDLE at `handle_out` is cleared when it is writable. Zero means no handle output.
inline uint32_t nt_not_implemented(Guest& g, uint32_t handle_out) {
    clear_pointer(g.mem, handle_out);
    return kStatusNotImplemented;
}

// Binds an ntdll stub. `handle_arg` is the index of its PHANDLE argument, or -1 when it has none.
inline void bind_nt_stub(Guest& g, const char* name, unsigned argc, int handle_arg) {
    bind_route(g, Conv::Stdcall, "ntdll.dll", name, argc, [&g, handle_arg](Cpu& c) -> uint32_t {
        return nt_not_implemented(g, handle_arg < 0 ? 0u : c.arg(static_cast<unsigned>(handle_arg)));
    });
}

}  // namespace dep_nt

// Registers the DEP policy routes and the 17 ntdll stubs. Names that are already bound are skipped.
inline void register_dep_nt_routes(Guest& g) {
    using dep_nt::bind_nt_stub;
    using dep_nt::bind_route;
    auto policy = std::make_shared<dep_nt::DepPolicy>();
    bind_route(g, Conv::Stdcall, "kernel32.dll", "SetProcessDEPPolicy", 1u, [&g, policy](Cpu& c) -> uint32_t {
        return dep_nt::set_process_dep_policy(g, c, *policy);
    });
    bind_route(g, Conv::Stdcall, "kernel32.dll", "GetProcessDEPPolicy", 3u, [&g, policy](Cpu& c) -> uint32_t {
        return dep_nt::get_process_dep_policy(g, c, *policy);
    });
    bind_route(g, Conv::Stdcall, "ntdll.dll", "NtSetInformationProcess", 4u, [&g, policy](Cpu& c) -> uint32_t {
        return dep_nt::nt_set_information_process(g, c, *policy);
    });
    bind_nt_stub(g, "NtCreateEvent", 5u, 0);
    bind_nt_stub(g, "NtCreateFile", 11u, 0);
    bind_nt_stub(g, "NtCreateKey", 7u, 0);
    bind_nt_stub(g, "NtOpenDirectoryObject", 3u, 0);
    bind_nt_stub(g, "NtOpenEvent", 3u, 0);
    bind_nt_stub(g, "NtOpenKey", 3u, 0);
    bind_nt_stub(g, "NtOpenProcess", 4u, 0);
    bind_nt_stub(g, "NtOpenProcessToken", 3u, 2);
    bind_nt_stub(g, "NtOpenProcessTokenEx", 4u, 3);
    bind_nt_stub(g, "NtOpenSymbolicLinkObject", 3u, 0);
    bind_nt_stub(g, "NtOpenThread", 4u, 0);
    bind_nt_stub(g, "NtQueryAttributesFile", 2u, -1);
    bind_nt_stub(g, "NtQueryFullAttributesFile", 2u, -1);
    bind_nt_stub(g, "NtQueryObject", 5u, -1);
    bind_nt_stub(g, "NtQuerySymbolicLinkObject", 3u, -1);
    bind_nt_stub(g, "NtQuerySystemInformation", 4u, -1);
    bind_nt_stub(g, "NtSetInformationFile", 5u, -1);
}

}  // namespace x86
