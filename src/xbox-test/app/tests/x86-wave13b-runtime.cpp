// SPDX-License-Identifier: GPL-3.0-or-later
// Offline checks for the wave 13b runtime fixes (issue #572):
//   (1) FormatMessageA/W (FROM_STRING, FROM_SYSTEM, ALLOCATE_BUFFER) and a lstrlenA that never faults;
//   (2) the SEH walker stops on a corrupt frame chain, DF is clear in callees, movs never reads its destination;
//   (3) call_entry_point builds the BaseThreadInitThunk frame;
//   (4) the guest PATH and SetDllDirectory search for bare DLL names, and ResolveDelayLoadedAPI patches the IAT slot;
//   (5) WinVerifyTrust trusts only a generic-verify file action on a mapped module;
//   (6) msvcp60 and windowscodecs are Wine donor names;
//   (7) Image::zero_exec_pages counts all-zero 4 KiB pages of executable sections.
// Runs in-memory i686 code and thunks, so it needs no cross compiler. Built with ASan and UBSan by x86-wave13b-runtime.sh.
#include <cctype>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <optional>
#include <string>
#include <vector>
#include "../host/x86/x86_play.h"

using namespace x86;

static int failures = 0;
#define EXPECT(c, ...) do { if (!(c)) { ++failures; std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

constexpr uint32_t kCode = 0x40000, kReadOnly = 0x50000, kUnmapped = 0x90000000u, kFrame = 0x2f800;

struct Rig {
    Memory mem; ThunkTable th; Host host; Registry reg; Guest g{mem, host, reg}; Cpu cpu{mem, th};
    Rig() {
        mem.map(0x1000, 0x30000, PROT_R | PROT_W);
        mem.map(kCode, 0x1000, PROT_R | PROT_W | PROT_X);
        mem.map(kReadOnly, 0x1000, PROT_R);
        th.base = 0x7FFE0000; map_thunk_page(mem, th);
        cpu.dbt_enabled = false;
        g.cur_teb = 0x1000;
        host.tick_count = [] { return uint64_t(0); };
        g.register_all();
        cpu.reg[ESP] = 0x2f000; cpu.fs_base = 0x1000;
        mem.w32(cpu.fs_base + 0x24, 5);
        mem.w32(cpu.fs_base + 4, 0x30000); mem.w32(cpu.fs_base + 8, 0x2000);  // StackBase, StackLimit
        mem.w32(cpu.fs_base, 0xffffffffu);                                      // empty SEH chain
    }
    static std::pair<std::string, std::string> key(const char* dll, const char* name) {
        std::string d = dll, n = name;
        for (auto& ch : d) ch = char(std::tolower((unsigned char)ch));
        for (auto& ch : n) ch = char(std::tolower((unsigned char)ch));
        return {d, n};
    }
    uint32_t call(const char* dll, const char* name, std::initializer_list<uint32_t> args) {
        unsigned i = 0;
        for (uint32_t v : args) mem.w32(cpu.reg[ESP] + 4 + 4 * i++, v);
        mem.w32(cpu.fs_base + 0x34, 0);
        return reg.map.at(key(dll, name)).fn(cpu);
    }
    uint32_t error() { return mem.r32(cpu.fs_base + 0x34); }
    void put_code(uint32_t at, const std::vector<uint8_t>& code) { mem.write_bytes(at, code.data(), uint32_t(code.size())); }
    // Runs code at kCode until it faults; the fault that escapes is returned.
    std::optional<Fault> run_code(const std::vector<uint8_t>& code) {
        put_code(kCode, code);
        cpu.eip = kCode; cpu.exited = false; cpu.depth = 0; cpu.reg[ESP] = 0x2f000;
        try { cpu.run(0); } catch (const Fault& fault) { return fault; }
        return std::nullopt;
    }
    std::string read_text(uint32_t at, bool wide) {
        std::string out;
        for (uint32_t i = 0;; ++i) {
            const uint32_t ch = wide ? mem.r(at + i * 2, 2) : mem.r8(at + i);
            if (!ch) return out;
            out.push_back(char(ch));
        }
    }
};

constexpr uint32_t kAllocate = 0x100, kFromString = 0x400, kFromHmodule = 0x800, kFromSystem = 0x1000;

