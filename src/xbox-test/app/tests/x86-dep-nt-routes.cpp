// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for x86_dep_nt_routes.h. Guest::register_all() binds none of the 20 names, register_dep_nt_routes() binds all
// of them with their slot counts and calling conventions, and a second call adds nothing. Each DEP route is run through its
// validation and state paths. Each ntdll stub is run with a writable, a NULL and an unmapped argument.
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include "../host/x86/x86_dep_nt_routes.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

// Guest addresses. The stack sits at kStack. 0x1000 to 0x31000 is mapped read, write and execute.
constexpr uint32_t kStack = 0x2f000u;
constexpr uint32_t kSentinel = 0xdeadbeefu;
constexpr uint32_t kUnmapped = 0x40000000u;
constexpr uint32_t kMarker = 0xAAAAAAAAu;
constexpr uint32_t kCurrent = 0xFFFFFFFFu;
constexpr uint32_t kErrAccessDenied = 5u, kErrInvalidHandle = 6u, kErrInvalidParameter = 87u;
constexpr uint32_t kStatusNotImpl = 0xC0000002u, kStatusInvalidHandle = 0xC0000008u, kStatusInfoLength = 0xC0000004u;
constexpr uint32_t kStatusAccessViolation = 0xC0000005u, kStatusInvalidParameter = 0xC000000Du, kStatusAccessDenied = 0xC0000022u;

struct Expected { const char* dll; const char* name; unsigned argc; };
static const Expected kernel_and_ntdll[] = {
    {"kernel32.dll", "SetProcessDEPPolicy", 1u},
    {"kernel32.dll", "GetProcessDEPPolicy", 3u},
    {"ntdll.dll", "NtSetInformationProcess", 4u},
};

// A stub, its slot count, and the index of its PHANDLE argument (-1 when it has none).
struct Stub { const char* name; unsigned argc; int handle_arg; };
static const Stub stubs[] = {
    {"NtCreateEvent", 5u, 0}, {"NtCreateFile", 11u, 0}, {"NtCreateKey", 7u, 0},
    {"NtOpenDirectoryObject", 3u, 0}, {"NtOpenEvent", 3u, 0}, {"NtOpenKey", 3u, 0},
    {"NtOpenProcess", 4u, 0}, {"NtOpenProcessToken", 3u, 2}, {"NtOpenProcessTokenEx", 4u, 3},
    {"NtOpenSymbolicLinkObject", 3u, 0}, {"NtOpenThread", 4u, 0},
    {"NtQueryAttributesFile", 2u, -1}, {"NtQueryFullAttributesFile", 2u, -1}, {"NtQueryObject", 5u, -1},
    {"NtQuerySymbolicLinkObject", 3u, -1}, {"NtQuerySystemInformation", 4u, -1}, {"NtSetInformationFile", 5u, -1},
};
static_assert(sizeof stubs / sizeof stubs[0] == 17, "17 unbound ntdll names");
static_assert(sizeof kernel_and_ntdll / sizeof kernel_and_ntdll[0] == 3, "3 DEP names");

// One guest: memory, a registry and a CPU whose stack and TEB are set up as the other offline tests do.
struct Rig {
    Memory mem;
    ThunkTable table;
    Host host;
    Registry reg;
    Guest guest;
    Cpu cpu;
    Rig() : guest(mem, host, reg), cpu(mem, table) {
        mem.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X);
        mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
        guest.cur_teb = 0x1000;
        cpu.reg[ESP] = kStack;
        cpu.fs_base = 0x1000;
    }
};

struct Outcome { uint32_t ret; uint32_t err; };

// Calls dll!name with the dwords `args`, which must be the route's slot count. The dword just past the arguments must survive.
static Outcome invoke(Rig& r, const char* dll, const char* name, const std::vector<uint32_t>& args) {
    auto it = r.reg.map.find({std::string(dll), Registry::key_sym(name)});
    CHECK(it != r.reg.map.end());
    if (it == r.reg.map.end()) return Outcome{0u, 0u};
    CHECK(args.size() == it->second.argc);
    const uint32_t esp = r.cpu.reg[ESP];
    for (uint32_t i = 0; i < args.size(); ++i) r.mem.w32(esp + 4u + 4u * i, args[i]);
    r.mem.w32(esp + 4u + 4u * static_cast<uint32_t>(args.size()), kSentinel);
    r.mem.w32(r.cpu.fs_base + 0x34u, 0u);
    const uint32_t ret = it->second.fn(r.cpu);
    CHECK(r.mem.r32(esp + 4u + 4u * static_cast<uint32_t>(args.size())) == kSentinel);
    return Outcome{ret, r.mem.r32(r.cpu.fs_base + 0x34u)};
}

