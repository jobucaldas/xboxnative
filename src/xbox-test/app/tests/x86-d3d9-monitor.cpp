// SPDX-License-Identifier: GPL-3.0-or-later
// Focused contract test for the IDirect3D9 GetAdapterMonitor guest handle. It checks the pure helper in
// host/x86/x86_d3d9.h and that GetMonitorInfoA, registered by Guest::register_all(), accepts the same handle.
// The COM binding itself is Windows-only and is covered by the Wine contract test (x86-d3d9.cpp).
#include <cstdio>
#include <functional>
#include <string>
#include <vector>
#include "../host/x86/x86_u32_tail.h"
#include "../host/x86/x86_d3d9.h"

using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

int main() {
    CHECK(kD3d9PrimaryMonitor == 0xCE000001u);
    CHECK(d3d9_guest_monitor_handle(true) == 0xCE000001u);
    CHECK(d3d9_guest_monitor_handle(false) == 0u);
    CHECK(d3d9_adapter_monitor_handle(false, 0, 1) == 0xCE000001u);
    CHECK(d3d9_adapter_monitor_handle(false, 99, 1) == 0u);
    CHECK(d3d9_adapter_monitor_handle(false, 0, 0) == 0u);
    CHECK(d3d9_adapter_monitor_handle(true, 0, 0) == 0xCE000001u);

    CHECK(d3d9_enum_mode_trace(0, 21, 3, 0, 1280, 720, 60) == "D3D9 EnumAdapterModes adapter=0 fmt=21 index=3 -> 0x00000000 mode=1280x720@60Hz");
    CHECK(d3d9_multisample_trace(0, 1, 21, 1, 2, 0x80004001u) == "D3D9 CheckDeviceMultiSampleType adapter=0 type=1 fmt=21 win=1 ms=2 -> 0x80004001");
    CHECK(d3d9_depth_match_trace(0, 1, 21, 22, 25, 0) == "D3D9 CheckDepthStencilMatch adapter=0 type=1 afmt=21 rtfmt=22 dsfmt=25 -> 0x00000000");
    CHECK(d3d9_monitor_trace(0, 0xCE000001u) == "D3D9 GetAdapterMonitor adapter=0 -> 0xce000001");
    CHECK(d3d9_create_device_trace(false, 0, 1, 0x1234u, 0x20u, 64, 64, 21, 1, 0, 1, 1, 0, 0, 0, 0, 0, 0) == "D3D9 CreateDevice adapter=0 type=1 focus=0x00001234 flags=0x00000020 size=64x64 fmt=21 count=1 ms=0 swap=1 win=1 autods=0 dsfmt=0 ppflags=0x00000000 hz=0 interval=0 -> 0x00000000");
    CHECK(d3d9_create_device_trace(true, 0, 1, 0, 0, 64, 64, 21, 1, 0, 1, 1, 0, 0, 0, 0, 0, 0).rfind("D3D9 CreateDeviceEx ", 0) == 0);

    // Each category stops emitting after kD3d9TraceCap lines and spends its cap only on lines it emits.
    Memory trace_mem; ThunkTable trace_table; Cpu trace_cpu(trace_mem, trace_table);
    std::vector<std::string> lines;
    std::function<void(const std::string&)> sink = [&](const std::string& s) { lines.push_back(s); };
    auto capped = [&](auto line) {
        uint32_t emitted = 0; lines.clear();
        for (uint32_t i = 0; i < kD3d9TraceCap + 5; ++i) d3d9_trace(trace_cpu, sink, emitted, line);
        return lines.size() == kD3d9TraceCap && emitted == kD3d9TraceCap;
    };
    CHECK(capped([] { return d3d9_enum_mode_trace(0, 21, 0, 0, 640, 480, 60); }));
    CHECK(capped([] { return d3d9_multisample_trace(0, 1, 21, 1, 0, 0); }));
    CHECK(capped([] { return d3d9_depth_match_trace(0, 1, 21, 22, 25, 0); }));
    CHECK(capped([] { return d3d9_monitor_trace(0, kD3d9PrimaryMonitor); }));
    CHECK(capped([] { return d3d9_create_device_trace(false, 0, 1, 0, 0, 64, 64, 21, 1, 0, 1, 1, 0, 0, 0, 0, 0, 0); }));

    // Shader blob length: END is the exact token, a comment payload is skipped whole, SM 1.x operands and def
    // constants are stepped over, and a blob with no END inside the scan window faults as Unsupported.
    auto put = [](Memory& m, uint32_t at, std::initializer_list<uint32_t> words) { for (uint32_t w : words) { m.w32(at, w); at += 4; } };
    auto unsupported = [](Cpu& cpu, uint32_t address) {
        try { d3d9_shader_bytes(cpu, address); } catch (const Fault& f) { return f.kind == FaultKind::Unsupported; }
        return false;
    };
    Memory blob_mem; blob_mem.map(0x10000, 0x1000, PROT_R | PROT_W);
    ThunkTable blob_table; Cpu blob_cpu(blob_mem, blob_table);
    put(blob_mem, 0x10000, {0xFFFE0200u, 0x0200001Fu, 0x80000000u, 0x900F0000u, 0x02000001u, 0xC00F0000u, 0x90E40000u, 0x0000FFFFu});
    CHECK(d3d9_shader_bytes(blob_cpu, 0x10000) == 32);
    put(blob_mem, 0x10100, {0xFFFE0200u, 0x0001FFFEu, 0x0000FFFFu, 0x02000001u, 0xC00F0000u, 0x90E40000u, 0x0000FFFFu});
    CHECK(d3d9_shader_bytes(blob_cpu, 0x10100) == 28);
    put(blob_mem, 0x10200, {0xFFFE0101u, 0x05000051u, 0xA00F0000u, 0x3F7FFFFFu, 0x0000FFFFu, 0x3F7FFFFEu, 0x00000000u, 0x0000FFFFu});
    CHECK(d3d9_shader_bytes(blob_cpu, 0x10200) == 32);
    put(blob_mem, 0x10300, {0xFFFE0101u, 0x02000001u, 0xC00F0000u, 0x80000051u, 0x0000FFFFu});
    CHECK(d3d9_shader_bytes(blob_cpu, 0x10300) == 20);
    Memory scan_mem; scan_mem.map(0x10000, 0x120000, PROT_R | PROT_W);
    ThunkTable scan_table; Cpu scan_cpu(scan_mem, scan_table);
    scan_mem.w32(0x10000, 0xFFFE0200u);
    CHECK(unsupported(scan_cpu, 0x10000));
    Memory comment_mem; comment_mem.map(0x10000, 0x120000, PROT_R | PROT_W);
    ThunkTable comment_table; Cpu comment_cpu(comment_mem, comment_table);
    comment_mem.w32(0x10000, 0xFFFE0200u);
    comment_mem.w32(0x10000 + (kD3d9ShaderScanWords - 4) * 4, 0x7FFFFFFEu);
    CHECK(unsupported(comment_cpu, 0x10000));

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