static void test_format_message() {
    Rig r;
    const uint32_t slot = 0x3000, out = 0x3100;
    for (bool wide : {false, true}) {
        const char* fn = wide ? "FormatMessageW" : "FormatMessageA";
        const uint32_t cs = wide ? 2u : 1u;
        auto fm = [&](uint32_t flags, uint32_t source, uint32_t id, uint32_t buffer, uint32_t size) {
            return r.call("kernel32.dll", fn, {flags, source, id, 0, buffer, size, 0});
        };
        auto text = [&](const char* s) { return wide ? r.g.put_wstr(std::u16string(s, s + std::strlen(s))) : r.g.put_str(s); };

        // A NULL buffer is ERROR_INVALID_PARAMETER.
        EXPECT(fm(kFromSystem, 0, 5, 0, 64) == 0 && r.error() == 87, "%s NULL buffer (err %u)", fn, r.error());

        // FROM_SYSTEM with a known code fills a caller buffer.
        std::memset(r.mem.at(out, PROT_W, FaultKind::AccessViolation), 0x7f, 256);
        const std::string denied = "Access is denied.\r\n";
        EXPECT(fm(kFromSystem, 0, 5, out, 64) == denied.size() && r.read_text(out, wide) == denied, "%s system 5", fn);
        // The same message with exactly enough room, and one character short.
        EXPECT(fm(kFromSystem, 0, 5, out, uint32_t(denied.size() + 1)) == denied.size(), "%s exact fit", fn);
        EXPECT(fm(kFromSystem, 0, 5, out, uint32_t(denied.size())) == 0 && r.error() == 122, "%s short buffer (err %u)", fn, r.error());
        // A caller buffer that cannot be written is ERROR_NOACCESS.
        EXPECT(fm(kFromSystem, 0, 5, kReadOnly, 64) == 0 && r.error() == 998, "%s unwritable buffer (err %u)", fn, r.error());
        EXPECT(fm(kFromSystem, 0, 5, kUnmapped, 64) == 0 && r.error() == 998, "%s unmapped buffer (err %u)", fn, r.error());

        // Every table code has its own message.
        for (uint32_t code : {0u, 1u, 2u, 3u, 5u, 6u, 8u, 12u, 13u, 14u, 15u, 18u, 21u, 32u, 50u, 80u, 87u, 112u, 120u, 122u, 123u, 126u, 127u, 183u,
                              193u, 203u, 206u, 234u, 258u, 259u, 998u, 1114u, 1157u, 1400u, 1401u, 1456u})
            EXPECT(fm(kFromSystem, 0, code, out, 128) > 0 && r.read_text(out, wide).find("System error") == std::string::npos, "%s code %u", fn, code);
        // Another Win32 code, and the HRESULT form of one, still format cleanly.
        EXPECT(fm(kFromSystem, 0, 500, out, 64) == 19 && r.read_text(out, wide) == "System error 500.\r\n", "%s system range code", fn);
        EXPECT(fm(kFromSystem, 0, 0x80070005u, out, 64) == denied.size() && r.read_text(out, wide) == denied, "%s HRESULT form", fn);
        EXPECT(fm(kFromSystem, 0, 15999, out, 64) > 0, "%s highest system range code", fn);
        // FROM_HMODULE together with FROM_SYSTEM falls back to the system message.
        EXPECT(fm(kFromHmodule | kFromSystem, 0, 193, out, 64) > 0 && r.read_text(out, wide) == "%1 is not a valid Win32 application.\r\n", "%s hmodule and system", fn);
        // An ID outside the system ranges has no message: ERROR_MR_MID_NOT_FOUND, and an ALLOCATE_BUFFER pointer is NULL.
        EXPECT(fm(kFromSystem, 0, 0xDEADBEEFu, out, 64) == 0 && r.error() == 317, "%s bogus ID (err %u)", fn, r.error());
        EXPECT(fm(kFromSystem, 0, 16000, out, 64) == 0 && r.error() == 317, "%s first ID past the system range (err %u)", fn, r.error());
        EXPECT(fm(kFromSystem, 0, 0x12345678u, out, 64) == 0 && r.error() == 317, "%s unmapped high ID (err %u)", fn, r.error());
        r.mem.w32(slot, 0xdeadbeefu);
        EXPECT(fm(kAllocate | kFromSystem, 0, 0xDEADBEEFu, slot, 0) == 0 && r.error() == 317 && r.mem.r32(slot) == 0, "%s allocate bogus ID", fn);

        // FROM_STRING copies the source, and an unreadable or NULL source is ERROR_INVALID_PARAMETER.
        const uint32_t hello = text("hello");
        EXPECT(fm(kFromString, hello, 0, out, 6) == 5 && r.read_text(out, wide) == "hello", "%s from string", fn);
        EXPECT(fm(kFromString, hello, 0, out, 5) == 0 && r.error() == 122, "%s from string short (err %u)", fn, r.error());
        EXPECT(fm(kFromString, 0, 0, out, 64) == 0 && r.error() == 87, "%s NULL source (err %u)", fn, r.error());
        EXPECT(fm(kFromString, kUnmapped, 0, out, 64) == 0 && r.error() == 87, "%s unreadable source (err %u)", fn, r.error());

        // FROM_HMODULE alone has no message table.
        EXPECT(fm(kFromHmodule, 0, 5, out, 64) == 0 && r.error() == 15100, "%s hmodule only (err %u)", fn, r.error());

        // ALLOCATE_BUFFER: a LocalFree-compatible block, with the pointer stored through lpBuffer.
        r.mem.w32(slot, 0xdeadbeefu);
        const uint32_t len = fm(kAllocate | kFromSystem, 0, 2, slot, 0);
        const std::string missing = "The system cannot find the file specified.\r\n";
        const uint32_t block = r.mem.r32(slot);
        EXPECT(len == missing.size() && block != 0 && r.read_text(block, wide) == missing, "%s allocate system 2", fn);
        EXPECT(r.g.heap.size_of(block) >= (missing.size() + 1) * cs, "%s allocation size %u", fn, r.g.heap.size_of(block));  // the heap rounds up
        EXPECT(r.call("kernel32.dll", "LocalFree", {block}) == 0 && r.g.heap.size_of(block) == 0, "%s LocalFree", fn);
        // nSize is a minimum for the allocation.
        EXPECT(fm(kAllocate | kFromString, hello, 0, slot, 100) == 5 && r.g.heap.size_of(r.mem.r32(slot)) >= 100u * cs, "%s allocate min size", fn);

        // Every failure after the up-front write leaves the caller's pointer NULL.
        r.mem.w32(slot, 0xdeadbeefu);
        EXPECT(fm(kAllocate | kFromHmodule, 0, 5, slot, 0) == 0 && r.error() == 15100 && r.mem.r32(slot) == 0, "%s allocate hmodule", fn);
        r.mem.w32(slot, 0xdeadbeefu);
        EXPECT(fm(kAllocate | kFromString, 0, 0, slot, 0) == 0 && r.error() == 87 && r.mem.r32(slot) == 0, "%s allocate NULL source", fn);
        r.mem.w32(slot, 0xdeadbeefu);
        EXPECT(fm(kAllocate | kFromString, hello, 0, slot, 0xffffffffu) == 0 && r.error() == 8 && r.mem.r32(slot) == 0, "%s allocate out of memory (err %u)", fn, r.error());
        // An unwritable lpBuffer with ALLOCATE_BUFFER is ERROR_INVALID_PARAMETER.
        EXPECT(fm(kAllocate | kFromSystem, 0, 5, kReadOnly, 0) == 0 && r.error() == 87, "%s allocate unwritable pointer (err %u)", fn, r.error());
        EXPECT(fm(kAllocate | kFromSystem, 0, 5, 0, 0) == 0 && r.error() == 87, "%s allocate NULL pointer", fn);
    }
}