// A zeroed guest buffer of `bytes` bytes.
static uint32_t buf(Rig& r, uint32_t bytes) {
    const uint32_t p = r.guest.heap.alloc(bytes);
    const std::vector<uint8_t> zero(bytes, 0u);
    r.mem.write_bytes(p, zero.data(), bytes);
    return p;
}

// The table: a name is bound with its slot count and convention, and a name that is not bound is absent.
static void check_bound(Registry& reg, const char* dll, const char* name, unsigned argc) {
    auto it = reg.map.find({std::string(dll), Registry::key_sym(name)});
    CHECK(it != reg.map.end());
    if (it == reg.map.end()) return;
    CHECK(it->second.argc == argc);
    CHECK(it->second.conv == Conv::Stdcall);
}
static void check_unbound(Registry& reg, const char* dll, const char* name) {
    CHECK(reg.map.find({std::string(dll), Registry::key_sym(name)}) == reg.map.end());
}

// The DEP policy as GetProcessDEPPolicy reports it.
struct DepState { uint32_t ret, err, flags, permanent; };
static DepState get_dep(Rig& r) {
    const uint32_t flags = buf(r, 4u), permanent = buf(r, 4u);
    const Outcome o = invoke(r, "kernel32.dll", "GetProcessDEPPolicy", {kCurrent, flags, permanent});
    return DepState{o.ret, o.err, r.mem.r32(flags), r.mem.r32(permanent)};
}
static Outcome set_dep(Rig& r, uint32_t flags) { return invoke(r, "kernel32.dll", "SetProcessDEPPolicy", {flags}); }
static Outcome set_exec(Rig& r, uint32_t value) {
    const uint32_t info = buf(r, 4u);
    r.mem.w32(info, value);
    return invoke(r, "ntdll.dll", "NtSetInformationProcess", {kCurrent, 0x22u, info, 4u});
}

// The argument list of a stub. `pointer` goes in its PHANDLE slot, or in slot 0 when it has none.
static std::vector<uint32_t> stub_args(const Stub& s, uint32_t pointer) {
    std::vector<uint32_t> args(s.argc, 0u);
    const size_t slot = s.handle_arg >= 0 ? static_cast<size_t>(s.handle_arg) : 0u;
    args[slot] = pointer;
    return args;
}

