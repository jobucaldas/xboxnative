// SPDX-License-Identifier: GPL-3.0-or-later
// Focused route tests for all 74 Wave 5B PE32 kernel32.dll tail exports.
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <set>
#include <string>
#include <vector>
#include "../host/x86/x86_guest.h"
#include "../host/x86/x86_k32_tail.h"

using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

struct ExportSpec { const char* name; unsigned argc; };

static constexpr ExportSpec kExpected[74] = {
    {"ActivateActCtx", 2},
    {"AddVectoredExceptionHandler", 2},
    {"AssignProcessToJobObject", 2},
    {"CheckRemoteDebuggerPresent", 2},
    {"CompareFileTime", 2},
    {"CompareStringOrdinal", 5},
    {"ConvertDefaultLocale", 1},
    {"CreateActCtxW", 1},
    {"CreateFile2", 5},
    {"CreateJobObjectW", 2},
    {"CreateProcessA", 10},
    {"CreateWaitableTimerA", 3},
    {"DeactivateActCtx", 2},
    {"EnumDateFormatsExA", 3},  // Win32 DATEFMT_ENUMPROCEXA, LCID, DWORD
    {"EnumSystemLocalesA", 2},
    {"GetCPInfoExA", 3},
    {"GetComputerNameA", 2},
    {"GetCurrencyFormatW", 6},
    {"GetGeoInfoW", 5},
    {"GetHandleInformation", 2},
    {"GetLogicalDriveStringsW", 2},
    {"GetNamedPipeServerProcessId", 2},
    {"GetProcessHandleCount", 2},
    {"GetProcessTimes", 5},
    {"GetShortPathNameA", 3},
    {"GetSystemDefaultUILanguage", 0},
    {"GetSystemTimes", 3},
    {"GetUserPreferredUILanguages", 4},
    {"GetVolumeNameForVolumeMountPointW", 3},
    {"GetVolumePathNameW", 3},
    {"GetVolumePathNamesForVolumeNameW", 4},
    {"GlobalAddAtomW", 1},
    {"GlobalDeleteAtom", 1},
    {"GlobalFindAtomW", 1},
    {"GlobalHandle", 1},
    {"GlobalReAlloc", 3},
    {"GlobalSize", 1},
    {"HeapLock", 1},
    {"HeapUnlock", 1},
    {"InitOnceBeginInitialize", 4},
    {"InitOnceComplete", 3},
    {"IsBadWritePtr", 2},
    {"IsWow64Process", 2},
    {"K32GetModuleInformation", 4},
    {"K32GetProcessMemoryInfo", 3},
    {"LocalFileTimeToFileTime", 2},
    {"LocalReAlloc", 3},
    {"Module32FirstW", 2},
    {"Module32NextW", 2},
    {"OpenMutexW", 3},
    {"QueueUserAPC", 3},
    {"ReadDirectoryChangesW", 8},
    {"ReadFileEx", 5},
    {"RegisterWaitForSingleObject", 6},
    {"ReleaseActCtx", 1},
    {"RemoveVectoredExceptionHandler", 1},
    {"SetFileInformationByHandle", 4},
    {"SetInformationJobObject", 4},
    {"SetPriorityClass", 2},
    {"SetProcessAffinityMask", 2},
    {"SetThreadIdealProcessor", 2},
    {"SetThreadPriorityBoost", 2},
    {"SetThreadStackGuarantee", 1},
    {"SetWaitableTimer", 6},
    {"TerminateThread", 2},
    {"Thread32First", 2},
    {"Thread32Next", 2},
    {"TzSpecificLocalTimeToSystemTime", 3},
    {"UnregisterWaitEx", 2},
    {"WaitNamedPipeW", 2},
    {"WriteFileEx", 5},
    {"lstrcmpA", 2},
    {"lstrcpyA", 2},
    {"lstrlenA", 1},
};