static void test_lstrlen() {
    Rig r;
    const uint32_t text = r.g.put_str("hello"), empty = r.g.put_str("");
    EXPECT(r.call("kernel32.dll", "lstrlenA", {text}) == 5, "normal");
    EXPECT(r.call("kernel32.dll", "lstrlenA", {empty}) == 0, "empty");
    EXPECT(r.call("kernel32.dll", "lstrlenA", {0}) == 0, "NULL");
    EXPECT(r.call("kernel32.dll", "lstrlenA", {kUnmapped}) == 0, "unreadable");
    // An unterminated string that runs into an unmapped page reads as 0, not as a fault.
    r.mem.map(0x70000, 0x1000, PROT_R | PROT_W);
    std::memset(r.mem.at(0x70000, PROT_W, FaultKind::AccessViolation), 'x', 0x1000);
    EXPECT(r.call("kernel32.dll", "lstrlenA", {0x70000 + 0xff0}) == 0, "runs off the page");
    r.mem.w8(0x70000 + 0xff9, 0);
    EXPECT(r.call("kernel32.dll", "lstrlenA", {0x70000 + 0xff0}) == 9, "ends before the page does");
}

// SEH handler: counts its calls in [0x3500], records its own EFLAGS in [0x3600] and the CONTEXT's in [0x3604], continues the search.
static const std::vector<uint8_t> kHandler = {
    0xFF, 0x05, 0x00, 0x35, 0x00, 0x00,        // inc dword [0x3500]
    0x9C, 0x58,                                // pushfd; pop eax
    0xA3, 0x00, 0x36, 0x00, 0x00,              // mov [0x3600], eax
    0x8B, 0x44, 0x24, 0x0C,                    // mov eax, [esp+12]   (CONTEXT)
    0x8B, 0x80, 0xC0, 0x00, 0x00, 0x00,        // mov eax, [eax+0xC0] (CONTEXT.EFlags)
    0xA3, 0x04, 0x36, 0x00, 0x00,              // mov [0x3604], eax
    0xB8, 0x01, 0x00, 0x00, 0x00,              // mov eax, 1 (ExceptionContinueSearch)
    0xC3,
};
static const std::vector<uint8_t> kFault = {0xA1, 0x00, 0x00, 0x00, 0x90};  // mov eax, [0x90000000]

static void expect_original_fault(Rig& r, const char* what) {
    r.mem.w32(0x3500, 0);
    auto fault = r.run_code(kFault);
    EXPECT(fault && fault->kind == FaultKind::AccessViolation && fault->eip == kCode && fault->addr == kUnmapped && !fault->write,
           "%s: original fault (%s eip=%x)", what, fault ? fault->what() : "none", fault ? fault->eip : 0u);
    EXPECT(r.mem.r32(0x3500) == 1, "%s: handler ran %u times", what, r.mem.r32(0x3500));
}

static void test_seh_walker() {
    Rig r;
    r.put_code(kCode + 0x100, kHandler);
    // frame 0 is valid; its next link is what each case corrupts.
    auto chain = [&](uint32_t next) { r.mem.w32(r.cpu.fs_base, kFrame); r.mem.w32(kFrame, next); r.mem.w32(kFrame + 4, kCode + 0x100); };
    chain(0xffffffffu);
    expect_original_fault(r, "plain chain");
    chain(0);                         expect_original_fault(r, "NULL next");
    chain(kFrame + 1);                expect_original_fault(r, "misaligned next");
    chain(kFrame);                    expect_original_fault(r, "next equal to the frame");
    chain(kFrame - 0x400);            expect_original_fault(r, "next below the frame");
    chain(0x30800);                   expect_original_fault(r, "next above StackBase");
    chain(0x1800);                    expect_original_fault(r, "next below StackLimit");
    chain(0x70000000u);               expect_original_fault(r, "unmapped next");
    // Without usable stack bounds the readable-range check still holds.
    r.mem.w32(r.cpu.fs_base + 4, 0); r.mem.w32(r.cpu.fs_base + 8, 0);
    chain(0x70000000u);               expect_original_fault(r, "unmapped next without bounds");
    r.mem.w32(r.cpu.fs_base + 4, 0x30000); r.mem.w32(r.cpu.fs_base + 8, 0x2000);
    // A head frame that is NULL, misaligned or out of bounds never calls a handler.
    for (uint32_t head : {0u, kFrame + 2, 0x30800u, 0x70000000u}) {
        r.mem.w32(r.cpu.fs_base, head); r.mem.w32(0x3500, 0);
        auto fault = r.run_code(kFault);
        EXPECT(fault && fault->kind == FaultKind::AccessViolation && fault->eip == kCode && fault->addr == kUnmapped && r.mem.r32(0x3500) == 0, "bad head %x", head);
    }
}

