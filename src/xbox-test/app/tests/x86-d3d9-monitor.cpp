// SPDX-License-Identifier: GPL-3.0-or-later
// Focused contract test for the IDirect3D9 GetAdapterMonitor guest handle. It checks the pure helper in
// host/x86/x86_d3d9.h and that GetMonitorInfoA, registered by Guest::register_all(), accepts the same handle.
// The COM binding itself is Windows-only and is covered by the Wine contract test (x86-d3d9.cpp).
#include <cstdio>
#include "../host/x86/x86_u32_tail.h"
#include "../host/x86/x86_d3d9.h"

using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

int main() {
    CHECK(kD3d9PrimaryMonitor == 0xCE000001u);
    CHECK(d3d9_guest_monitor_handle(true) == 0xCE000001u);
    CHECK(d3d9_guest_monitor_handle(false) == 0u);

    Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X); mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    ThunkTable table; Host host; Registry reg; Guest guest(mem, host, reg); guest.cur_teb = 0x1000;
    guest.register_all();
    Cpu cpu(mem, table); cpu.reg[ESP] = 0x2f000; cpu.fs_base = 0x1000;
    // GetMonitorInfoA(HMONITOR, LPMONITORINFO) is stdcall with 2 arguments.
    auto monitor_info = [&](uint32_t monitor, uint32_t info) -> uint32_t {
        auto it = reg.map.find({"user32.dll", Registry::key_sym("GetMonitorInfoA")}); CHECK(it != reg.map.end());
        if (it == reg.map.end()) return 0;
        mem.w32(cpu.reg[ESP] + 4, monitor); mem.w32(cpu.reg[ESP] + 8, info);
        mem.w32(cpu.fs_base + 0x34, 0);
        return it->second.fn(cpu);
    };
    const uint32_t info = 0x10000;
    mem.w32(info, 40);
    CHECK(monitor_info(d3d9_guest_monitor_handle(true), info) == 1 && mem.r32(cpu.fs_base + 0x34) == 0);
    CHECK(mem.r32(info + 12) == 1280 && mem.r32(info + 36) == 1);
    CHECK(monitor_info(d3d9_guest_monitor_handle(false), info) == 0 && mem.r32(cpu.fs_base + 0x34) == 1461);

    std::printf("x86-d3d9-monitor: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
