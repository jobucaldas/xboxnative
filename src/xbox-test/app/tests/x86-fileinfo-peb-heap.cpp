// SPDX-License-Identifier: GPL-3.0-or-later
// GetFileInformationByHandle (52-byte BY_HANDLE_FILE_INFORMATION and its errors), GetVolumeInformationW/A (one fixed NTFS
// volume), PEB.ProcessParameters (+0x10, set before any DllMain) and the non-contiguous guest heap arena (it skips pages
// something else mapped, and never coalesces free blocks across the gap). Offline: no donor files or i686 toolchain.
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>
#include "../host/x86/x86_guest.h"
#include "../host/x86/x86_play.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

namespace {
constexpr uint32_t kReadOnly = 0x40000, kPageEnd = 0x51000, kUnmapped = 0x90000;

// A PE32 image: RWX .text (RVA 0x1000, file 0x200) and read-only .rdata (RVA 0x2000, file 0x400). A DLL exports `export_fn`
// from a stub at RVA 0x1040; an exe imports `import_fn` from `import_dll`. Loads at its preferred base, so it needs no fixups.
std::vector<uint8_t> make_pe(uint32_t base, bool dll, const std::vector<uint8_t>& code, const std::string& self,
                             const std::string& export_fn, const std::string& import_dll, const std::string& import_fn) {
    std::vector<uint8_t> f(0x600, 0);
    auto put = [&f](size_t at, uint32_t v, int n) { for (int i = 0; i < n; ++i) f[at + i] = uint8_t(v >> (8 * i)); };
    auto str = [&f](size_t at, const std::string& s) { std::memcpy(&f[at], s.c_str(), s.size() + 1); };
    put(0, 0x5a4d, 2); put(0x3c, 0x80, 4);
    put(0x80, 0x4550, 4); put(0x84, 0x14c, 2); put(0x86, 2, 2); put(0x94, 224, 2); put(0x96, dll ? 0x2102 : 0x0102, 2);
    const size_t opt = 0x98;
    put(opt, 0x10b, 2); put(opt + 16, 0x1000, 4);
    put(opt + 28, base, 4); put(opt + 32, 0x1000, 4); put(opt + 36, 0x200, 4);
    put(opt + 56, 0x3000, 4); put(opt + 60, 0x200, 4); put(opt + 92, 16, 4);
    if (dll) { put(opt + 96, 0x2000, 4); put(opt + 100, 0x30, 4); }
    if (!import_dll.empty()) { put(opt + 104, 0x2100, 4); put(opt + 108, 0x28, 4); }
    const size_t sec = opt + 224;
    std::memcpy(&f[sec], ".text", 5); put(sec + 8, 0x100, 4); put(sec + 12, 0x1000, 4);
    put(sec + 16, 0x200, 4); put(sec + 20, 0x200, 4); put(sec + 36, 0xE0000020u, 4);
    std::memcpy(&f[sec + 40], ".rdata", 6); put(sec + 40 + 8, 0x200, 4); put(sec + 40 + 12, 0x2000, 4);
    put(sec + 40 + 16, 0x200, 4); put(sec + 40 + 20, 0x400, 4); put(sec + 40 + 36, 0x40000040u, 4);
    const size_t t = 0x200, d = 0x400;
    std::memcpy(&f[t], code.data(), code.size());
    f[t + 0x40] = 0x31; f[t + 0x41] = 0xC0; f[t + 0x42] = 0xC3;  // xor eax,eax; ret
    if (dll) {
        put(d + 12, 0x2060, 4); put(d + 16, 1, 4); put(d + 20, 1, 4); put(d + 24, 1, 4);
        put(d + 28, 0x2030, 4); put(d + 32, 0x2034, 4); put(d + 36, 0x2038, 4);
        put(d + 0x30, 0x1040, 4); put(d + 0x34, 0x2070, 4); put(d + 0x38, 0, 2);
        str(d + 0x60, self); str(d + 0x70, export_fn);
    }
    if (!import_dll.empty()) {
        put(d + 0x100, 0x2140, 4); put(d + 0x100 + 12, 0x2190, 4); put(d + 0x100 + 16, 0x2148, 4);
        put(d + 0x140, 0x21A0, 4); put(d + 0x148, 0x21A0, 4);
        str(d + 0x190, import_dll); put(d + 0x1A0, 0, 2); str(d + 0x1A2, import_fn);
    }
    return f;
}

// Heap scenario: a 127 MiB run, a module at 0x10000000, then a 72 MiB request that cannot fit before it.
struct Gap {
    static constexpr uint32_t kRun = 0x07F00000, kModule = 0x10000000, kModuleSize = 0x20000, kBig = 0x04800000;
    Memory mem; GuestHeap heap{mem, 0x08000000u};
    uint32_t low = 0, big = 0;
    Gap() {
        heap.alloc(kRun);
        low = heap.alloc(0x10000);  // the run ends on this block, so no tail is left
        mem.map(kModule, kModuleSize, PROT_R | PROT_W);
        mem.w32(kModule, 0x5a4d); mem.w32(kModule + kModuleSize - 4, 0x4558);
        big = heap.alloc(kBig);
    }
    bool module_intact() { return mem.r32(kModule) == 0x5a4d && mem.r32(kModule + kModuleSize - 4) == 0x4558; }
    const GuestHeap::Block* block(uint32_t addr) const { for (const auto& b : heap.blocks) if (b.addr == addr) return &b; return nullptr; }
};
}  // namespace