int main() {
    // ---- every name is unbound after register_all(), then bound once, and a second call adds nothing ----
    {
        Rig r;
        r.guest.register_all();
        for (const Expected& e : kernel_and_ntdll) check_unbound(r.reg, e.dll, e.name);
        for (const Stub& s : stubs) check_unbound(r.reg, "ntdll.dll", s.name);
        register_dep_nt_routes(r.guest);
        for (const Expected& e : kernel_and_ntdll) check_bound(r.reg, e.dll, e.name, e.argc);
        for (const Stub& s : stubs) check_bound(r.reg, "ntdll.dll", s.name, s.argc);
        const size_t before = r.reg.map.size();
        register_dep_nt_routes(r.guest);
        CHECK(r.reg.map.size() == before);
    }

    // ---- a route bound before the call is kept ----
    {
        Rig r;
        r.reg.add("kernel32.dll", "SetProcessDEPPolicy", Conv::Stdcall, 1u, [](Cpu&) -> uint32_t { return 77u; });
        register_dep_nt_routes(r.guest);
        CHECK(invoke(r, "kernel32.dll", "SetProcessDEPPolicy", {1u}).ret == 77u);
    }

    // ---- SetProcessDEPPolicy: invalid bits change nothing and leave the policy unlocked ----
    {
        Rig r;
        register_dep_nt_routes(r.guest);
        for (uint32_t bad : {2u, 4u, 8u, 0xFFFFFFFCu, 0x80000000u}) {
            const Outcome o = set_dep(r, bad);
            CHECK(o.ret == 0u && o.err == kErrInvalidParameter);
        }
        CHECK(get_dep(r).flags == 1u);
        CHECK(!r.mem.dep_optin_off);
        const Outcome ok = set_dep(r, 1u);
        CHECK(ok.ret == 1u && ok.err == 0u);
    }

    // ---- SetProcessDEPPolicy on a DEP-on process: the thunk bit can change, turning DEP off is refused, and the policy becomes permanent ----
    {
        Rig r;
        register_dep_nt_routes(r.guest);
        CHECK(set_dep(r, 0u).ret == 0u && set_dep(r, 0u).err == kErrAccessDenied);
        CHECK(get_dep(r).flags == 1u);
        const Outcome thunk = set_dep(r, 3u);
        CHECK(thunk.ret == 1u && thunk.err == 0u);
        CHECK(get_dep(r).flags == 3u && get_dep(r).permanent == 1u);
        // permanent: any change to the policy is refused, and the same policy is accepted
        const Outcome weaker = set_dep(r, 1u);
        CHECK(weaker.ret == 0u && weaker.err == kErrAccessDenied);
        CHECK(get_dep(r).flags == 3u);
        CHECK(set_dep(r, 3u).ret == 1u);
        CHECK(set_dep(r, 0u).ret == 0u && set_dep(r, 0u).err == kErrAccessDenied);
    }

    // ---- SetProcessDEPPolicy on an opted-out image: enabling is allowed and clears the memory opt-out ----
    {
        Rig r;
        r.mem.dep_optin_off = true;
        register_dep_nt_routes(r.guest);
        DepState before = get_dep(r);
        CHECK(before.ret == 1u && before.flags == 0u && before.permanent == 0u);
        const Outcome on = set_dep(r, 1u);
        CHECK(on.ret == 1u && on.err == 0u);
        CHECK(!r.mem.dep_optin_off);
        CHECK(get_dep(r).flags == 1u);
        CHECK(set_dep(r, 0u).ret == 0u && set_dep(r, 0u).err == kErrAccessDenied);
    }

    // ---- SetProcessDEPPolicy on an opted-out image: turning DEP off again keeps it off, and the lock still applies ----
    {
        Rig r;
        r.mem.dep_optin_off = true;
        register_dep_nt_routes(r.guest);
        const Outcome off = set_dep(r, 0u);
        CHECK(off.ret == 1u && off.err == 0u);
        CHECK(r.mem.dep_optin_off);
        CHECK(get_dep(r).flags == 0u);
        CHECK(set_dep(r, 1u).ret == 0u && set_dep(r, 1u).err == kErrAccessDenied);
        CHECK(r.mem.dep_optin_off);
    }

    // ---- GetProcessDEPPolicy: a handle other than the current process is refused and writes nothing ----
    {
        Rig r;
        register_dep_nt_routes(r.guest);
        const uint32_t flags = buf(r, 4u), permanent = buf(r, 4u);
        r.mem.w32(flags, kMarker);
        r.mem.w32(permanent, kMarker);
        const Outcome o = invoke(r, "kernel32.dll", "GetProcessDEPPolicy", {0x1234u, flags, permanent});
        CHECK(o.ret == 0u && o.err == kErrInvalidHandle);
        CHECK(r.mem.r32(flags) == kMarker && r.mem.r32(permanent) == kMarker);
    }

    // ---- GetProcessDEPPolicy: a NULL or unwritable output is refused and nothing is written ----
    {
        Rig r;
        register_dep_nt_routes(r.guest);
        const uint32_t flags = buf(r, 4u), permanent = buf(r, 4u);
        r.mem.w32(flags, kMarker);
        r.mem.w32(permanent, kMarker);
        const Outcome null_flags = invoke(r, "kernel32.dll", "GetProcessDEPPolicy", {kCurrent, 0u, permanent});
        CHECK(null_flags.ret == 0u && null_flags.err == kErrInvalidParameter);
        const Outcome null_perm = invoke(r, "kernel32.dll", "GetProcessDEPPolicy", {kCurrent, flags, 0u});
        CHECK(null_perm.ret == 0u && null_perm.err == kErrInvalidParameter);
        const Outcome bad_flags = invoke(r, "kernel32.dll", "GetProcessDEPPolicy", {kCurrent, kUnmapped, permanent});
        CHECK(bad_flags.ret == 0u && bad_flags.err == kErrInvalidParameter);
        // the flags output is writable but the permanent output is not: neither is written
        const Outcome bad_perm = invoke(r, "kernel32.dll", "GetProcessDEPPolicy", {kCurrent, flags, kUnmapped});
        CHECK(bad_perm.ret == 0u && bad_perm.err == kErrInvalidParameter);
        CHECK(r.mem.r32(flags) == kMarker && r.mem.r32(permanent) == kMarker);
    }

    // ---- GetProcessDEPPolicy: the reported flags and the permanent bool follow the policy ----
    {
        Rig r;
        register_dep_nt_routes(r.guest);
        DepState on = get_dep(r);
        CHECK(on.ret == 1u && on.err == 0u && on.flags == 1u && on.permanent == 0u);
        CHECK(set_exec(r, 0x8u | 0x1u).ret == 0u);
        DepState perm = get_dep(r);
        CHECK(perm.ret == 1u && perm.flags == 1u && perm.permanent == 1u);
    }

    // ---- NtSetInformationProcess: the handle, the class, the length and the pointer are checked in that order ----
    {
        Rig r;
        register_dep_nt_routes(r.guest);
        const uint32_t info = buf(r, 4u);
        r.mem.w32(info, 0x1u);
        CHECK(invoke(r, "ntdll.dll", "NtSetInformationProcess", {0x1234u, 0x22u, info, 4u}).ret == kStatusInvalidHandle);
        CHECK(invoke(r, "ntdll.dll", "NtSetInformationProcess", {0u, 0x22u, info, 4u}).ret == kStatusInvalidHandle);
        CHECK(invoke(r, "ntdll.dll", "NtSetInformationProcess", {0x1234u, 0x1u, 0u, 0u}).ret == kStatusInvalidHandle);
        CHECK(invoke(r, "ntdll.dll", "NtSetInformationProcess", {kCurrent, 0x1u, info, 4u}).ret == kStatusNotImpl);
        CHECK(invoke(r, "ntdll.dll", "NtSetInformationProcess", {kCurrent, 0x21u, info, 4u}).ret == kStatusNotImpl);
        CHECK(invoke(r, "ntdll.dll", "NtSetInformationProcess", {kCurrent, 0x23u, 0u, 0u}).ret == kStatusNotImpl);
        CHECK(invoke(r, "ntdll.dll", "NtSetInformationProcess", {kCurrent, 0x22u, info, 0u}).ret == kStatusInfoLength);
        CHECK(invoke(r, "ntdll.dll", "NtSetInformationProcess", {kCurrent, 0x22u, info, 3u}).ret == kStatusInfoLength);
        CHECK(invoke(r, "ntdll.dll", "NtSetInformationProcess", {kCurrent, 0x22u, info, 8u}).ret == kStatusInfoLength);
        CHECK(invoke(r, "ntdll.dll", "NtSetInformationProcess", {kCurrent, 0x22u, 0u, 4u}).ret == kStatusAccessViolation);
        CHECK(invoke(r, "ntdll.dll", "NtSetInformationProcess", {kCurrent, 0x22u, kUnmapped, 4u}).ret == kStatusAccessViolation);
        CHECK(get_dep(r).flags == 1u);
    }

    // ---- NtSetInformationProcess: invalid values are refused and change nothing ----
    {
        Rig r;
        register_dep_nt_routes(r.guest);
        CHECK(set_exec(r, 0x3u).ret == kStatusInvalidParameter);
        CHECK(set_exec(r, 0x7u | 0x2u).ret == kStatusInvalidParameter);
        CHECK(set_exec(r, 0x80u).ret == kStatusInvalidParameter);
        CHECK(set_exec(r, 0x41u | 0x80u).ret == kStatusInvalidParameter);
        CHECK(set_exec(r, 0x80000000u).ret == kStatusInvalidParameter);
        CHECK(get_dep(r).flags == 1u);
        CHECK(!r.mem.dep_optin_off);
    }

    // ---- NtSetInformationProcess: DEP on and off, the thunk bit, and the reserved bits 0x10 and 0x20 ----
    {
        Rig r;
        register_dep_nt_routes(r.guest);
        CHECK(set_exec(r, 0x2u).ret == 0u);
        CHECK(r.mem.dep_optin_off && get_dep(r).flags == 0u);
        CHECK(set_exec(r, 0x1u).ret == 0u);
        CHECK(!r.mem.dep_optin_off && get_dep(r).flags == 1u);
        CHECK(set_exec(r, 0x5u).ret == 0u && get_dep(r).flags == 3u);
        CHECK(set_exec(r, 0x4u).ret == 0u && get_dep(r).flags == 3u);
        CHECK(set_exec(r, 0x0u).ret == 0u && get_dep(r).flags == 1u);
        CHECK(set_exec(r, 0x5u).ret == 0u && get_dep(r).flags == 3u);
        CHECK(set_exec(r, 0x10u).ret == 0u && get_dep(r).flags == 1u);
        CHECK(set_exec(r, 0x5u).ret == 0u && get_dep(r).flags == 3u);
        CHECK(set_exec(r, 0x20u).ret == 0u && get_dep(r).flags == 1u);
        CHECK(set_exec(r, 0x5u).ret == 0u && get_dep(r).flags == 3u);
        CHECK(set_exec(r, 0x40u).ret == 0u && get_dep(r).flags == 1u);
        CHECK(set_exec(r, 0x45u).ret == 0u && get_dep(r).flags == 3u);
    }

    // ---- SetProcessDEPPolicy makes the policy permanent, so NtSetInformationProcess cannot turn DEP off afterwards ----
    {
        Rig r;
        r.mem.dep_optin_off = true;
        register_dep_nt_routes(r.guest);
        CHECK(set_dep(r, 1u).ret == 1u);
        CHECK(get_dep(r).flags == 1u && get_dep(r).permanent == 1u);
        CHECK(!r.mem.dep_optin_off);
        CHECK(set_exec(r, 0x2u).ret == kStatusAccessDenied);
        CHECK(get_dep(r).flags == 1u && !r.mem.dep_optin_off);
    }

    // ---- permanence: once set, the policy cannot change through either route, and a repeat of it is accepted ----
    {
        Rig r;
        register_dep_nt_routes(r.guest);
        CHECK(set_exec(r, 0x8u | 0x1u).ret == 0u);
        CHECK(get_dep(r).permanent == 1u);
        const Outcome off = set_exec(r, 0x2u);
        CHECK(off.ret == kStatusAccessDenied);
        CHECK(get_dep(r).flags == 1u && !r.mem.dep_optin_off);
        CHECK(set_exec(r, 0x1u | 0x4u).ret == kStatusAccessDenied);
        CHECK(get_dep(r).flags == 1u);
        CHECK(set_exec(r, 0x1u).ret == 0u);
        CHECK(set_exec(r, 0x8u | 0x1u).ret == 0u);
        CHECK(set_dep(r, 0u).ret == 0u && set_dep(r, 0u).err == kErrAccessDenied);
        CHECK(set_dep(r, 1u).ret == 1u && set_dep(r, 1u).err == 0u);
        CHECK(set_dep(r, 3u).ret == 0u && set_dep(r, 3u).err == kErrAccessDenied);
        CHECK(get_dep(r).flags == 1u);
    }

    // ---- permanence on a process that turned DEP off: DEP cannot come back on ----
    {
        Rig r;
        register_dep_nt_routes(r.guest);
        CHECK(set_exec(r, 0x2u | 0x8u).ret == 0u);
        CHECK(get_dep(r).flags == 0u && get_dep(r).permanent == 1u);
        CHECK(set_exec(r, 0x1u).ret == kStatusAccessDenied);
        CHECK(set_dep(r, 1u).ret == 0u && set_dep(r, 1u).err == kErrAccessDenied);
        CHECK(get_dep(r).flags == 0u && r.mem.dep_optin_off);
    }

    // ---- the 17 stubs: STATUS_NOT_IMPLEMENTED, the PHANDLE cleared when writable, nothing else written ----
    for (const Stub& s : stubs) {
        Rig r;
        register_dep_nt_routes(r.guest);

        // a writable output: the PHANDLE is cleared, and a non-handle buffer is left as it was
        const uint32_t out = buf(r, 4u);
        r.mem.w32(out, kMarker);
        const Outcome writable_call = invoke(r, "ntdll.dll", s.name, stub_args(s, out));
        CHECK(writable_call.ret == kStatusNotImpl);
        CHECK(r.mem.r32(out) == (s.handle_arg >= 0 ? 0u : kMarker));

        // a NULL output and an unmapped output: the status is returned and nothing faults
        CHECK(invoke(r, "ntdll.dll", s.name, stub_args(s, 0u)).ret == kStatusNotImpl);
        CHECK(invoke(r, "ntdll.dll", s.name, stub_args(s, kUnmapped)).ret == kStatusNotImpl);
    }

    std::printf("x86-dep-nt-routes: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