static void test_df_clear() {
    Rig r;
    // Cpu::call hands the callee DF clear.
    r.put_code(kCode + 0x300, {0x9C, 0x58, 0xC3});  // pushfd; pop eax; ret
    r.cpu.eflags |= DF;
    EXPECT((r.cpu.call(kCode + 0x300, {}) & DF) == 0, "DF is clear on Cpu::call entry");

    // A SEH handler and the unhandled-exception filter run with DF clear while CONTEXT keeps the faulting EFLAGS.
    r.put_code(kCode + 0x100, kHandler);
    r.put_code(kCode + 0x200, {0x9C, 0x58, 0xA3, 0x08, 0x36, 0x00, 0x00, 0x31, 0xC0, 0xC2, 0x04, 0x00});  // pushfd; pop eax; mov [0x3608], eax; xor eax, eax; ret 4
    r.mem.w32(r.cpu.fs_base, kFrame); r.mem.w32(kFrame, 0xffffffffu); r.mem.w32(kFrame + 4, kCode + 0x100);
    r.cpu.unhandled_filter = kCode + 0x200;
    for (uint32_t at : {0x3500u, 0x3600u, 0x3604u, 0x3608u}) r.mem.w32(at, 0);
    std::vector<uint8_t> code = {0xFD};  // std
    code.insert(code.end(), kFault.begin(), kFault.end());
    auto fault = r.run_code(code);
    EXPECT(fault && fault->kind == FaultKind::AccessViolation && fault->eip == kCode + 1, "fault after std");
    EXPECT(r.mem.r32(0x3500) == 1, "handler ran");
    EXPECT((r.mem.r32(0x3600) & DF) == 0, "DF clear inside the handler (%x)", r.mem.r32(0x3600));
    EXPECT((r.mem.r32(0x3604) & DF) != 0, "CONTEXT keeps the faulting DF (%x)", r.mem.r32(0x3604));
    EXPECT((r.mem.r32(0x3608) & DF) == 0, "DF clear inside the unhandled filter (%x)", r.mem.r32(0x3608));
    r.cpu.unhandled_filter = 0;
}

static void test_movs_write_fault() {
    Rig r;
    // movsd, then rep movsb, to an unmapped page and to a read-only page: both fault as writes at the store.
    for (uint32_t dst : {kUnmapped, kReadOnly}) {
        auto setup = [&](std::vector<uint8_t> tail) {
            std::vector<uint8_t> code = {0xBE, 0x00, 0x30, 0x00, 0x00, 0xBF,
                                         uint8_t(dst), uint8_t(dst >> 8), uint8_t(dst >> 16), uint8_t(dst >> 24)};  // mov esi, 0x3000; mov edi, dst
            code.insert(code.end(), tail.begin(), tail.end());
            return code;
        };
        auto single = r.run_code(setup({0xA5}));
        EXPECT(single && single->kind == FaultKind::AccessViolation && single->write && single->addr == dst, "movsd to %x (write=%d)", dst, single ? int(single->write) : -1);
        auto repeated = r.run_code(setup({0xB9, 0x04, 0x00, 0x00, 0x00, 0xF3, 0xA4}));
        EXPECT(repeated && repeated->kind == FaultKind::AccessViolation && repeated->write && repeated->addr == dst, "rep movsb to %x", dst);
    }
    // cmps still reads both operands: an unmapped [EDI] faults as a read.
    auto compare = r.run_code({0xBE, 0x00, 0x30, 0x00, 0x00, 0xBF, 0x00, 0x00, 0x00, 0x90, 0xA7});
    EXPECT(compare && compare->kind == FaultKind::AccessViolation && !compare->write && compare->addr == kUnmapped, "cmpsd reads [EDI]");
    // A movs between mapped pages still copies.
    r.mem.w32(0x3000, 0xa1b2c3d4u); r.mem.w32(0x3100, 0);
    auto copied = r.run_code({0xBE, 0x00, 0x30, 0x00, 0x00, 0xBF, 0x00, 0x31, 0x00, 0x00, 0xA5, 0xF4});
    EXPECT(copied && copied->kind == FaultKind::Unsupported && r.mem.r32(0x3100) == 0xa1b2c3d4u, "movsd copies");
}