int main() {
    set_steam_client_registry(1, "steamclient.dll");  // read by Guest at construction
    Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X); mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    mem.map(PEB_ADDR, 0x1000, PROT_R | PROT_W);
    mem.map(kReadOnly, 0x1000, PROT_R); mem.map(kPageEnd - 0x1000, 0x1000, PROT_R | PROT_W);
    ThunkTable table; Host host; Registry reg; Guest guest(mem, host, reg); guest.cur_teb = 0x1000;
    guest.exe_path = "C:\\app\\probe_img"; guest.cmdline = "probe_img -x";
    guest.register_all();
    Cpu cpu(mem, table); cpu.reg[ESP] = 0x2f000; cpu.fs_base = 0x1000;
    auto call = [&](const char* dll, const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
        auto it = reg.map.find({dll, Registry::key_sym(name)}); CHECK(it != reg.map.end());
        if (it == reg.map.end()) return 0xdeadbeefu;
        CHECK(it->second.argc == args.size());
        unsigned index = 0; for (uint32_t value : args) mem.w32(cpu.reg[ESP] + 4 + 4 * index++, value);
        mem.w32(cpu.fs_base + 0x34, 0);
        return it->second.fn(cpu);
    };
    auto error = [&]() { return mem.r32(cpu.fs_base + 0x34); };
    const char* k = "kernel32.dll";

    // GetFileInformationByHandle: a 52-byte BY_HANDLE_FILE_INFORMATION from the host's size and times
    {
        const uint32_t file = 0x50000007u, info = 0x7000; guest.file_handles[file] = 5;
        bool succeed = true, times = true;
        host.file_call = [&](Host::FileCall& q) {
            if (q.kind == Host::FileCall::Kind::Size) { q.succeeded = succeed; q.value = 0x1234; q.args[1] = 1; if (!succeed) q.error = 5; }
            if (q.kind == Host::FileCall::Kind::Time && times) { q.succeeded = true; q.data.resize(24); for (size_t i = 0; i < 24; ++i) q.data[i] = uint8_t(0x10 + i); }
        };
        for (uint32_t i = 0; i < 64; i += 4) mem.w32(info + i, 0x5a5a5a5a);
        CHECK(call(k, "GetFileInformationByHandle", {file, info}) == 1 && error() == 0);
        CHECK(mem.r32(info) == 0x80);  // FILE_ATTRIBUTE_NORMAL
        for (uint32_t i = 0; i < 24; ++i) CHECK(mem.r8(info + 4 + i) == 0x10 + i);  // creation, access, write
        CHECK(mem.r32(info + 28) == 0x12345678u && mem.r32(info + 32) == 1 && mem.r32(info + 36) == 0x1234);  // serial, size high, size low
        CHECK(mem.r32(info + 40) == 1 && mem.r32(info + 44) == 0 && mem.r32(info + 48) == file);  // links, file index high, low
        CHECK(mem.r32(info + 52) == 0x5a5a5a5a);  // nothing past the 52 bytes
        times = false;  // the times are best effort: a host that cannot answer them leaves zeros
        CHECK(call(k, "GetFileInformationByHandle", {file, info}) == 1 && mem.r32(info + 4) == 0 && mem.r32(info + 36) == 0x1234);
        times = true;
        CHECK(call(k, "GetFileInformationByHandle", {0x6666, info}) == 0 && error() == 6);
        for (uint32_t console : {Host::H_STDIN, Host::H_STDOUT, Host::H_STDERR}) CHECK(call(k, "GetFileInformationByHandle", {console, info}) == 0 && error() == 1);
        CHECK(call(k, "GetFileInformationByHandle", {file, 0}) == 0 && error() == 998);
        CHECK(call(k, "GetFileInformationByHandle", {file, kReadOnly}) == 0 && error() == 998);
        CHECK(call(k, "GetFileInformationByHandle", {file, kUnmapped}) == 0 && error() == 998);
        CHECK(call(k, "GetFileInformationByHandle", {file, kPageEnd - 48}) == 0 && error() == 998);  // 52 bytes cross the end of the page
        CHECK(call(k, "GetFileInformationByHandle", {file, 0xfffffff0u}) == 0 && error() == 998);  // the 4 GiB end is not wrapped
        succeed = false;
        CHECK(call(k, "GetFileInformationByHandle", {file, info}) == 0 && error() == 5);
        host.file_call = nullptr;
        CHECK(call(k, "GetFileInformationByHandle", {file, info}) == 0 && error() == 120);
    }

    // GetVolumeInformationW and A: the same fixed NTFS volume, narrowed for the A form
    {
        const uint32_t label = 0x7100, serial = 0x7200, comp = 0x7204, vflags = 0x7208, fs = 0x7300;
        host.file_call = [](Host::FileCall& q) { q.succeeded = q.kind == Host::FileCall::Kind::DriveTypeW; q.value = q.path_w == u"C:\\" ? 3 : 1; };
        mem.w(label, 0x41, 2); mem.w(label + 2, 0x42, 2);
        CHECK(call(k, "GetVolumeInformationW", {guest.put_wstr(u"C:\\"), label, 32, serial, comp, vflags, fs, 32}) == 1);
        CHECK(mem.r(label, 2) == 0 && mem.r32(serial) == 0x12345678u && mem.r32(comp) == 255 && mem.r32(vflags) == 0x00CF00FFu);
        CHECK(mem.r(fs, 2) == 'N' && mem.r(fs + 6, 2) == 'S' && mem.r(fs + 8, 2) == 0);
        CHECK(call(k, "GetVolumeInformationW", {0, 0, 0, 0, 0, 0, 0, 0}) == 1);  // NULL root: the current volume
        CHECK(call(k, "GetVolumeInformationW", {guest.put_wstr(u"C:\\"), 0, 0, 0, 0, 0, fs, 4}) == 0 && error() == 24);
        CHECK(call(k, "GetVolumeInformationW", {guest.put_wstr(u"C:\\"), 0, 0, 0, 0, 0, fs, 5}) == 1);
        mem.w(fs, 0x7a, 2);  // a zero-length file system name buffer is not written
        CHECK(call(k, "GetVolumeInformationW", {guest.put_wstr(u"C:\\"), 0, 0, 0, 0, 0, fs, 0}) == 1 && mem.r(fs, 2) == 0x7a);
        CHECK(call(k, "GetVolumeInformationW", {guest.put_wstr(u"Z:\\"), 0, 0, 0, 0, 0, 0, 0}) == 0 && error() == 3);
        CHECK(call(k, "GetVolumeInformationW", {guest.put_wstr(u"C:"), 0, 0, 0, 0, 0, 0, 0}) == 0 && error() == 123);
        CHECK(call(k, "GetVolumeInformationW", {guest.put_wstr(u"C:\\"), 0, 0, kReadOnly, 0, 0, 0, 0}) == 0 && error() == 998);

        const uint32_t vol_a = 0x7400, fs_a = 0x7480; mem.w8(vol_a, 'x'); mem.w8(vol_a + 1, 'y');
        mem.write_bytes(fs_a, "zzzzzzzz", 8);
        mem.w32(serial, 0); mem.w32(comp, 0); mem.w32(vflags, 0);
        CHECK(call(k, "GetVolumeInformationA", {guest.put_str("C:\\"), vol_a, 32, serial, comp, vflags, fs_a, 32}) == 1);
        CHECK(mem.r8(vol_a) == 0 && mem.r32(serial) == 0x12345678u && mem.r32(comp) == 255 && mem.r32(vflags) == 0x00CF00FFu);
        CHECK(mem.r8(fs_a) == 'N' && mem.r8(fs_a + 1) == 'T' && mem.r8(fs_a + 2) == 'F' && mem.r8(fs_a + 3) == 'S' && mem.r8(fs_a + 4) == 0);
        CHECK(call(k, "GetVolumeInformationA", {guest.put_str("C:\\"), 0, 0, 0, 0, 0, fs_a, 4}) == 0 && error() == 24);
        CHECK(call(k, "GetVolumeInformationA", {guest.put_str("Z:\\"), 0, 0, 0, 0, 0, 0, 0}) == 0 && error() == 3);
        host.file_call = nullptr;
        CHECK(call(k, "GetVolumeInformationA", {guest.put_str("C:\\"), 0, 0, 0, 0, 0, 0, 0}) == 0 && error() == 120);
    }

    // PEB.ProcessParameters: offsets of a normalized 32-bit RTL_USER_PROCESS_PARAMETERS
    {
        auto text = [&](uint32_t at) {  // a UNICODE_STRING: Length, MaximumLength, Buffer
            const uint32_t length = mem.r(at, 2), maximum = mem.r(at + 2, 2), buffer = mem.r32(at + 4);
            std::string s; for (uint32_t i = 0; i < length / 2; ++i) s.push_back(char(mem.r(buffer + i * 2, 2)));
            CHECK(maximum == length + 2 && mem.r(buffer + length, 2) == 0);
            return s;
        };
        CHECK(mem.r32(PEB_ADDR + 0x10) == 0);
        const uint32_t p = init_process_parameters(guest);
        CHECK(p && mem.r32(PEB_ADDR + 0x10) == p);
        CHECK(mem.r32(p + 0x00) == 0x2A4 && mem.r32(p + 0x04) == 0x2A4 && mem.r32(p + 0x08) == 1);
        CHECK(mem.r32(p + 0x18) == Host::H_STDIN && mem.r32(p + 0x1C) == Host::H_STDOUT && mem.r32(p + 0x20) == Host::H_STDERR);
        CHECK(text(p + 0x24) == "C:\\app\\" && text(p + 0x38) == "C:\\app\\probe_img" && text(p + 0x40) == "probe_img -x");
        CHECK(guest.env_w_ptr && mem.r32(p + 0x48) == guest.env_w_ptr);
    }

    // PEB.ProcessParameters is set before any DllMain runs: the DLL stores Flags, the exe returns it as its exit code
    {
        constexpr uint32_t kDll = 0x30000000u, kExe = 0x00400000u, kSlot = kDll + 0x1080;
        std::vector<uint8_t> main_code = {0x64, 0xA1, 0x30, 0, 0, 0,  // mov eax, fs:[0x30]
                                          0x8B, 0x40, 0x10,           // mov eax, [eax+0x10]
                                          0x8B, 0x40, 0x08,           // mov eax, [eax+8]
                                          0xA3, 0, 0, 0, 0,           // mov [slot], eax
                                          0xB8, 1, 0, 0, 0,           // mov eax, 1
                                          0xC2, 0x0C, 0};            // ret 12
        std::memcpy(&main_code[13], &kSlot, 4);
        std::vector<uint8_t> entry_code = {0xA1, 0, 0, 0, 0, 0xC3};  // mov eax, [slot]; ret
        std::memcpy(&entry_code[1], &kSlot, 4);
        const auto dll = make_pe(kDll, true, main_code, "probe.dll", "probefn", "", "");
        const auto exe = make_pe(kExe, false, entry_code, "", "", "probe.dll", "probefn");
        DllSource source = [&](const std::string& name) { return name == "probe.dll" ? dll : std::vector<uint8_t>{}; };
        const PlayResult r = run_image(exe, "probe_img", "probe_img", nullptr, nullptr, 1000000, source);
        if (!r.fault.empty()) std::printf("run_image fault: %s\n", r.fault.c_str());
        CHECK(r.loaded && r.fault.empty() && r.finished && r.exit_code == 1);
    }

    // GuestHeap: a 72 MiB request skips a module at 0x10000000 instead of overlapping it
    {
        Gap g;
        CHECK(g.low == 0x0FF00000);
        CHECK(g.big >=Gap::kModule + Gap::kModuleSize && g.big % 0x10000 == 0 && g.module_intact());
        g.mem.w32(g.big, 0x1111); g.mem.w32(g.big + Gap::kBig - 4, 0x2222);  // both ends of the block are mapped and writable
        CHECK(g.mem.r32(g.big) == 0x1111 && g.mem.r32(g.big + Gap::kBig - 4) == 0x2222 && g.module_intact());
        CHECK(g.heap.size_of(g.big) == Gap::kBig);
        // Free blocks either side of the gap stay apart, whichever is released first
        for (bool low_first : {true, false}) {
            Gap h;
            if (low_first) { h.heap.release(h.low); h.heap.release(h.big); } else { h.heap.release(h.big); h.heap.release(h.low); }
            const auto* below = h.block(h.low); const auto* above = h.block(h.big);
            CHECK(below && above && below->free && above->free);
            CHECK(below && below->addr + below->size <= Gap::kModule && above && above->size == Gap::kBig);
            // The sum of the two would fit a request that spans the module; it must be placed clear of it instead
            const uint32_t span = (below ? below->size : 0) + Gap::kBig;
            const uint32_t p = h.heap.alloc(span);
            CHECK(p + span <= Gap::kModule || p >= Gap::kModule + Gap::kModuleSize);
            h.mem.w32(p, 0x3333); h.mem.w32(p + span - 4, 0x4444);
            CHECK(h.module_intact());
        }
        // Touching free blocks still coalesce
        Gap n;
        const uint32_t a = n.heap.alloc(0x100), b = n.heap.alloc(0x100);
        n.heap.release(a); n.heap.release(b);
        const auto* merged = n.block(a);
        CHECK(merged && merged->free && !n.block(b));
    }

    // GuestHeap: bogus requests fail cleanly and map nothing
    {
        Memory m; GuestHeap heap(m, 0x08000000u);
        const uint64_t before = heap.mapped_bytes;
        CHECK(heap.try_alloc(0xfffffff0u) == 0 && heap.try_alloc(0x7ffffff0u) == 0 && heap.try_alloc(0x40000000u) == 0);
        CHECK(heap.mapped_bytes == before);
        bool threw = false; try { heap.alloc(0x7ffffff0u); } catch (const std::exception&) { threw = true; }
        CHECK(threw);
        const uint32_t p = heap.try_alloc(0x1000);
        CHECK(p == 0x08000000u && m.mapped(p));
    }

    // GlobalReAlloc never grows a block in place into a free block across the gap
    {
        Memory gm; gm.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X);
        ThunkTable gt; Host gh; Registry gr; Guest gg(gm, gh, gr); gg.cur_teb = 0x1000; gg.register_all();
        Cpu gc(gm, gt); gc.reg[ESP] = 0x2f000; gc.fs_base = 0x1000;
        gg.heap.alloc(Gap::kRun);
        const uint32_t y = gg.heap.alloc(gg.heap.mapped_end - gg.heap.top);  // the run ends on this block, so no tail is left
        gm.map(Gap::kModule, Gap::kModuleSize, PROT_R | PROT_W);
        gm.w32(Gap::kModule, 0x5a4d);
        const uint32_t z = gg.heap.alloc(0x01000000);  // does not fit before the module
        CHECK(z >= Gap::kModule + Gap::kModuleSize);
        gg.heap.release(z);  // the block after y is free, but y does not touch it
        auto it = gr.map.find({"kernel32.dll", Registry::key_sym("GlobalReAlloc")});
        CHECK(it != gr.map.end());
        if (it != gr.map.end()) {
            const uint32_t old_size = gg.heap.size_of(y), want = old_size + 0x800;
            gm.w32(y, 0xabcd);
            gm.w32(gc.reg[ESP] + 4, y); gm.w32(gc.reg[ESP] + 8, want); gm.w32(gc.reg[ESP] + 12, 0x0002);  // GMEM_MOVEABLE
            const uint32_t moved = it->second.fn(gc);
            CHECK(moved && moved != y && gg.heap.size_of(moved) >= want);
            CHECK(moved + want <= Gap::kModule || moved >= Gap::kModule + Gap::kModuleSize);
            CHECK(gm.r32(moved) == 0xabcd && gm.r32(Gap::kModule) == 0x5a4d);
        }
    }

    // A reallocation the arena cannot hold fails with ERROR_NOT_ENOUGH_MEMORY and leaves the block alone; nothing throws
    {
        Memory gm; gm.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X);
        ThunkTable gt; Host gh; Registry gr; Guest gg(gm, gh, gr); gg.cur_teb = 0x1000; gg.register_all();
        Cpu gc(gm, gt); gc.reg[ESP] = 0x2f000; gc.fs_base = 0x1000;
        const uint32_t y = gg.heap.alloc(0x1000);  // the last block of the arena
        gm.w32(y, 0xfeed); gm.w32(y + 0xffc, 0xbeef);
        gm.map(gg.heap.mapped_end, 0x1000, PROT_R | PROT_W);  // the pages after the run are taken, and the cap is spent
        gg.heap.max_mapped = gg.heap.mapped_bytes;
        auto route = [&](const char* name, Conv conv, std::initializer_list<uint32_t> args) -> uint32_t {
            auto it = gr.map.find({"kernel32.dll", Registry::key_sym(name)});
            if (it == gr.map.end()) it = gr.map.find({"msvcrt.dll", Registry::key_sym(name)});
            CHECK(it != gr.map.end() && it->second.conv == conv && it->second.argc == args.size());
            if (it == gr.map.end()) return 0xdeadbeefu;
            unsigned index = 0; for (uint32_t value : args) gm.w32(gc.reg[ESP] + 4 + 4 * index++, value);
            gm.w32(gc.fs_base + 0x34, 0);
            return it->second.fn(gc);
        };
        const size_t blocks = gg.heap.blocks.size();
        bool threw = false; uint32_t global = 1, local = 1, crt = 1, global_error = 0, local_error = 0;
        try {
            global = route("GlobalReAlloc", Conv::Stdcall, {y, 0x20000, 0x0002});  // GMEM_MOVEABLE
            global_error = gm.r32(gc.fs_base + 0x34);
            local = route("LocalReAlloc", Conv::Stdcall, {y, 0x20000, 0x0002});  // LMEM_MOVEABLE
            local_error = gm.r32(gc.fs_base + 0x34);
            crt = route("realloc", Conv::Cdecl, {y, 0x20000});
        } catch (const std::exception&) { threw = true; }
        CHECK(!threw && global == 0 && global_error == 8 && local == 0 && local_error == 8 && crt == 0);
        CHECK(gg.heap.size_of(y) == 0x1000 && gg.heap.blocks.size() == blocks && gm.r32(y) == 0xfeed && gm.r32(y + 0xffc) == 0xbeef);
    }

    std::printf("x86-fileinfo-peb-heap: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
