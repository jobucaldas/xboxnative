// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for the legacy Steam2 steam.dll routes (x86_steam2_routes.h, issue #563) and the bounded D3D9 mode and
// CheckDeviceType trace helpers (x86_d3d9.h). The routes run against the guest loader: an unstaged launch binds nothing, a staged
// launch exports the three CDECL routes, every output pointer is validated, and a second call changes nothing. The D3D9 COM wiring
// is Windows-only, so only the trace formatting and its cap are checked here.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>
#include "../host/x86/x86_steam2_routes.h"
#include "../host/x86/x86_d3d9.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

constexpr uint32_t kSentinel = 0xdeadbeefu;
constexpr uint32_t kStack = 0x2f000;
constexpr uint32_t kUnmapped = 0x40000000u, kReadOnly = 0x50000u;
constexpr uint32_t kErrModNotFound = 126u;
constexpr uint32_t kAppId = 7010u, kOtherAppId = 9999u;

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
        mem.map(kReadOnly, 0x1000, PROT_R);
        guest.cur_teb = 0x1000;
        cpu.reg[ESP] = kStack;
        cpu.fs_base = 0x1000;
    }
};

struct Outcome { uint32_t ret; uint32_t err; };

// Calls dll!name with the dwords `args`. The dword just past the arguments must survive the call.
static Outcome invoke(Rig& r, const char* dll, const char* name, std::initializer_list<uint32_t> args) {
    auto it = r.reg.map.find({std::string(dll), Registry::key_sym(name)});
    CHECK(it != r.reg.map.end());
    if (it == r.reg.map.end()) return Outcome{0u, 0u};
    CHECK(args.size() == it->second.argc);
    const uint32_t esp = r.cpu.reg[ESP];
    uint32_t index = 0;
    for (uint32_t v : args) r.mem.w32(esp + 4u + 4u * index++, v);
    r.mem.w32(esp + 4u + 4u * it->second.argc, kSentinel);
    r.mem.w32(r.cpu.fs_base + 0x34u, 0u);
    const uint32_t ret = it->second.fn(r.cpu);
    CHECK(r.mem.r32(esp + 4u + 4u * it->second.argc) == kSentinel);
    return Outcome{ret, r.mem.r32(r.cpu.fs_base + 0x34u)};
}

static uint32_t buf(Rig& r, uint32_t bytes) {
    const uint32_t p = r.guest.heap.alloc(bytes);
    const std::vector<uint8_t> zero(bytes, 0u);
    r.mem.write_bytes(p, zero.data(), bytes);
    return p;
}

static void fill(Rig& r, uint32_t addr, uint32_t bytes, uint8_t value) {
    for (uint32_t i = 0; i < bytes; ++i) r.mem.w8(addr + i, value);
}

static bool all_bytes(Rig& r, uint32_t addr, uint32_t bytes, uint8_t value) {
    for (uint32_t i = 0; i < bytes; ++i) {
        if (r.mem.r8(addr + i) != value) return false;
    }
    return true;
}

static uint32_t put_ansi(Rig& r, const char* s) {
    const uint32_t p = buf(r, 64u);
    r.mem.write_bytes(p, s, static_cast<uint32_t>(std::strlen(s) + 1u));
    return p;
}

static uint32_t proc_address(Rig& r, uint32_t module, const char* name) {
    return invoke(r, "kernel32.dll", "GetProcAddress", {module, put_ansi(r, name)}).ret;
}

static size_t steam_route_count(const Registry& reg) {
    size_t n = 0;
    for (const auto& kv : reg.map) if (kv.first.first == "steam.dll") ++n;
    return n;
}

// No Steam client staged: nothing is bound and the loader refuses steam.dll with ERROR_MOD_NOT_FOUND.
static void unstaged() {
    Rig r;
    r.guest.register_all();
    r.guest.steam_registry = SteamClientRegistry{};
    register_steam2_routes(r.guest);
    CHECK(steam_route_count(r.reg) == 0u);
    CHECK(!r.guest.registry_serves("steam.dll"));
    const Outcome lib = invoke(r, "kernel32.dll", "LoadLibraryA", {put_ansi(r, "steam.dll")});
    CHECK(lib.ret == 0u);
    CHECK(lib.err == kErrModNotFound);
}