static void test_entry_point_frame() {
    Rig r;
    r.put_code(kCode, {
        0xA3, 0x0C, 0x37, 0x00, 0x00,                          // mov [0x370C], eax
        0x89, 0x2D, 0x00, 0x37, 0x00, 0x00,                    // mov [0x3700], ebp
        0x8B, 0x45, 0x00,                                      // mov eax, [ebp]
        0xA3, 0x04, 0x37, 0x00, 0x00,                          // mov [0x3704], eax
        0xC7, 0x85, 0x18, 0xFC, 0xFF, 0xFF, 0x34, 0x12, 0x00, 0x00,  // mov dword [ebp-0x3e8], 0x1234
        0x89, 0x1D, 0x08, 0x37, 0x00, 0x00,                    // mov [0x3708], ebx
        0xB8, 0x07, 0x00, 0x00, 0x00,                          // mov eax, 7
        0xC2, 0x04, 0x00,                                      // ret 4
    });
    Image img; img.entry = kCode;
    r.mem.w32(0x3704, 0xffffffffu);
    const uint32_t esp = r.cpu.reg[ESP];
    EXPECT(call_entry_point(r.cpu, img) == 7, "entry result");
    EXPECT(r.mem.r32(0x3700) == esp - 4, "EBP is the frame below the caller (%x)", r.mem.r32(0x3700));
    EXPECT(r.mem.r32(0x3704) == 0, "saved EBP slot is 0");
    EXPECT(r.mem.r32(r.mem.r32(0x3700) - 0x3e8) == 0x1234, "write below EBP lands on the stack");
    EXPECT(r.mem.r32(0x3708) == PEB_ADDR, "EBX is the PEB (%x)", r.mem.r32(0x3708));
    EXPECT(r.mem.r32(0x370C) == kCode, "EAX is the entry point (%x)", r.mem.r32(0x370C));
}

// A PE32 DLL with one writable data section. exports: name -> RVA (all outside the export directory).
struct Export { std::string name; uint32_t rva; };
static std::vector<uint8_t> data_dll(uint32_t base, const std::string& self, const std::vector<Export>& exports) {
    std::vector<uint8_t> f(0x1200, 0);
    auto put = [&f](size_t at, uint32_t v, int n) { for (int i = 0; i < n; ++i) f[at + i] = uint8_t(v >> (8 * i)); };
    auto str = [&f](size_t at, const std::string& v) { std::memcpy(&f[at], v.c_str(), v.size() + 1); };
    auto at = [](uint32_t rva) { return size_t(rva - 0x1000 + 0x200); };
    put(0, 0x5a4d, 2); put(0x3c, 0x80, 4);
    put(0x80, 0x4550, 4); put(0x84, 0x14c, 2); put(0x86, 1, 2); put(0x94, 224, 2); put(0x96, 0x2102, 2);
    const size_t opt = 0x98;
    put(opt, 0x10b, 2); put(opt + 28, base, 4); put(opt + 32, 0x1000, 4); put(opt + 36, 0x200, 4);
    put(opt + 56, 0x2000, 4); put(opt + 60, 0x200, 4); put(opt + 92, 16, 4);
    if (!exports.empty()) { put(opt + 96, 0x1200, 4); put(opt + 100, 40, 4); }
    const size_t sec = opt + 224;
    std::memcpy(&f[sec], ".data", 5); put(sec + 8, 0x1000, 4); put(sec + 12, 0x1000, 4);
    put(sec + 16, 0x1000, 4); put(sec + 20, 0x200, 4); put(sec + 36, 0xc0000040u, 4);
    if (!exports.empty()) {
        const size_t n = exports.size(), dir = at(0x1200);
        put(dir + 12, 0x1380, 4); put(dir + 16, 1, 4); put(dir + 20, uint32_t(n), 4); put(dir + 24, uint32_t(n), 4);
        put(dir + 28, 0x1240, 4); put(dir + 32, 0x1260, 4); put(dir + 36, 0x1280, 4);
        for (size_t i = 0; i < n; ++i) {
            put(at(0x1240 + uint32_t(4 * i)), exports[i].rva, 4);
            put(at(0x1260 + uint32_t(4 * i)), 0x12a0 + uint32_t(0x10 * i), 4);
            put(at(0x1280 + uint32_t(2 * i)), uint32_t(i), 2);
            str(at(0x12a0 + uint32_t(0x10 * i)), exports[i].name);
        }
        str(at(0x1380), self);
    }
    return f;
}