int main() {
    Memory mem;
    mem.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X);
    mem.map(0x40000, 0x1000, PROT_R);
    mem.map(0x41000, 0x1000, PROT_R | PROT_COW);
    mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);

    uint64_t fake_tick = 1000;
    ThunkTable table;
    Host host;
    host.tick_count = [&]() { return fake_tick; };
    Registry reg;
    Guest g(mem, host, reg);
    g.cur_teb = TEB_ADDR;
    g.register_all();

    // Verify none of the 74 tail exports collide with Guest::register_all().
    std::set<std::pair<std::string, std::string>> before;
    for (const auto& kv : reg.map) before.insert(kv.first);
    for (const auto& spec : kExpected) {
        const auto key = std::make_pair(std::string("kernel32.dll"), Registry::key_sym(spec.name));
        CHECK(before.count(key) == 0);
    }

    register_k32_tail(g);

    std::set<std::pair<std::string, std::string>> added;
    for (const auto& kv : reg.map) {
        if (!before.count(kv.first)) added.insert(kv.first);
    }
    CHECK(added.size() == 74);
    for (const auto& spec : kExpected) {
        const auto key = std::make_pair(std::string("kernel32.dll"), Registry::key_sym(spec.name));
        CHECK(added.count(key) == 1);
        auto it = reg.map.find(key);
        CHECK(it != reg.map.end());
        if (it != reg.map.end()) {
            CHECK(it->second.conv == Conv::Stdcall);
            CHECK(it->second.argc == spec.argc);
        }
    }

    Cpu cpu(mem, table);
    cpu.reg[ESP] = 0x2F000;
    cpu.fs_base = TEB_ADDR;
    auto call = [&](const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
        auto it = reg.map.find({"kernel32.dll", Registry::key_sym(name)});
        CHECK(it != reg.map.end());
        if (it == reg.map.end()) return 0xDEADBEEFu;
        CHECK(it->second.argc == args.size());
        unsigned i = 0;
        for (uint32_t v : args) mem.w32(cpu.reg[ESP] + 4 + 4 * i++, v);
        mem.w32(cpu.fs_base + 0x34, 0xCAFEu);
        return it->second.fn(cpu);
    };
    auto err = [&]() { return mem.r32(cpu.fs_base + 0x34); };
    const uint32_t scratch = 0x5000;

    // 1. Activation contexts
    {
        CHECK(call("CreateActCtxW", {0}) == 0xFFFFFFFFu && err() == 87);
        mem.w32(scratch, 20);
        CHECK(call("CreateActCtxW", {scratch}) == 0xFFFFFFFFu && err() == 87);
        mem.w32(scratch, 32);
        const uint32_t ctx = call("CreateActCtxW", {scratch});
        CHECK(ctx != 0 && ctx != 0xFFFFFFFFu && err() == 0);
        const uint32_t cookie_p = scratch + 64;
        CHECK(call("ActivateActCtx", {ctx, 0}) == 0 && err() == 87);
        CHECK(call("ActivateActCtx", {0x12345678u, cookie_p}) == 0 && err() == 6);
        CHECK(call("ActivateActCtx", {0xFFFFFFFFu, cookie_p}) == 0 && err() == 6);
        CHECK(call("ActivateActCtx", {ctx, cookie_p}) == 1 && err() == 0);
        const uint32_t c1 = mem.r32(cookie_p);
        CHECK(c1 != 0);
        CHECK(call("ActivateActCtx", {0, cookie_p}) == 1 && err() == 0);
        const uint32_t c2 = mem.r32(cookie_p);
        CHECK(c2 != c1);
        CHECK(call("DeactivateActCtx", {2, c2}) == 0 && err() == 87);
        CHECK(call("DeactivateActCtx", {0, c2}) == 1 && err() == 0);
        CHECK(call("DeactivateActCtx", {0, c1}) == 1 && err() == 0);
        CHECK(call("DeactivateActCtx", {0, c1}) == 0 && err() == 87);
        CHECK(call("DeactivateActCtx", {0, 0}) == 1 && err() == 0);
        CHECK(call("ReleaseActCtx", {ctx}) == 0);
        CHECK(call("ActivateActCtx", {ctx, cookie_p}) == 0 && err() == 6);
        CHECK(call("ReleaseActCtx", {0}) == 0);
        // CloseHandle cleans up activation-context handles tracked by K32TailState.
        mem.w32(scratch, 32);
        const uint32_t ctx2 = call("CreateActCtxW", {scratch});
        CHECK(ctx2 != 0 && ctx2 != 0xFFFFFFFFu);
        CHECK(call("CloseHandle", {ctx2}) == 1 && err() == 0);
        CHECK(call("ActivateActCtx", {ctx2, cookie_p}) == 0 && err() == 6);
    }

    // 2. Vectored exception handlers (honest refusal)
    {
        CHECK(call("AddVectoredExceptionHandler", {1, 0}) == 0 && err() == 120);
        CHECK(call("AddVectoredExceptionHandler", {0, 0x00401000u}) == 0 && err() == 120);
        CHECK(call("AddVectoredExceptionHandler", {1, 0x00402000u}) == 0 && err() == 120);
        CHECK(call("RemoveVectoredExceptionHandler", {0x7A100001u}) == 0 && err() == 6);
        CHECK(call("RemoveVectoredExceptionHandler", {0}) == 0 && err() == 6);
    }

    // 3. Job objects
    {
        const uint32_t jname = g.put_wstr(u"MyJob");
        const uint32_t j1 = call("CreateJobObjectW", {0, jname});
        CHECK(j1 != 0 && err() == 0);
        const uint32_t j1_dup = call("CreateJobObjectW", {0, jname});
        CHECK(j1_dup == j1 && err() == 183);
        const uint32_t j2 = call("CreateJobObjectW", {0, 0});
        CHECK(j2 != 0 && j2 != j1 && err() == 0);
        CHECK(call("AssignProcessToJobObject", {0x1234, 0xFFFFFFFFu}) == 0 && err() == 6);
        CHECK(call("AssignProcessToJobObject", {j1, 0x1234}) == 0 && err() == 6);
        CHECK(call("AssignProcessToJobObject", {j1, 0xFFFFFFFFu}) == 1 && err() == 0);
        CHECK(call("AssignProcessToJobObject", {j1, 0xFFFFFFFFu}) == 1 && err() == 0);
        CHECK(call("AssignProcessToJobObject", {j2, 0xFFFFFFFFu}) == 0 && err() == 5);
        mem.w32(scratch, 0x11223344u);
        CHECK(call("SetInformationJobObject", {j1, 9, scratch, 4}) == 1 && err() == 0);
        CHECK(call("SetInformationJobObject", {0x1234, 9, scratch, 4}) == 0 && err() == 6);
        CHECK(call("SetInformationJobObject", {j1, 9, 0, 4}) == 0 && err() == 87);
        CHECK(call("SetInformationJobObject", {j1, 9, scratch, 0}) == 0 && err() == 87);
        CHECK(call("SetInformationJobObject", {j1, 9, scratch, 8192}) == 0 && err() == 87);
        // CloseHandle removes the job handle, clears assignment, and unregisters its name.
        CHECK(call("CloseHandle", {j1}) == 1 && err() == 0);
        const uint32_t j1_new = call("CreateJobObjectW", {0, jname});
        CHECK(j1_new != 0 && j1_new != j1 && err() == 0);
        CHECK(call("AssignProcessToJobObject", {j1_new, 0xFFFFFFFFu}) == 1 && err() == 0);
        CHECK(call("CloseHandle", {j1_new}) == 1 && err() == 0);
        CHECK(call("CloseHandle", {j2}) == 1 && err() == 0);
    }

    // 4. InitOnceBeginInitialize / InitOnceComplete
    {
        const uint32_t once = scratch + 0x100, pending = scratch + 0x104, ctx_out = scratch + 0x108;
        mem.w32(once, 0);
        CHECK(call("InitOnceBeginInitialize", {0, 0, pending, ctx_out}) == 0 && err() == 87);
        CHECK(call("InitOnceBeginInitialize", {once, 3, pending, ctx_out}) == 0 && err() == 87);
        CHECK(call("InitOnceBeginInitialize", {once, 1, pending, ctx_out}) == 0 && err() == 31);  // CHECK_ONLY
        CHECK(call("InitOnceBeginInitialize", {once, 0, pending, ctx_out}) == 1 && mem.r32(pending) == 1);
        CHECK(call("InitOnceBeginInitialize", {once, 0, pending, ctx_out}) == 0 && err() == 87);  // re-entrant sync
        CHECK(call("InitOnceComplete", {once, 4, 0x1234u}) == 0 && err() == 87);  // INIT_FAILED rejects non-null context
        CHECK(call("InitOnceComplete", {once, 4, 0}) == 1 && mem.r32(once) == 0);  // INIT_FAILED resets
        CHECK(call("InitOnceBeginInitialize", {once, 0, pending, ctx_out}) == 1 && mem.r32(pending) == 1);
        CHECK(call("InitOnceComplete", {once, 0, 0x12345679u}) == 0 && err() == 87);  // unaligned ctx
        CHECK(call("InitOnceComplete", {once, 0, 0x12345678u}) == 1 && err() == 0);
        mem.w32(pending, 9); mem.w32(ctx_out, 0);
        CHECK(call("InitOnceBeginInitialize", {once, 1, pending, ctx_out}) == 1 && mem.r32(pending) == 0 && mem.r32(ctx_out) == 0x12345678u);
        // Guest zeroes an InitOnce word completed by InitOnceComplete: must re-run fresh.
        mem.w32(once, 0);
        CHECK(call("InitOnceBeginInitialize", {once, 1, pending, ctx_out}) == 0 && err() == 31);
        CHECK(call("InitOnceBeginInitialize", {once, 0, pending, ctx_out}) == 1 && mem.r32(pending) == 1);
        CHECK(call("InitOnceComplete", {once, 0, 0x22334450u}) == 1 && err() == 0);
        CHECK(call("InitOnceBeginInitialize", {once, 1, pending, ctx_out}) == 1 && mem.r32(pending) == 0 && mem.r32(ctx_out) == 0x22334450u);
        // Async flow
        const uint32_t once2 = scratch + 0x110;
        mem.w32(once2, 0);
        CHECK(call("InitOnceBeginInitialize", {once2, 2, pending, ctx_out}) == 1 && mem.r32(pending) == 1);
        CHECK(call("InitOnceBeginInitialize", {once2, 2, pending, ctx_out}) == 1 && mem.r32(pending) == 1);
        CHECK(call("InitOnceComplete", {once2, 0, 0x2000u}) == 0 && err() == 87);
        CHECK(call("InitOnceComplete", {once2, 2, 0x2000u}) == 1 && err() == 0);
        CHECK(call("InitOnceComplete", {once2, 2, 0x3000u}) == 0 && err() == 31);
        CHECK(call("InitOnceBeginInitialize", {once2, 0, pending, ctx_out}) == 1 && mem.r32(pending) == 0 && mem.r32(ctx_out) == 0x2000u);
        // Interop with InitOnceExecuteOnce's init_once_context map
        const uint32_t once3 = scratch + 0x120;
        mem.w32(once3, 0);
        g.init_once_context[once3] = 0xCAFEBABEu;
        CHECK(call("InitOnceBeginInitialize", {once3, 1, pending, ctx_out}) == 1 && mem.r32(pending) == 0 && mem.r32(ctx_out) == 0xCAFEBABEu);
    }

    // 5. Global atoms
    {
        CHECK(call("GlobalAddAtomW", {0}) == 0 && err() == 87);
        CHECK(call("GlobalAddAtomW", {42}) == 42 && err() == 0);
        CHECK(call("GlobalFindAtomW", {42}) == 42 && err() == 0);
        CHECK(call("GlobalAddAtomW", {0xC000u}) == 0 && err() == 87);
        CHECK(call("GlobalAddAtomW", {0xFFFFu}) == 0 && err() == 87);
        CHECK(call("GlobalFindAtomW", {0xC000u}) == 0 && err() == 87);
        CHECK(call("GlobalFindAtomW", {0xFFFFu}) == 0 && err() == 87);
        CHECK(call("GlobalDeleteAtom", {42}) == 0 && err() == 0);
        CHECK(call("GlobalAddAtomW", {g.put_wstr(u"#123")}) == 123);
        CHECK(call("GlobalFindAtomW", {g.put_wstr(u"#123")}) == 123);
        CHECK(call("GlobalAddAtomW", {g.put_wstr(u"")}) == 0 && err() == 87);
        CHECK(call("GlobalAddAtomW", {g.put_wstr(std::u16string(256, u'A'))}) == 0 && err() == 87);
        const uint32_t name1 = g.put_wstr(u"WindowClass");
        const uint32_t name2 = g.put_wstr(u"windowclass");
        const uint16_t a1 = uint16_t(call("GlobalAddAtomW", {name1}));
        CHECK(a1 >= 0xC000u && err() == 0);
        CHECK(call("GlobalAddAtomW", {name2}) == a1);
        CHECK(call("GlobalFindAtomW", {name2}) == a1);
        CHECK(call("GlobalDeleteAtom", {a1}) == 0);
        CHECK(call("GlobalFindAtomW", {name1}) == a1);  // refcount still 1
        CHECK(call("GlobalDeleteAtom", {a1}) == 0);
        CHECK(call("GlobalFindAtomW", {name1}) == 0 && err() == 2);
        CHECK(call("GlobalDeleteAtom", {a1}) == a1 && err() == 2);
        // Non-ASCII case folding for atoms (Latin-1, Latin Ext-A, Greek, Cyrillic).
        const uint32_t ul = g.put_wstr(u"\u00e9\u010d\u03b1\u044f");
        const uint32_t uu = g.put_wstr(u"\u00c9\u010c\u0391\u042f");
        const uint16_t au = uint16_t(call("GlobalAddAtomW", {ul}));
        CHECK(au >= 0xC000u && err() == 0);
        CHECK(call("GlobalFindAtomW", {uu}) == au && err() == 0);
        CHECK(call("GlobalDeleteAtom", {au}) == 0);
    }

    // 6. GlobalHandle / GlobalSize / GlobalReAlloc / LocalReAlloc / HeapLock / HeapUnlock / IsBadWritePtr
    {
        CHECK(call("GlobalHandle", {0}) == 0 && err() == 87);
        CHECK(call("GlobalSize", {0}) == 0 && err() == 6);
        const uint32_t b1 = call("GlobalAlloc", {0, 16});
        const uint32_t b2 = call("GlobalAlloc", {0, 16});
        CHECK(call("GlobalHandle", {b1}) == b1 && err() == 0);
        CHECK(call("GlobalSize", {b1}) == 16 && err() == 0);
        mem.w32(b1, 0xAABBCCDDu);
        CHECK(call("GlobalReAlloc", {b1, 16, 0x0080u}) == b1);  // GMEM_MODIFY
        // Blocked by b2: non-moveable grow must fail; moveable grow must succeed with zero-init.
        CHECK(call("GlobalReAlloc", {b1, 64, 0}) == 0 && err() == 8);
        const uint32_t b1m = call("GlobalReAlloc", {b1, 64, 0x0002u | 0x0040u});
        CHECK(b1m != 0 && b1m != b1 && mem.r32(b1m) == 0xAABBCCDDu && mem.r32(b1m + 20) == 0);
        CHECK(call("GlobalSize", {b1m}) == 64);
        CHECK(call("GlobalSize", {b1}) == 0 && err() == 6);  // freed block rejected
        CHECK(call("GlobalReAlloc", {b1m, 0x10000000u, 0x0002u}) == 0 && err() == 8);
        // LocalReAlloc in-place growth at top of arena
        const uint32_t l1 = call("LocalAlloc", {0, 128});
        mem.w32(l1, 0x55667788u);
        const uint32_t l2 = call("LocalReAlloc", {l1, 160, 0x0040u});
        CHECK(l2 == l1 && mem.r32(l2) == 0x55667788u && mem.r32(l2 + 144) == 0 && call("GlobalSize", {l2}) == 160);
        // In-place growth into a freed following block
        const uint32_t f1 = call("LocalAlloc", {0, 256});
        const uint32_t f2 = call("LocalAlloc", {0, 64});
        const uint32_t f3 = call("LocalAlloc", {0, 256});
        call("GlobalFree", {f2});
        mem.w32(f1, 0x13579BDFu);
        const uint32_t f1g = call("LocalReAlloc", {f1, 288, 0x0040u});
        CHECK(f1g == f1 && mem.r32(f1g) == 0x13579BDFu && mem.r32(f1g + 272) == 0 && call("GlobalSize", {f1g}) == 288);
        CHECK(call("LocalReAlloc", {l2, 0, 0x0002u}) == 0 && err() == 0);  // MOVEABLE size 0 frees
        CHECK(call("GlobalSize", {l2}) == 0 && err() == 6);
        // Shrink must zero released tail so a later GMEM_ZEROINIT grow exposes no stale bytes.
        const uint32_t sh = call("GlobalAlloc", {0, 64});
        for (uint32_t off = 0; off < 64; off += 4) mem.w32(sh + off, 0xDEADBEEFu);
        CHECK(call("GlobalReAlloc", {sh, 16, 0}) == sh && err() == 0);
        CHECK(call("GlobalReAlloc", {sh, 48, 0x0040u}) == sh && err() == 0);
        CHECK(mem.r32(sh + 12) == 0xDEADBEEFu && mem.r32(sh + 16) == 0 && mem.r32(sh + 44) == 0);
        call("GlobalFree", {sh});
        call("GlobalFree", {f1g});
        call("GlobalFree", {f3});
        call("GlobalFree", {b2});
        call("GlobalFree", {b1m});

        // HeapLock / HeapUnlock
        const uint32_t ph = call("GetProcessHeap", {});
        CHECK(call("HeapLock", {0x1234}) == 0 && err() == 6);
        CHECK(call("HeapUnlock", {0x1234}) == 0 && err() == 6);
        CHECK(call("HeapUnlock", {ph}) == 0 && err() == 158);
        CHECK(call("HeapLock", {ph}) == 1 && err() == 0);
        CHECK(call("HeapLock", {ph}) == 1 && err() == 0);
        CHECK(call("HeapUnlock", {ph}) == 1 && err() == 0);
        CHECK(call("HeapUnlock", {ph}) == 1 && err() == 0);
        CHECK(call("HeapUnlock", {ph}) == 0 && err() == 158);

        // IsBadWritePtr
        CHECK(call("IsBadWritePtr", {0, 0}) == 0);
        CHECK(call("IsBadWritePtr", {scratch, 16}) == 0);
        CHECK(call("IsBadWritePtr", {0x40000, 16}) == 1);  // PROT_R only
        CHECK(call("IsBadWritePtr", {0x41000, 16}) == 0);  // PROT_R | PROT_COW
        CHECK(call("IsBadWritePtr", {0x50000, 16}) == 1);  // unmapped
        CHECK(call("IsBadWritePtr", {0xFFFFFFF8u, 16}) == 1);  // wraps 4 GiB
    }

    // 7. lstrcmpA / lstrcpyA / lstrlenA
    {
        const uint32_t a = g.put_str("abc"), b = g.put_str("abd"), hi = g.put_str("\x80");
        const uint32_t sa = g.put_str("a"), sB = g.put_str("B"), sA = g.put_str("A");
        CHECK(call("lstrcmpA", {0, 0}) == 0);
        CHECK(call("lstrcmpA", {0, a}) == 0xFFFFFFFFu);
        CHECK(call("lstrcmpA", {a, 0}) == 1u);
        CHECK(call("lstrcmpA", {a, a}) == 0);
        CHECK(call("lstrcmpA", {a, b}) == 0xFFFFFFFFu);
        CHECK(call("lstrcmpA", {b, a}) == 1u);
        CHECK(call("lstrcmpA", {sa, sB}) == 0xFFFFFFFFu);  // linguistic: "a" < "B"
        CHECK(call("lstrcmpA", {sB, sa}) == 1u);
        CHECK(call("lstrcmpA", {sa, sA}) == 0xFFFFFFFFu);  // lowercase before uppercase
        CHECK(call("lstrcmpA", {hi, a}) == 1u);
        // Routes through host.nls_call when attached.
        bool saw_nls = false;
        host.nls_call = [&](const Host::NlsRequest& req) -> Host::NlsResponse {
            saw_nls = (req.operation == Host::NlsOperation::CompareStringA &&
                       req.locale == 0x400u && req.flags == 0u &&
                       req.input_length == -1 && req.input2_length == -1);
            return Host::NlsResponse{1u, 0u, false, {}};  // CSTR_LESS_THAN -> -1
        };
        CHECK(call("lstrcmpA", {sa, sB}) == 0xFFFFFFFFu && saw_nls);
        saw_nls = false;
        CHECK(call("lstrcmpA", {0, a}) == 0xFFFFFFFFu && !saw_nls);
        CHECK(call("lstrcmpA", {a, 0}) == 1u && !saw_nls);
        CHECK(call("lstrcmpA", {0, 0}) == 0u && !saw_nls);
        host.nls_call = nullptr;
        CHECK(call("lstrlenA", {0}) == 0);
        CHECK(call("lstrlenA", {a}) == 3);
        const uint32_t dst = scratch + 0x200;
        CHECK(call("lstrcpyA", {0, a}) == 0);
        CHECK(call("lstrcpyA", {dst, 0}) == 0);
        CHECK(call("lstrcpyA", {0x40000, a}) == 0);  // read-only destination
        CHECK(call("lstrcpyA", {dst, b}) == dst && g.str(dst) == "abd");
    }

    // 8. Time & timezone
    {
        const uint32_t ft1 = scratch + 0x300, ft2 = scratch + 0x308;
        mem.w64(ft1, 1000ull); mem.w64(ft2, 2000ull);
        CHECK(call("CompareFileTime", {ft1, ft2}) == 0xFFFFFFFFu);
        CHECK(call("CompareFileTime", {ft2, ft1}) == 1u);
        CHECK(call("CompareFileTime", {ft1, ft1}) == 0);
        CHECK(call("LocalFileTimeToFileTime", {0, ft2}) == 0 && err() == 87);
        CHECK(call("LocalFileTimeToFileTime", {ft1, ft2}) == 1 && mem.r64(ft2) == 1000ull);

        const uint32_t tz = scratch + 0x320, st_in = scratch + 0x3E0, st_out = scratch + 0x3F0;
        mem.w32(tz, uint32_t(int32_t(180)));  // UTC-3 (bias = +180 min)
        const uint16_t local_dt[8] = {2026, 12, 0, 31, 22, 30, 15, 500};
        for (uint32_t i = 0; i < 8; ++i) mem.w(st_in + i * 2, local_dt[i], 2);
        CHECK(call("TzSpecificLocalTimeToSystemTime", {tz, st_in, st_out}) == 1 && err() == 0);
        CHECK(mem.r(st_out + 0, 2) == 2027 && mem.r(st_out + 2, 2) == 1 && mem.r(st_out + 6, 2) == 1 &&
              mem.r(st_out + 8, 2) == 1 && mem.r(st_out + 10, 2) == 30 && mem.r(st_out + 12, 2) == 15 &&
              mem.r(st_out + 14, 2) == 500);
        mem.w(st_in + 2, 13, 2);  // invalid month
        CHECK(call("TzSpecificLocalTimeToSystemTime", {tz, st_in, st_out}) == 0 && err() == 87);

        // DST transition rules: US Eastern (Bias=300, StdBias=0, DstBias=-60).
        const uint32_t tz_us = scratch + 0x240;
        for (uint32_t off = 0; off < 172; off += 4) mem.w32(tz_us + off, 0);
        mem.w32(tz_us + 0, 300);  // Bias
        const uint16_t std_us[8] = {0, 11, 0, 1, 2, 0, 0, 0};  // 1st Sunday in Nov at 02:00
        const uint16_t dst_us[8] = {0, 3, 0, 2, 2, 0, 0, 0};   // 2nd Sunday in Mar at 02:00
        for (uint32_t i = 0; i < 8; ++i) {
            mem.w(tz_us + 68 + i * 2, std_us[i], 2);
            mem.w(tz_us + 152 + i * 2, dst_us[i], 2);
        }
        mem.w32(tz_us + 84, 0);                              // StandardBias
        mem.w32(tz_us + 168, uint32_t(int32_t(-60)));        // DaylightBias
        auto set_st = [&](const uint16_t v[8]) { for (uint32_t i = 0; i < 8; ++i) mem.w(st_in + i * 2, v[i], 2); };
        const uint16_t jan_est[8] = {2026, 1, 0, 15, 12, 0, 0, 0};
        set_st(jan_est);
        CHECK(call("TzSpecificLocalTimeToSystemTime", {tz_us, st_in, st_out}) == 1 && mem.r(st_out + 8, 2) == 17);
        const uint16_t jul_edt[8] = {2026, 7, 0, 15, 12, 0, 0, 0};
        set_st(jul_edt);
        CHECK(call("TzSpecificLocalTimeToSystemTime", {tz_us, st_in, st_out}) == 1 && mem.r(st_out + 8, 2) == 16);
        const uint16_t pre_spring[8] = {2026, 3, 0, 8, 1, 30, 0, 0};
        set_st(pre_spring);
        CHECK(call("TzSpecificLocalTimeToSystemTime", {tz_us, st_in, st_out}) == 1 && mem.r(st_out + 8, 2) == 6 && mem.r(st_out + 10, 2) == 30);
        const uint16_t post_spring[8] = {2026, 3, 0, 8, 3, 0, 0, 0};
        set_st(post_spring);
        CHECK(call("TzSpecificLocalTimeToSystemTime", {tz_us, st_in, st_out}) == 1 && mem.r(st_out + 8, 2) == 7);
        const uint16_t ambig_fall[8] = {2026, 11, 0, 1, 1, 30, 0, 0};
        set_st(ambig_fall);
        CHECK(call("TzSpecificLocalTimeToSystemTime", {tz_us, st_in, st_out}) == 1 && mem.r(st_out + 8, 2) == 6 && mem.r(st_out + 10, 2) == 30);
        // Absolute year format.
        const uint32_t tz_abs = scratch + 0x180;
        for (uint32_t off = 0; off < 172; off += 4) mem.w32(tz_abs + off, 0);
        mem.w32(tz_abs + 0, uint32_t(int32_t(-60)));  // UTC+1
        const uint16_t dst_abs[8] = {2026, 3, 0, 29, 2, 0, 0, 0};
        const uint16_t std_abs[8] = {2026, 10, 0, 25, 3, 0, 0, 0};
        for (uint32_t i = 0; i < 8; ++i) {
            mem.w(tz_abs + 68 + i * 2, std_abs[i], 2);
            mem.w(tz_abs + 152 + i * 2, dst_abs[i], 2);
        }
        mem.w32(tz_abs + 168, uint32_t(int32_t(-60)));
        const uint16_t mar_summer[8] = {2026, 3, 0, 29, 12, 0, 0, 0};
        set_st(mar_summer);
        CHECK(call("TzSpecificLocalTimeToSystemTime", {tz_abs, st_in, st_out}) == 1 && mem.r(st_out + 8, 2) == 10);
        // Relative wDay=5 (last Sunday of month) format: EU CET/CEST 2026 (Mar 29 / Oct 25).
        const uint16_t dst_last[8] = {0, 3, 0, 5, 2, 0, 0, 0};
        const uint16_t std_last[8] = {0, 10, 0, 5, 3, 0, 0, 0};
        for (uint32_t i = 0; i < 8; ++i) {
            mem.w(tz_abs + 68 + i * 2, std_last[i], 2);
            mem.w(tz_abs + 152 + i * 2, dst_last[i], 2);
        }
        const uint16_t mar_pre_eu[8] = {2026, 3, 0, 28, 12, 0, 0, 0};
        set_st(mar_pre_eu);
        CHECK(call("TzSpecificLocalTimeToSystemTime", {tz_abs, st_in, st_out}) == 1 && mem.r(st_out + 8, 2) == 11);
        set_st(mar_summer);
        CHECK(call("TzSpecificLocalTimeToSystemTime", {tz_abs, st_in, st_out}) == 1 && mem.r(st_out + 8, 2) == 10);
        // Southern hemisphere relative rule (DST spans New Year).
        const uint32_t tz_sh = scratch + 0x600;
        for (uint32_t off = 0; off < 172; off += 4) mem.w32(tz_sh + off, 0);
        mem.w32(tz_sh + 0, uint32_t(int32_t(-600)));  // UTC+10
        const uint16_t dst_sh[8] = {0, 10, 0, 1, 2, 0, 0, 0};
        const uint16_t std_sh[8] = {0, 4, 0, 1, 3, 0, 0, 0};
        for (uint32_t i = 0; i < 8; ++i) {
            mem.w(tz_sh + 68 + i * 2, std_sh[i], 2);
            mem.w(tz_sh + 152 + i * 2, dst_sh[i], 2);
        }
        mem.w32(tz_sh + 168, uint32_t(int32_t(-60)));
        const uint16_t jan_sh[8] = {2026, 1, 0, 15, 12, 0, 0, 0};
        set_st(jan_sh);
        CHECK(call("TzSpecificLocalTimeToSystemTime", {tz_sh, st_in, st_out}) == 1 && mem.r(st_out + 8, 2) == 1);
        const uint16_t jul_sh[8] = {2026, 7, 0, 15, 12, 0, 0, 0};
        set_st(jul_sh);
        CHECK(call("TzSpecificLocalTimeToSystemTime", {tz_sh, st_in, st_out}) == 1 && mem.r(st_out + 8, 2) == 2);

        fake_tick = 1250;
        const uint32_t t0 = scratch + 0x400, t1 = scratch + 0x408, t2 = scratch + 0x410, t3 = scratch + 0x418;
        CHECK(call("GetProcessTimes", {0x1234, t0, t1, t2, t3}) == 0 && err() == 6);
        CHECK(call("GetProcessTimes", {0xFFFFFFFFu, t0, t1, t2, t3}) == 1 && mem.r64(t0) != 0 &&
              mem.r64(t1) == 0 && mem.r64(t3) == 2500000ull);
        CHECK(call("GetSystemTimes", {t0, t1, t2}) == 1 && mem.r64(t0) == 0 && mem.r64(t1) == 0 &&
              mem.r64(t2) == 2500000ull);
    }

    // 9. NLS / locale / geo / UI language
    {
        const uint32_t w1 = g.put_wstr(u"Hello"), w2 = g.put_wstr(u"hello"), wu = g.put_wstr(u"_");
        CHECK(call("CompareStringOrdinal", {w1, 0xFFFFFFFFu, w2, 0xFFFFFFFFu, 1}) == 2);
        CHECK(call("CompareStringOrdinal", {w1, 0xFFFFFFFFu, w2, 0xFFFFFFFFu, 0}) == 1);  // 'H' < 'h'
        CHECK(call("CompareStringOrdinal", {w1, 2, w2, 2, 1}) == 2);
        CHECK(call("CompareStringOrdinal", {w1, 3, w2, 2, 1}) == 3);
        CHECK(call("CompareStringOrdinal", {w2, 1, wu, 1, 1}) == 1);  // uppercase 'H' (0x48) < '_' (0x5F)
        CHECK(call("CompareStringOrdinal", {g.put_wstr(u"\u00e9\u010d\u03b1\u03c2\u0451\u044f"), 0xFFFFFFFFu,
                                            g.put_wstr(u"\u00c9\u010c\u0391\u03a3\u0401\u042f"), 0xFFFFFFFFu, 1}) == 2);
        CHECK(call("CompareStringOrdinal", {g.put_wstr(u"\u00e9"), 1, g.put_wstr(u"\u00c9"), 1, 0}) == 3);
        CHECK(call("CompareStringOrdinal", {0, 0xFFFFFFFFu, w2, 0xFFFFFFFFu, 0}) == 0 && err() == 87);
        CHECK(call("CompareStringOrdinal", {w1, 0xFFFFFFFEu, w2, 0xFFFFFFFFu, 0}) == 0 && err() == 87);

        CHECK(call("ConvertDefaultLocale", {0}) == 0x0409u);
        CHECK(call("ConvertDefaultLocale", {0x0400u}) == 0x0409u);
        CHECK(call("ConvertDefaultLocale", {0x0800u}) == 0x0409u);
        CHECK(call("ConvertDefaultLocale", {0x007Fu}) == 0x007Fu);
        CHECK(call("ConvertDefaultLocale", {0x0007u}) == 0x0407u);
        CHECK(call("ConvertDefaultLocale", {0x0004u}) == 0x0804u);
        CHECK(call("ConvertDefaultLocale", {0x00010409u}) == 0x00010409u);

        const uint32_t cpinfo = scratch + 0x500;
        CHECK(call("GetCPInfoExA", {65001, 0, cpinfo}) == 1 && mem.r32(cpinfo) == 4 && mem.r32(cpinfo + 20) == 65001);
        CHECK(call("GetCPInfoExA", {0, 0, cpinfo}) == 1 && mem.r32(cpinfo) == 1 && mem.r32(cpinfo + 20) == 1252);
        CHECK(call("GetCPInfoExA", {1200, 0, cpinfo}) == 0 && err() == 87);
        CHECK(call("GetCPInfoExA", {1252, 1, cpinfo}) == 0 && err() == 87);

        const uint32_t cur_out = scratch + 0x700;
        const uint32_t val_pos = g.put_wstr(u"1234.567"), val_neg = g.put_wstr(u"-12.3");
        CHECK(call("GetCurrencyFormatW", {0x0409, 0, val_pos, 0, 0, 0}) == 10);  // "$1,234.57\0"
        CHECK(call("GetCurrencyFormatW", {0x0409, 0, val_pos, 0, cur_out, 5}) == 0 && err() == 122);
        CHECK(call("GetCurrencyFormatW", {0x0409, 0, val_pos, 0, cur_out, 10}) == 10 && g.wstr(cur_out) == u"$1,234.57");
        CHECK(call("GetCurrencyFormatW", {0x0409, 0, val_neg, 0, cur_out, 32}) == 9 && g.wstr(cur_out) == u"($12.30)");
        // Custom CURRENCYFMTW: grouping 32, EUR symbol, neg order 1
        const uint32_t fmt = scratch + 0x780;
        mem.w32(fmt + 0, 2); mem.w32(fmt + 4, 1); mem.w32(fmt + 8, 32);
        mem.w32(fmt + 12, g.put_wstr(u",")); mem.w32(fmt + 16, g.put_wstr(u"."));
        mem.w32(fmt + 20, 1); mem.w32(fmt + 24, 3); mem.w32(fmt + 28, g.put_wstr(u"EUR"));
        CHECK(call("GetCurrencyFormatW", {0x0409, 1, val_pos, fmt, cur_out, 32}) == 0 && err() == 1004);
        CHECK(call("GetCurrencyFormatW", {0x0409, 0, g.put_wstr(u"123456.5"), fmt, cur_out, 32}) > 0 &&
              g.wstr(cur_out) == u"1.23.456,50 EUR");
        CHECK(call("GetCurrencyFormatW", {0x0409, 0, g.put_wstr(u"bad"), 0, cur_out, 32}) == 0 && err() == 87);
        CHECK(call("GetCurrencyFormatW", {0x0409, 0, g.put_wstr(std::u16string(1025, u'1')), 0, cur_out, 32}) == 0 && err() == 87);
        mem.w32(fmt + 20, 16);
        CHECK(call("GetCurrencyFormatW", {0x0409, 0, val_pos, fmt, cur_out, 32}) == 0 && err() == 87);
        mem.w32(fmt + 20, 1); mem.w32(fmt + 24, 4);
        CHECK(call("GetCurrencyFormatW", {0x0409, 0, val_pos, fmt, cur_out, 32}) == 0 && err() == 87);
        mem.w32(fmt + 24, 3); mem.w32(fmt + 28, g.put_wstr(std::u16string(65, u'$')));
        CHECK(call("GetCurrencyFormatW", {0x0409, 0, val_pos, fmt, cur_out, 32}) == 0 && err() == 87);

        const uint32_t geo_out = scratch + 0x800;
        CHECK(call("GetGeoInfoW", {244, 4, 0, 0, 0}) == 3);
        CHECK(call("GetGeoInfoW", {244, 4, geo_out, 2, 0}) == 0 && err() == 122);
        CHECK(call("GetGeoInfoW", {244, 4, geo_out, 3, 0}) == 3 && g.wstr(geo_out) == u"US");
        CHECK(call("GetGeoInfoW", {244, 11, geo_out, 8, 0}) == 4 && g.wstr(geo_out) == u"USD");
        CHECK(call("GetGeoInfoW", {999, 4, geo_out, 8, 0}) == 0 && err() == 87);

        CHECK(call("GetSystemDefaultUILanguage", {}) == 0x0409u);
        const uint32_t num_l = scratch + 0x840, cap_l = scratch + 0x844, buf_l = scratch + 0x850;
        mem.w32(cap_l, 0);
        CHECK(call("GetUserPreferredUILanguages", {0xC, num_l, 0, cap_l}) == 0 && err() == 87);
        CHECK(call("GetUserPreferredUILanguages", {0x8, num_l, 0, cap_l}) == 1 && mem.r32(num_l) == 1 && mem.r32(cap_l) == 7);
        mem.w32(cap_l, 4);
        CHECK(call("GetUserPreferredUILanguages", {0x8, num_l, buf_l, cap_l}) == 0 && err() == 122 && mem.r32(cap_l) == 7);
        mem.w32(cap_l, 7);
        CHECK(call("GetUserPreferredUILanguages", {0x8, num_l, buf_l, cap_l}) == 1 && g.wstr(buf_l) == u"en-US" && mem.r(buf_l + 12, 2) == 0);
        mem.w32(cap_l, 10);
        CHECK(call("GetUserPreferredUILanguages", {0x4, num_l, buf_l, cap_l}) == 1 && g.wstr(buf_l) == u"0409" && mem.r32(cap_l) == 6);
    }

    // 10. Process / module / drive / handle / thread config
    {
        const uint32_t out = scratch + 0x900;
        mem.w32(out, 1);
        CHECK(call("CheckRemoteDebuggerPresent", {0xFFFFFFFFu, out}) == 1 && mem.r32(out) == 0);
        CHECK(call("CheckRemoteDebuggerPresent", {0x1234, out}) == 0 && err() == 6);
        mem.w32(out, 1);
        CHECK(call("IsWow64Process", {0xFFFFFFFFu, out}) == 1 && mem.r32(out) == 0);
        CHECK(call("IsWow64Process", {0x1234, out}) == 0 && err() == 6);

        g.image_base = 0x00400000u; g.image_size = 0x20000u; g.image_entry = 0x00401000u;
        g.os_modules["kernel32.dll"] = 0x68000000u;
        CHECK(call("K32GetModuleInformation", {0xFFFFFFFFu, 0, out, 8}) == 0 && err() == 122);
        CHECK(call("K32GetModuleInformation", {0xFFFFFFFFu, 0, 0x40000, 12}) == 0 && err() == 998);
        CHECK(call("K32GetModuleInformation", {0xFFFFFFFFu, 0, 0x50000, 12}) == 0 && err() == 998);
        CHECK(call("K32GetModuleInformation", {0xFFFFFFFFu, 0, out, 12}) == 1 &&
              mem.r32(out) == 0x00400000u && mem.r32(out + 4) == 0x20000u && mem.r32(out + 8) == 0x00401000u);
        CHECK(call("K32GetModuleInformation", {0xFFFFFFFFu, 0x68000000u, out, 12}) == 1 &&
              mem.r32(out) == 0x68000000u && mem.r32(out + 4) == Guest::kOsModuleStride && mem.r32(out + 8) == 0);
        CHECK(call("K32GetModuleInformation", {0xFFFFFFFFu, 0x22220000u, out, 12}) == 0 && err() == 6);

        CHECK(call("K32GetProcessMemoryInfo", {0xFFFFFFFFu, out, 20}) == 0 && err() == 122);
        CHECK(call("K32GetProcessMemoryInfo", {0xFFFFFFFFu, out, 40}) == 1 &&
              mem.r32(out) == 40 && mem.r32(out + 12) >= 0x33000u && mem.r32(out + 8) >= mem.r32(out + 12));

        const uint32_t sz_p = scratch + 0x940, buf_p = scratch + 0x950;
        mem.w32(sz_p, 4);
        CHECK(call("GetComputerNameA", {buf_p, sz_p}) == 0 && err() == 111 && mem.r32(sz_p) == 11);
        CHECK(call("GetComputerNameA", {buf_p, sz_p}) == 1 && mem.r32(sz_p) == 10 && g.str(buf_p) == "XBOXNATIVE");

        CHECK(call("GetLogicalDriveStringsW", {2, buf_p}) == 5);
        CHECK(call("GetLogicalDriveStringsW", {16, buf_p}) == 4 && g.wstr(buf_p) == u"C:\\" && mem.r(buf_p + 8, 2) == 0);

        CHECK(call("GetVolumePathNameW", {g.put_wstr(u"d:\\games\\test.exe"), buf_p, 2}) == 0 && err() == 122);
        CHECK(call("GetVolumePathNameW", {g.put_wstr(u"d:\\games\\test.exe"), buf_p, 16}) == 1 && g.wstr(buf_p) == u"D:\\");
        CHECK(call("GetVolumePathNameW", {g.put_wstr(u"\\\\srv\\share\\dir\\f"), buf_p, 32}) == 1 && g.wstr(buf_p) == u"\\\\srv\\share\\");
        CHECK(call("GetVolumePathNameW", {g.put_wstr(u"relative\\file.txt"), buf_p, 16}) == 1 && g.wstr(buf_p) == u"C:\\");

        CHECK(call("GetHandleInformation", {Host::H_STDOUT, out}) == 1 && mem.r32(out) == 0);
        CHECK(call("GetHandleInformation", {0x1234, out}) == 0 && err() == 6);
        CHECK(call("GetProcessHandleCount", {0xFFFFFFFFu, out}) == 1 && mem.r32(out) >= 3);
        CHECK(call("GetProcessHandleCount", {0x1234, out}) == 0 && err() == 6);

        CHECK(call("SetPriorityClass", {0xFFFFFFFFu, 0x80}) == 1 && err() == 0);
        CHECK(call("SetPriorityClass", {0xFFFFFFFFu, 0x999}) == 0 && err() == 87);
        CHECK(call("SetProcessAffinityMask", {0xFFFFFFFFu, 1}) == 1 && err() == 0);
        CHECK(call("SetProcessAffinityMask", {0xFFFFFFFFu, 3}) == 0 && err() == 87);
        CHECK(call("SetThreadIdealProcessor", {0xFFFFFFFEu, 32}) == 0 && err() == 0);
        CHECK(call("SetThreadIdealProcessor", {0xFFFFFFFEu, 0}) == 0 && err() == 0);
        CHECK(call("SetThreadIdealProcessor", {0xFFFFFFFEu, 1}) == 0xFFFFFFFFu && err() == 87);
        CHECK(call("SetThreadPriorityBoost", {0xFFFFFFFEu, 1}) == 1 && err() == 0);
        CHECK(call("SetThreadPriorityBoost", {0x1234, 1}) == 0 && err() == 6);
        mem.w32(out, 5000);
        CHECK(call("SetThreadStackGuarantee", {out}) == 1 && mem.r32(out) == 0);
        mem.w32(out, 0);
        CHECK(call("SetThreadStackGuarantee", {out}) == 1 && mem.r32(out) == 8192);
        mem.w32(out, 0x01000000u);
        CHECK(call("SetThreadStackGuarantee", {out}) == 0 && err() == 87);
    }

    // 11. OpenMutexW / TerminateThread / QueueUserAPC
    {
        const uint32_t mname = g.put_wstr(u"TailMutex");
        CHECK(call("OpenMutexW", {0x00100001u, 0, 0}) == 0 && err() == 87);
        CHECK(call("OpenMutexW", {0x00100001u, 0, mname}) == 0 && err() == 2);
        const uint32_t mh = g.create_sync(Guest::SyncKind::Mutex, mname, true, false, false, 0, 0, 0);
        const uint32_t mh2 = call("OpenMutexW", {0x00100001u, 0, mname});
        CHECK(mh2 != 0 && mh2 != mh);
        g.close_sync(mh);
        g.close_sync(mh2);

        const uint32_t th = 0x71000001u, cur_th = 0x71000002u;
        mem.w32(TEB_ADDR + 0x24, 42);
        g.thread_ids[th] = 99;
        g.thread_ids[cur_th] = 42;
        g.pending_threads.push_back({th, 0x00401234u, 0});
        CHECK(call("TerminateThread", {0x1234, 77}) == 0 && err() == 6);
        CHECK(call("TerminateThread", {0xFFFFFFFEu, 55}) == 0 && err() == 50);
        CHECK(call("TerminateThread", {cur_th, 55}) == 0 && err() == 50);
        CHECK(call("TerminateThread", {th, 77}) == 1 && g.thread_exit_codes[th] == 77 && g.pending_threads.empty());
        CHECK(call("TerminateThread", {th, 88}) == 0 && err() == 6 && g.thread_exit_codes[th] == 77);
        CHECK(call("QueueUserAPC", {0, 0xFFFFFFFEu, 0}) == 0 && err() == 87);
        CHECK(call("QueueUserAPC", {0x00401234u, 0x1234, 0}) == 0 && err() == 6);
        CHECK(call("QueueUserAPC", {0x00401234u, 0xFFFFFFFEu, 0}) == 0 && err() == 120);
    }

    // 12. Honest failures for unsupported OS operations
    {
        const uint32_t out = scratch + 0xA00;
        const uint32_t wname = g.put_wstr(u"C:\\file.bin");
        const uint32_t aname = g.put_str("C:\\file.bin");
        CHECK(call("CreateFile2", {0, 0, 0, 3, 0}) == 0xFFFFFFFFu && err() == 87);
        mem.w32(out, 12);
        CHECK(call("CreateFile2", {wname, 0, 0, 3, out}) == 0xFFFFFFFFu && err() == 87);
        mem.w32(out, 24);
        CHECK(call("CreateFile2", {wname, 0, 0, 3, out}) == 0xFFFFFFFFu && err() == 120);

        mem.w32(out, 0xDEADBEEFu);
        CHECK(call("CreateProcessA", {aname, 0, 0, 0, 0, 0, 0, 0, 0, out}) == 0 && err() == 50 && mem.r32(out) == 0);
        CHECK(call("CreateProcessA", {0, 0, 0, 0, 0, 0, 0, 0, 0, out}) == 0 && err() == 87);

        CHECK(call("CreateWaitableTimerA", {0, 0, 0}) == 0 && err() == 120);
        CHECK(call("SetWaitableTimer", {1, 0, 0, 0, 0, 0}) == 0 && err() == 87);
        CHECK(call("SetWaitableTimer", {1, out, uint32_t(int32_t(-1)), 0, 0, 0}) == 0 && err() == 87);
        CHECK(call("SetWaitableTimer", {1, out, 0, 0, 0, 0}) == 0 && err() == 6);

        CHECK(call("EnumDateFormatsExA", {0, 0x0409, 0}) == 0 && err() == 87);
        CHECK(call("EnumDateFormatsExA", {0x00401000u, 0x0409, 0}) == 0 && err() == 120);
        CHECK(call("EnumSystemLocalesA", {0, 0}) == 0 && err() == 87);
        CHECK(call("EnumSystemLocalesA", {0x00401000u, 0}) == 0 && err() == 120);

        CHECK(call("GetNamedPipeServerProcessId", {Host::H_STDOUT, out}) == 0 && err() == 1);
        CHECK(call("GetNamedPipeServerProcessId", {0x1234, out}) == 0 && err() == 6);
        CHECK(call("GetShortPathNameA", {0, out, 16}) == 0 && err() == 87);
        CHECK(call("GetShortPathNameA", {g.put_str(""), out, 16}) == 0 && err() == 3);
        CHECK(call("GetShortPathNameA", {aname, out, 16}) == 0 && err() == 120);
        CHECK(call("GetVolumeNameForVolumeMountPointW", {wname, out, 64}) == 0 && err() == 120);
        mem.w32(out, 9);
        CHECK(call("GetVolumePathNamesForVolumeNameW", {wname, 0, 0, out}) == 0 && err() == 120 && mem.r32(out) == 0);

        mem.w32(out, 100);
        CHECK(call("Module32FirstW", {1, out}) == 0 && err() == 87);
        CHECK(call("Module32NextW", {1, out}) == 0 && err() == 87);
        mem.w32(out, 1064);
        CHECK(call("Module32FirstW", {1, out}) == 0 && err() == 6);
        CHECK(call("Module32NextW", {1, out}) == 0 && err() == 6);

        mem.w32(out, 16);
        CHECK(call("Thread32First", {1, out}) == 0 && err() == 87);
        CHECK(call("Thread32Next", {1, out}) == 0 && err() == 87);
        mem.w32(out, 28);
        CHECK(call("Thread32First", {1, out}) == 0 && err() == 6);
        CHECK(call("Thread32Next", {1, out}) == 0 && err() == 6);

        const uint32_t fh = g.add_file_handle(42);
        CHECK(call("ReadDirectoryChangesW", {0x1234, out, 64, 0, 1, 0, 0, 0}) == 0 && err() == 6);
        CHECK(call("ReadDirectoryChangesW", {fh, out, 64, 0, 1, 0, 0, 0}) == 0 && err() == 120);
        CHECK(call("ReadFileEx", {0x1234, out, 16, out, 0}) == 0 && err() == 6);
        CHECK(call("ReadFileEx", {fh, out, 16, 0, 0}) == 0 && err() == 87);
        CHECK(call("ReadFileEx", {fh, out, 16, out, 0}) == 0 && err() == 120);
        CHECK(call("WriteFileEx", {0x1234, out, 16, out, 0}) == 0 && err() == 6);
        CHECK(call("WriteFileEx", {Host::H_STDOUT, out, 16, 0, 0}) == 0 && err() == 87);
        CHECK(call("WriteFileEx", {fh, out, 16, out, 0}) == 0 && err() == 120);
        CHECK(call("SetFileInformationByHandle", {0x1234, 0, out, 8}) == 0 && err() == 6);
        CHECK(call("SetFileInformationByHandle", {fh, 0, 0, 8}) == 0 && err() == 87);
        CHECK(call("SetFileInformationByHandle", {fh, 0, out, 8}) == 0 && err() == 120);
        g.file_handles.erase(fh);

        mem.w32(out, 77);
        CHECK(call("RegisterWaitForSingleObject", {0, 1, 0x00401000u, 0, 100, 0}) == 0 && err() == 87);
        CHECK(call("RegisterWaitForSingleObject", {out, 1, 0x00401000u, 0, 100, 0}) == 0 && err() == 120 && mem.r32(out) == 0);
        CHECK(call("UnregisterWaitEx", {1, 0}) == 0 && err() == 6);
        CHECK(call("WaitNamedPipeW", {0, 0}) == 0 && err() == 87);
        CHECK(call("WaitNamedPipeW", {g.put_wstr(u"\\\\.\\pipe\\x"), 0}) == 0 && err() == 2);
    }

    std::printf("x86-k32-tail: %d/%d checks passed\n", checks - failures, checks);
    return failures ? 1 : 0;
}