// A staged client with appid 7010: the three exports resolve and answer for that app.
static void staged() {
    Rig r;
    r.guest.register_all();
    r.guest.steam_registry = SteamClientRegistry{7u, "steamclient.dll", kAppId};
    register_steam2_routes(r.guest);
    CHECK(steam_route_count(r.reg) == 3u);
    CHECK(r.guest.registry_serves("steam.dll"));

    const Outcome lib = invoke(r, "kernel32.dll", "LoadLibraryA", {put_ansi(r, "steam.dll")});
    CHECK(lib.ret != 0u);
    const uint32_t module = lib.ret;
    CHECK(proc_address(r, module, "SteamStartup") != 0u);
    CHECK(proc_address(r, module, "SteamIsAppSubscribed") != 0u);
    CHECK(proc_address(r, module, "SteamCleanup") != 0u);

    // SteamStartup zeroes the TSteamError it is given. A null pError is allowed, and bad pointers fail.
    const uint32_t err = buf(r, 16u);
    fill(r, err, 16u, 0xABu);
    CHECK(invoke(r, "steam.dll", "SteamStartup", {0u, err}).ret == 1u);
    CHECK(all_bytes(r, err, 16u, 0u));
    CHECK(invoke(r, "steam.dll", "SteamStartup", {0u, 0u}).ret == 1u);
    CHECK(invoke(r, "steam.dll", "SteamStartup", {0u, kUnmapped}).ret == 0u);
    CHECK(invoke(r, "steam.dll", "SteamStartup", {0u, kReadOnly}).ret == 0u);
    CHECK(invoke(r, "steam.dll", "SteamStartup", {0u, 0xFFFFFFF8u}).ret == 0u);

    // SteamIsAppSubscribed answers 1 for the staged appid and 0 for another, and is never pending.
    const uint32_t sub = buf(r, 4u), pend = buf(r, 4u), err2 = buf(r, 16u);
    r.mem.w32(sub, 0xFFFFFFFFu);
    r.mem.w32(pend, 0xFFFFFFFFu);
    fill(r, err2, 16u, 0xABu);
    const Outcome yes = invoke(r, "steam.dll", "SteamIsAppSubscribed", {kAppId, sub, pend, err2});
    CHECK(yes.ret == 1u);
    CHECK(r.mem.r32(sub) == 1u);
    CHECK(r.mem.r32(pend) == 0u);
    CHECK(all_bytes(r, err2, 16u, 0u));
    const Outcome no = invoke(r, "steam.dll", "SteamIsAppSubscribed", {kOtherAppId, sub, pend, err2});
    CHECK(no.ret == 1u);
    CHECK(r.mem.r32(sub) == 0u);
    CHECK(r.mem.r32(pend) == 0u);
    CHECK(invoke(r, "steam.dll", "SteamIsAppSubscribed", {kAppId, sub, pend, 0u}).ret == 1u);
    CHECK(r.mem.r32(sub) == 1u);

    // Invalid outputs fail with 0, clear the trailing 12 bytes of pError and set its error dword to 1 when writable.
    r.mem.w32(sub, 0x55u);
    fill(r, err2, 16u, 0xCDu);
    CHECK(invoke(r, "steam.dll", "SteamIsAppSubscribed", {kAppId, 0u, pend, err2}).ret == 0u);
    CHECK(r.mem.r32(err2) == 1u);
    CHECK(all_bytes(r, err2 + 4u, 12u, 0u));
    CHECK(invoke(r, "steam.dll", "SteamIsAppSubscribed", {kAppId, kUnmapped, pend, err2}).ret == 0u);
    CHECK(invoke(r, "steam.dll", "SteamIsAppSubscribed", {kAppId, sub, kReadOnly, err2}).ret == 0u);
    CHECK(invoke(r, "steam.dll", "SteamIsAppSubscribed", {kAppId, sub, pend, kReadOnly}).ret == 0u);
    CHECK(invoke(r, "steam.dll", "SteamIsAppSubscribed", {kAppId, 0xFFFFFFFEu, pend, err2}).ret == 0u);
    CHECK(invoke(r, "steam.dll", "SteamIsAppSubscribed", {kAppId, sub, pend, 0xFFFFFFF8u}).ret == 0u);
    CHECK(r.mem.r32(sub) == 0x55u);

    // SteamCleanup zeroes a writable pError and refuses an unwritable or wrapping one.
    fill(r, err, 16u, 0xABu);
    CHECK(invoke(r, "steam.dll", "SteamCleanup", {err}).ret == 1u);
    CHECK(all_bytes(r, err, 16u, 0u));
    CHECK(invoke(r, "steam.dll", "SteamCleanup", {0u}).ret == 1u);
    CHECK(invoke(r, "steam.dll", "SteamCleanup", {kUnmapped}).ret == 0u);
    CHECK(invoke(r, "steam.dll", "SteamCleanup", {kReadOnly}).ret == 0u);
    CHECK(invoke(r, "steam.dll", "SteamCleanup", {0xFFFFFFF8u}).ret == 0u);

    CHECK(invoke(r, "kernel32.dll", "FreeLibrary", {module}).ret == 1u);

    // A second call binds nothing new.
    const size_t before = steam_route_count(r.reg);
    register_steam2_routes(r.guest);
    CHECK(steam_route_count(r.reg) == before);
}