static void test_dll_search() {
    Rig r;
    r.host.app_root = "C:\\Game";
    std::vector<std::string> asked;
    r.g.dll_source = [&](const std::string& name) {
        asked.push_back(name);
        if (name == "bin/plug.dll") return data_dll(0x30000000u, "plug.dll", {});
        if (name == "libs/other.dll") return data_dll(0x30010000u, "other.dll", {});
        if (name == "outside/plug.dll" || name == "plug.dll/../x") return data_dll(0x30020000u, "outside.dll", {});
        return std::vector<uint8_t>{};
    };
    auto asked_escape = [&] { for (const auto& n : asked) if (n.find("..") != std::string::npos || n.find(':') != std::string::npos) return true; return false; };
    auto set_path = [&](const std::string& value) { r.g.guest_environment["path"] = value; r.g.guest_environment_names["path"] = "PATH"; };

    // No PATH and no directory: the bare name is not found.
    EXPECT(r.g.load_guest_dll(&r.cpu, "plug.dll", r.th) == 0 && r.g.last_error() == 126, "no search directories");
    // PATH entries inside the app root are searched in order; those outside never reach the source.
    set_path("C:\\Windows\\System32;C:\\Game\\bin");
    const uint32_t base = r.g.load_guest_dll(&r.cpu, "Plug.DLL", r.th);
    EXPECT(base == 0x30000000u && r.g.dlls.count("bin/plug.dll") == 1, "PATH entry under the app root (base %x)", base);
    EXPECT(r.g.load_guest_dll(&r.cpu, "plug.dll", r.th) == base && r.g.dlls.at("bin/plug.dll").refs == 2, "a loaded nested module answers to its file name");
    EXPECT(r.g.free_library(r.cpu, base) && r.g.free_library(r.cpu, base) && r.g.dlls.empty(), "unload");

    // Entries that leave the app root are rejected before any lookup.
    asked.clear();
    for (const char* bad : {"..\\outside", "C:\\Game\\..\\outside", "C:\\GameX\\bin", "C:\\Other\\bin", "\\bin", "C:\\Game\\bin\\..\\..\\outside", "bin\\..\\..\\outside", "\\\\srv\\share", "bin\\nul"}) {
        set_path(bad);
        EXPECT(r.g.load_guest_dll(&r.cpu, "plug.dll", r.th) == 0 && r.g.last_error() == 126, "rejected PATH entry %s", bad);
    }
    EXPECT(!asked_escape(), "no escaping key reached the source");
    set_path("C:\\Game\\outside");
    EXPECT(r.g.load_guest_dll(&r.cpu, "plug.dll", r.th) != 0 && r.g.dlls.count("outside/plug.dll") == 1, "a sibling directory inside the app root is allowed");
    r.g.dlls.clear(); r.g.modules.clear(); r.g.dll_order.clear();
    set_path("");

    // SetDllDirectoryA and SetDllDirectoryW record the directory; NULL clears it.
    const uint32_t libs = r.g.put_str("libs"), absolute = r.g.put_wstr(u"C:\\Game\\libs"), escape = r.g.put_wstr(u"..\\outside");
    EXPECT(r.call("kernel32.dll", "SetDllDirectoryA", {libs}) == 1 && r.g.dll_directory == "libs", "SetDllDirectoryA records");
    const uint32_t other = r.g.load_guest_dll(&r.cpu, "other.dll", r.th);
    EXPECT(other == 0x30010000u && r.g.dlls.count("libs/other.dll") == 1, "SetDllDirectoryA directory is searched");
    EXPECT(r.call("kernel32.dll", "SetDllDirectoryA", {0}) == 1 && r.g.dll_directory.empty(), "SetDllDirectoryA NULL clears");
    EXPECT(r.call("kernel32.dll", "SetDllDirectoryW", {absolute}) == 1 && r.g.dll_directory == "C:\\Game\\libs", "SetDllDirectoryW records");
    EXPECT(r.g.free_library(r.cpu, other) && r.g.dlls.empty(), "unload other");
    EXPECT(r.g.load_guest_dll(&r.cpu, "other.dll", r.th) == 0x30010000u, "SetDllDirectoryW directory is searched");
    EXPECT(r.g.free_library(r.cpu, 0x30010000u), "unload other again");
    asked.clear();
    EXPECT(r.call("kernel32.dll", "SetDllDirectoryW", {escape}) == 1, "SetDllDirectoryW accepts any readable string");
    EXPECT(r.g.load_guest_dll(&r.cpu, "plug.dll", r.th) == 0 && !asked_escape(), "a directory outside the app root is never searched");
    EXPECT(r.call("kernel32.dll", "SetDllDirectoryW", {0}) == 1 && r.g.dll_directory.empty(), "SetDllDirectoryW NULL clears");
    // The SetDllDirectory directory wins over PATH.
    set_path("C:\\Game\\bin");
    r.call("kernel32.dll", "SetDllDirectoryA", {libs});
    asked.clear();
    (void)r.g.load_guest_dll(&r.cpu, "other.dll", r.th);
    EXPECT(!asked.empty() && asked[0] == "other.dll" && asked[1] == "libs/other.dll", "SetDllDirectory is tried before PATH");
}

static void test_delay_load() {
    Rig r;
    r.host.app_root = "C:\\Game";
    r.g.dll_source = [&](const std::string& name) {
        if (name == "host.dll") return data_dll(0x30000000u, "host.dll", {});
        if (name == "target.dll") return data_dll(0x30010000u, "target.dll", {{"fn", 0x1100}});
        return std::vector<uint8_t>{};
    };
    const uint32_t host_base = r.g.load_guest_dll(&r.cpu, "host.dll", r.th);
    EXPECT(host_base == 0x30000000u, "host image");
    // A delay-load descriptor in the host image: RVA form, IAT at 0x1840, INT at 0x1850, by-name import "fn" from target.dll.
    const uint32_t descriptor = host_base + 0x1800, iat = host_base + 0x1840, int_table = host_base + 0x1850;
    r.mem.w32(descriptor + 0, 1); r.mem.w32(descriptor + 4, 0x1880); r.mem.w32(descriptor + 12, 0x1840); r.mem.w32(descriptor + 16, 0x1850);
    r.mem.w32(int_table, 0x1860); r.mem.w32(iat, 0xcafef00du);
    r.mem.w8(host_base + 0x1862, 'f'); r.mem.w8(host_base + 0x1863, 'n'); r.mem.w8(host_base + 0x1864, 0);
    const char* dll_name = "target.dll"; r.mem.write_bytes(host_base + 0x1880, dll_name, uint32_t(std::strlen(dll_name) + 1));
    const uint32_t proc = r.call("kernel32.dll", "ResolveDelayLoadedAPI", {host_base, descriptor, 0, 0, iat, 0});
    const uint32_t expected = 0x30010000u + 0x1100;
    EXPECT(proc == expected, "resolved export (%x)", proc);
    EXPECT(r.mem.r32(iat) == proc, "IAT slot holds the resolved address (%x)", r.mem.r32(iat));
    // A failing import leaves the slot alone.
    r.mem.w8(host_base + 0x1862, 'z'); r.mem.w32(iat, 0xcafef00du);
    EXPECT(r.call("kernel32.dll", "ResolveDelayLoadedAPI", {host_base, descriptor, 0, 0, iat, 0}) == 0 && r.mem.r32(iat) == 0xcafef00du, "unresolved import keeps the slot");
}

