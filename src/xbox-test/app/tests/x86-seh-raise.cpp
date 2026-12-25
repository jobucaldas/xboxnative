// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device run of one PE32 fixture through the interpreter and the guest OS surface;
// prints its stdout and fault text. Usage: x86-seh-raise <fixture.exe>
#include <cstdio>
#include <fstream>
#include <iterator>
#include "../host/x86/x86_play.h"
using namespace x86;
int main(int argc, char** argv) {
    if (argc != 2) { std::puts("usage: x86-seh-raise <fixture.exe>"); return 2; }
    std::ifstream in(argv[1], std::ios::binary);
    std::vector<uint8_t> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Memory mem; ThunkTable table; Host host; Registry reg;
    Guest guest(mem, host, reg);
    guest.exe_path = "fixture.exe"; guest.cmdline = guest.exe_path;
    guest.register_all();
    Image img = load_pe32(mem, table, reg, file);
    guest.image_base = img.base; guest.exe_tls = img.tls;
    guest.add_module("fixture.exe", img.base);
    map_thunk_page(mem, table);
    Cpu cpu(mem, table);
    init_process(mem, cpu, img);
    std::string fault;
    try { run_entry(cpu, img); } catch (const Fault& f) { fault = f.what(); }
    fwrite(host.out.data(), 1, host.out.size(), stdout);
    if (!fault.empty()) std::printf("fault: %s\n", fault.c_str());
    std::printf("exit=%u exited=%d\n", cpu.exit_code, cpu.exited ? 1 : 0);
    return 0;
}