// A name bound earlier is kept, and the other two are still added.
static void keeps_earlier_binding() {
    Rig r;
    r.reg.add("steam.dll", "SteamCleanup", Conv::Cdecl, 1u, [](Cpu&) -> uint32_t { return 77u; });
    r.guest.steam_registry = SteamClientRegistry{7u, "steamclient.dll", kAppId};
    register_steam2_routes(r.guest);
    CHECK(steam_route_count(r.reg) == 3u);
    CHECK(invoke(r, "steam.dll", "SteamCleanup", {0u}).ret == 77u);
}

// A two-argument caller sets no appid (0), so SteamIsAppSubscribed fails closed.
static void legacy_two_argument_caller() {
    set_steam_client_registry(7u, "steamclient.dll");
    {
        Rig r;
        r.guest.register_all();
        CHECK(r.guest.steam_registry.appid == 0u);
        CHECK(steam_route_count(r.reg) == 3u);
        const uint32_t sub = buf(r, 4u), pend = buf(r, 4u);
        const Outcome o = invoke(r, "steam.dll", "SteamIsAppSubscribed", {kOtherAppId, sub, pend, 0u});
        CHECK(o.ret == 1u);
        CHECK(r.mem.r32(sub) == 0u);
        CHECK(r.mem.r32(pend) == 0u);
        const Outcome z = invoke(r, "steam.dll", "SteamIsAppSubscribed", {0u, sub, pend, 0u});
        CHECK(z.ret == 1u);
        CHECK(r.mem.r32(sub) == 0u);
        CHECK(r.mem.r32(pend) == 0u);
    }
    set_steam_client_registry(0u, "");
}

// Guest::register_all() wires steam.dll automatically when staged and leaves it unbound when unstaged.
static void register_all_wiring() {
    set_steam_client_registry(7u, "steamclient.dll", kAppId);
    {
        Rig r;
        r.guest.register_all();
        CHECK(steam_route_count(r.reg) == 3u);
        CHECK(r.guest.registry_serves("steam.dll"));
        const Outcome lib = invoke(r, "kernel32.dll", "LoadLibraryA", {put_ansi(r, "steam.dll")});
        CHECK(lib.ret != 0u);
        const uint32_t sub = buf(r, 4u), pend = buf(r, 4u);
        CHECK(invoke(r, "steam.dll", "SteamIsAppSubscribed", {kAppId, sub, pend, 0u}).ret == 1u);
        CHECK(r.mem.r32(sub) == 1u && r.mem.r32(pend) == 0u);
    }
    set_steam_client_registry(0u, "");
    {
        Rig r;
        r.guest.register_all();
        CHECK(steam_route_count(r.reg) == 0u);
        CHECK(!r.guest.registry_serves("steam.dll"));
        const Outcome lib = invoke(r, "kernel32.dll", "LoadLibraryA", {put_ansi(r, "steam.dll")});
        CHECK(lib.ret == 0u && lib.err == kErrModNotFound);
    }
}

// Trace helpers: the first 64 lines of each counter emit with the exact format, and later calls stay silent.
static void d3d9_trace() {
    uint32_t mode_traces = 0u;
    std::vector<std::string> mode_lines;
    for (uint32_t i = 0; i < 100u; ++i) {
        if (d3d9_trace_admit(mode_traces)) mode_lines.push_back(d3d9_mode_count_trace(0u, 21u, 4u));
    }
    CHECK(mode_lines.size() == kD3d9TraceCap);
    CHECK(mode_traces == kD3d9TraceCap);
    CHECK(mode_lines.front() == "D3D9 GetAdapterModeCount adapter=0 fmt=21 -> 4");
    CHECK(mode_lines.back() == "D3D9 GetAdapterModeCount adapter=0 fmt=21 -> 4");

    // CheckDeviceType has its own counter, so a long mode loop does not silence it.
    uint32_t check_traces = 0u;
    std::vector<std::string> check_lines;
    for (uint32_t i = 0; i < 100u; ++i) {
        if (d3d9_trace_admit(check_traces)) check_lines.push_back(d3d9_check_device_type_trace(0u, 1u, 21u, 22u, 1u, 0u));
    }
    CHECK(check_lines.size() == kD3d9TraceCap);
    CHECK(check_lines.front() == "D3D9 CheckDeviceType adapter=0 type=1 afmt=21 bfmt=22 win=1 -> 0x00000000");
    CHECK(d3d9_check_device_type_trace(0u, 1u, 21u, 22u, 0u, 0x80004005u) ==
          "D3D9 CheckDeviceType adapter=0 type=1 afmt=21 bfmt=22 win=0 -> 0x80004005");
}

int main() {
    unstaged();
    staged();
    keeps_earlier_binding();
    legacy_two_argument_caller();
    register_all_wiring();
    d3d9_trace();
    std::printf("STEAM2 ROUTES checks=%d failures=%d\n", checks, failures);
    return failures ? 1 : 0;
}