static void test_win_verify_trust() {
    Rig r;
    r.host.app_root = "C:\\Game";
    r.g.exe_path = "C:\\Game\\app.exe";
    r.g.dll_source = [&](const std::string& name) { return name == "platforms/plug.dll" ? data_dll(0x30000000u, "plug.dll", {}) : std::vector<uint8_t>{}; };
    const uint32_t plug = r.g.load_guest_dll(&r.cpu, "platforms\\plug.dll", r.th);
    EXPECT(plug == 0x30000000u, "mapped module");
    const uint8_t generic_v2[16] = {0x6b, 0xc5, 0xaa, 0x00, 0x44, 0xcd, 0xd0, 0x11, 0x8c, 0xc2, 0x00, 0xc0, 0x4f, 0xc2, 0x95, 0xee};
    const uint32_t guid = 0x3b00, data = 0x3800, file = 0x3900;
    constexpr uint32_t kNoProvider = 0x800B0001u;
    r.mem.write_bytes(guid, generic_v2, 16);
    auto verify = [&](const char16_t* path, uint32_t choice = 1) {
        // 32-bit WINTRUST_DATA: cbStruct at +0, dwUnionChoice at +20, pFile at +24.
        for (uint32_t at = 0; at < 0x30; at += 4) r.mem.w32(data + at, 0);
        r.mem.w32(data, 0x30); r.mem.w32(data + 20, choice); r.mem.w32(data + 24, file);
        r.mem.w32(file, 16); r.mem.w32(file + 4, r.g.put_wstr(path));
        return r.call("wintrust.dll", "WinVerifyTrust", {0, guid, data});
    };
    EXPECT(verify(u"C:\\Game\\app.exe") == 0, "the running executable");
    EXPECT(verify(u"c:/game/APP.EXE") == 0, "case and separators are normalized");
    EXPECT(verify(u"C:\\Game\\platforms\\plug.dll") == 0, "a mapped DLL");
    EXPECT(verify(u"C:\\Game\\other.dll") == kNoProvider, "an unmapped file");
    EXPECT(verify(u"") == kNoProvider, "an empty path");
    EXPECT(verify(u"C:\\Game\\app.exe", 2) == kNoProvider, "another union choice");
    // Steam provider modules count only once the launcher staged them.
    EXPECT(verify(u"C:\\Staged\\steamclient.dll") == kNoProvider, "an unstaged steamclient.dll");
    r.g.module_paths["steamclient.dll"] = "C:\\Staged\\steamclient.dll";
    EXPECT(verify(u"C:\\Staged\\steamclient.dll") == 0, "a staged steamclient.dll");
    EXPECT(verify(u"C:\\Staged\\steamclient64.dll") == kNoProvider, "steamclient64.dll stays untrusted until staged");
    // The legacy steam.dll is trusted by its file name only once a staged Steam client serves it.
    EXPECT(verify(u"C:\\Elsewhere\\steam.dll") == kNoProvider, "an unstaged steam.dll stays fail-closed");
    r.reg.add("steam.dll", "SteamStartup", Conv::Cdecl, 0, [](Cpu&) -> uint32_t { return 0; });
    EXPECT(verify(u"C:\\Elsewhere\\Steam.DLL") == 0 && verify(u"steam.dll") == 0, "a staged steam.dll");
    EXPECT(verify(u"C:\\Elsewhere\\steam.dll.bak") == kNoProvider && verify(u"C:\\Elsewhere\\mysteam.dll") == kNoProvider, "only the exact file name matches");
    EXPECT(verify(u"C:\\Elsewhere\\other.dll") == kNoProvider, "a staged steam.dll does not open other files");
    // Data laid out at the old offsets (union choice at +24, pFile at +28) fails closed.
    for (uint32_t at = 0; at < 0x30; at += 4) r.mem.w32(data + at, 0);
    r.mem.w32(data, 0x30); r.mem.w32(data + 24, 1); r.mem.w32(data + 28, file);
    r.mem.w32(file, 16); r.mem.w32(file + 4, r.g.put_wstr(u"C:\\Game\\app.exe"));
    EXPECT(r.call("wintrust.dll", "WinVerifyTrust", {0, guid, data}) == kNoProvider, "wrong offsets fail closed");
    // Another action GUID, a short or unreadable structure, a missing file info.
    r.mem.w8(guid + 15, 0xef);
    EXPECT(verify(u"C:\\Game\\app.exe") == kNoProvider, "another action GUID");
    r.mem.w8(guid + 15, 0xee);
    r.mem.w32(data, 0x30); r.mem.w32(data + 20, 1); r.mem.w32(data + 24, kUnmapped);
    EXPECT(r.call("wintrust.dll", "WinVerifyTrust", {0, guid, data}) == kNoProvider, "unreadable WINTRUST_FILE_INFO");
    r.mem.w32(data + 24, file); r.mem.w32(data, 0x10);
    EXPECT(r.call("wintrust.dll", "WinVerifyTrust", {0, guid, data}) == kNoProvider, "short WINTRUST_DATA");
    r.mem.w32(data, 0x30); r.mem.w32(file, 8);
    EXPECT(r.call("wintrust.dll", "WinVerifyTrust", {0, guid, data}) == kNoProvider, "short WINTRUST_FILE_INFO");
    r.mem.w32(file, 16); r.mem.w32(file + 4, kUnmapped);
    EXPECT(r.call("wintrust.dll", "WinVerifyTrust", {0, guid, data}) == kNoProvider, "unreadable path");
    EXPECT(r.call("wintrust.dll", "WinVerifyTrust", {0, guid, 0}) != 0, "NULL WINTRUST_DATA is not trusted");
}

static void test_donor_names() {
    EXPECT(is_x86_runtime_dll("msvcp60.dll") && is_x86_runtime_dll("MSVCP60.DLL"), "msvcp60 is an x86 runtime donor");
    EXPECT(is_app_local_dll_blocked("msvcp60.dll"), "an app-local msvcp60 never shadows the donor");
    EXPECT(is_d3dx9_donor_dll("windowscodecs.dll") && is_d3dx9_donor_dll("WindowsCodecs.dll"), "windowscodecs is a d3dx9 donor");
    EXPECT(is_app_local_dll_blocked("windowscodecs.dll"), "an app-local windowscodecs never shadows the donor");
    EXPECT(!is_x86_runtime_dll("msvcp61.dll") && !is_d3dx9_donor_dll("windowscodecsext.dll"), "near names stay out");
}

// One executable section of raw_size bytes (page 0 all zero, page 1 optionally zero) and one zero data section.
static std::vector<uint8_t> zero_page_pe(uint32_t base, uint32_t text_raw, bool second_page_zero) {
    std::vector<uint8_t> f(0x200 + text_raw + 0x1000, 0);
    auto put = [&f](size_t at, uint32_t v, int n) { for (int i = 0; i < n; ++i) f[at + i] = uint8_t(v >> (8 * i)); };
    put(0, 0x5a4d, 2); put(0x3c, 0x80, 4);
    put(0x80, 0x4550, 4); put(0x84, 0x14c, 2); put(0x86, 2, 2); put(0x94, 224, 2); put(0x96, 0x2102, 2);
    const size_t opt = 0x98;
    put(opt, 0x10b, 2); put(opt + 28, base, 4); put(opt + 32, 0x1000, 4); put(opt + 36, 0x200, 4);
    put(opt + 56, 0x4000, 4); put(opt + 60, 0x200, 4); put(opt + 92, 16, 4);
    const size_t text = opt + 224, data = text + 40;
    std::memcpy(&f[text], ".text", 5); put(text + 8, 0x2000, 4); put(text + 12, 0x1000, 4);
    put(text + 16, text_raw, 4); put(text + 20, 0x200, 4); put(text + 36, 0x60000020u, 4);
    std::memcpy(&f[data], ".data", 5); put(data + 8, 0x1000, 4); put(data + 12, 0x3000, 4);
    put(data + 16, 0x1000, 4); put(data + 20, 0x200 + text_raw, 4); put(data + 36, 0xc0000040u, 4);
    if (!second_page_zero && text_raw >= 0x2000) f[0x200 + 0x1000 + 5] = 0xc3;
    return f;
}

static void test_zero_exec_pages() {
    Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W);
    ThunkTable table; map_thunk_page(mem, table);
    Registry reg;
    // Page 0 of .text is zero, page 1 holds a byte: one zero page. The zero .data section is not executable and is not counted.
    EXPECT(load_pe32(mem, table, reg, zero_page_pe(0x300A0000u, 0x2000, false)).zero_exec_pages == 1, "one zero page of two");
    EXPECT(load_pe32(mem, table, reg, zero_page_pe(0x300B0000u, 0x2000, true)).zero_exec_pages == 2, "two zero pages");
    // A section of 0x1800 raw bytes has one full page and a half page: only the full one counts.
    EXPECT(load_pe32(mem, table, reg, zero_page_pe(0x300C0000u, 0x1800, true)).zero_exec_pages == 1, "a partial page is not counted");
}

int main() {
    test_format_message();
    test_lstrlen();
    test_seh_walker();
    test_df_clear();
    test_movs_write_fault();
    test_entry_point_frame();
    test_dll_search();
    test_delay_load();
    test_win_verify_trust();
    test_donor_names();
    test_zero_exec_pages();
    if (failures == 0) std::printf("X86-WAVE13B-RUNTIME PASS\n");
    return failures ? 1 : 0;
}
