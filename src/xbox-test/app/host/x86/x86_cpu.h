// SPDX-License-Identifier: GPL-3.0-or-later
// Purpose-built 32-bit x86 interpreter for the Play PE32 lane. It is a bounded
// subset (what MSVC/mingw-built i686 code and CRT startup paths need): anything
// outside it raises an explicit Fault naming the opcode bytes, so a milestone
// subset is never mistaken for general x86 support. Segmentation is limited to
// FS/GS bases; there are no interrupts and no MMX. x87 and SSE/SSE2 are present
// (stage 2); x87 arithmetic is bit-exact only where long double is the x87
// extended type (see x86_fpu.h). Calls into the host leave emulation at a
// "thunk" stub (see ThunkTable): the interpreter notices EIP inside the thunk
// page before fetching, runs the host handler against the guest stack, then
// performs the callee-side return.
#pragma once
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <functional>
#include <immintrin.h>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include "x86_dbt.h"
#include "x86_fpu.h"
#include "x86_mem.h"
namespace x86 {
enum Reg { EAX, ECX, EDX, EBX, ESP, EBP, ESI, EDI };
enum Flag : uint32_t { CF = 1, PF = 4, AF = 0x10, ZF = 0x40, SF = 0x80, DF = 0x400, OF = 0x800, ID = 0x200000 };
enum class Conv { Stdcall, Cdecl };
struct Cpu;
struct Thunk {
    std::string dll, name; Conv conv; unsigned argc;  // argc = dwords popped by a stdcall return
    std::function<uint32_t(Cpu&)> fn;                 // return value goes to EAX
};
struct ThunkTable {
    uint32_t base = 0x7FFE0000, stride = 16;
    uint32_t capacity = 0;  // stubs the mapped page can hold (0 = not mapped yet)
    // deque, not vector: a handler that adds thunks while executing (COM proxy
    // creation inside a guest callback, GetProcAddress) must never invalidate
    // the storage of the Thunk it is running from — deque never moves existing
    // elements on push_back, so references stay valid across any add.
    std::deque<Thunk> entries;
    uint32_t add(Thunk t) {
        if (capacity && entries.size() >= capacity) throw std::runtime_error("x86 thunk page full");
        entries.push_back(std::move(t));
        return base + uint32_t(entries.size() - 1) * stride;
    }
    // The process-return sentinel is the last slot of the mapped page and never
    // moves: GetProcAddress can add stubs while a host->guest call is running,
    // and a sentinel derived from entries.size() would then land on the address
    // that call is waiting to return to (a guest call through a freshly
    // resolved forward would hit it and unwind as a phantom return). With a
    // capacity (set by map_thunk_page)
    // the sentinel is the slot AFTER the last usable stub slot: capacity is the
    // number of stubs the page can hold, so base + capacity*stride is the page's
    // final slot and no stub address can ever equal it.
    uint32_t sentinel() const { return capacity ? base + capacity * stride : base + uint32_t(entries.size()) * stride; }
    // Roll back stubs added past n: a multi-stub build that dies halfway must
    // leave no debris in the table (capacity is fixed, so leaked slots would
    // shrink it for every later build). Only safe to shrink the tail — the
    // caller rolls back its own failed build, which owns the last slots.
    void truncate(size_t n) { entries.resize(n); }
    uint32_t span() const { return uint32_t(entries.size() + 1) * stride; }
    const Thunk* at(uint32_t eip) const {
        if (eip < base || eip >= base + uint32_t(entries.size()) * stride || (eip - base) % stride) return nullptr;
        return &entries[(eip - base) / stride];
    }
};
struct Cpu {
    Memory& mem; ThunkTable& thunks;
    uint32_t reg[8] = {}, eip = 0, eflags = 2, fs_base = 0, gs_base = 0;
    uint16_t seg_reg[6] = {0x23u, 0x1bu, 0x23u, 0x23u, 0x3bu, 0x00u};  // ES, CS, SS, DS, FS, GS selectors (flat model: bases stay in fs_base and gs_base)
    bool host_transfer_requested = false;
    // Called once, the first time a guest enters a host call with DF set (an ABI violation); the flag is then cleared.
    std::function<void(uint32_t stub_eip, uint32_t ret_eip, const std::string& label)> on_df_at_host_call;
    bool df_at_host_call_logged = false;
    void resume_at(uint32_t target_eip, uint32_t target_esp) { eip=target_eip;reg[ESP]=target_esp;host_transfer_requested=true; }
    uint64_t executed = 0, limit = 500ull * 1000 * 1000, tsc = 0;
    bool exited = false; uint32_t exit_code = 0;
    bool dbt_enabled = false;
    uint64_t translated_blocks = 0, interpreted_blocks = 0;
    // Guest worker bodies are scheduled one at a time by Guest::run_pending_threads,
    // so this process cache is not concurrently mutated or executed by guest threads.
    std::unordered_map<uint32_t, dbt::RuntimeBlock> dbt_cache;
    std::array<dbt::RuntimeBlock*, 4> dbt_inline_cache{};
    // Guest code page -> number of cached blocks whose bytes lie on it, so the
    // store-into-code check and range invalidation never scan the whole cache.
    std::unordered_map<uint32_t, uint32_t> dbt_code_pages;
    // A failed translation depends on the guest pages it inspected (code window and
    // absolute operand pages); the entry is stale once any of their generations moves.
    struct DbtUnsupported { std::string key; std::vector<std::pair<uint32_t, uint32_t>> pages; };
    std::unordered_map<uint32_t, DbtUnsupported> dbt_unsupported;
    std::unordered_map<std::string, uint64_t> dbt_fallbacks;
    unsigned depth = 0;
    // Win32 <excpt.h> _EXCEPTION_DISPOSITION values a guest SEH handler returns. Named SEH_* because
    // MinGW's <excpt.h> defines ExceptionContinueExecution etc. as macros.
    static constexpr uint32_t SEH_CONTINUE_EXECUTION = 0, SEH_CONTINUE_SEARCH = 1, SEH_NESTED_EXCEPTION = 2, SEH_COLLIDED_UNWIND = 3;
    // Thrown by RtlUnwind after it set the recovery state from inside a handler that
    // dispatch_exception called, when the target lies outside that handler's own stack. It
    // abandons every host call() frame between the handler and the dispatcher, so recovery code
    // that later returns to the shared sentinel is never mistaken for the handler returning.
    // outer_dispatches counts the further live dispatch_exception calls (a handler that itself
    // raised) the target lies outside of; each rethrows it once until the last one resumes.
    struct SehTransfer { unsigned outer_dispatches = 0; };
    // One active dispatch_exception: its call depth, the ESP its handlers' frames grow below
    // (guest frames at or above it belong to the faulting code), and the entry ESP of the host
    // call() that enclosed the dispatch (0 at top level).
    struct ActiveSeh { unsigned depth; uint32_t esp; uint32_t outer_call_esp; };
    std::vector<ActiveSeh> seh_frames;
    std::vector<uint32_t> call_entry_esps;  // entry ESP of each live call()
    uint32_t unhandled_filter = 0;          // SetUnhandledExceptionFilter's guest top-level filter
    bool unhandled_filter_active = false;
    // What the last dispatch_exception that found no taker walked: FS:[0] handlers called and the last one.
    unsigned seh_walked = 0;
    uint32_t seh_last_handler = 0;
    bool in_seh_handler() const { return !seh_frames.empty() && depth > seh_frames.back().depth; }
    bool trace_fault_context = false;
    // PE32 lifecycle heartbeat, only while trace_fault_context is set. The dispatch
    // loop checks the clock every 1<<20 instructions and emits at most every 5 s;
    // blocking waits of 500 ms or more (INFINITE included) check it too. Null diag = silent.
    std::function<void(const std::string&)> diag;
    // Bounded PE32 diagnostics: OutputDebugString text, first-chance exceptions, int 0x29.
    // Lines reach diag only while trace_fault_context is set. Each category has a per-Cpu budget;
    // past it a single note says the rest are suppressed.
    struct DiagBudget { unsigned left = 64; bool noted = false; };
    DiagBudget debug_text_budget, exception_budget;
    bool diag_enabled() const { return trace_fault_context && diag; }
    // True when one more line of this category may be emitted. Past the budget, the first refusal says so once.
    bool diag_admit(DiagBudget& budget) {
        if (!diag_enabled()) return false;
        if (budget.left) { --budget.left; return true; }
        if (!budget.noted) { budget.noted = true; diag("PE32 diagnostics: further lines of this kind suppressed (rate limit)"); }
        return false;
    }
    // Guest debug text as one trace-safe line: printable ASCII kept, backslash and other units escaped as \xNN or
    // \uNNNN, at most max_units (512 by default) units then "...". Unreadable memory reads as <unreadable>; never faults.
    std::string debug_text(uint32_t p, bool wide, uint32_t max_units = 512) {
        const uint32_t unit = wide ? 2u : 1u;
        std::string out;
        try {
            for (uint32_t i = 0; i < max_units; ++i) {
                if (uint64_t(p) + uint64_t(i + 1) * unit > 0x100000000ull) break;  // stop at the top of the address space
                const uint32_t u = wide ? mem.r(p + 2 * i, 2) : mem.r8(p + i);
                if (!u) return out;
                if (u >= 0x20 && u < 0x7f && u != '\\') { out.push_back(char(u)); continue; }
                char e[12];
                if (u <= 0xff) snprintf(e, sizeof e, "\\x%02x", u); else snprintf(e, sizeof e, "\\u%04x", u);
                out += e;
            }
            out += "...";
        } catch (const Fault&) { out += "<unreadable>"; }
        return out;
    }
    void trace_debug_string(uint32_t p, bool wide) {
        if (!p || !diag_admit(debug_text_budget)) return;  // budget first: a suppressed call reads no guest memory
        diag(std::string(wide ? "PE32 OutputDebugStringW: " : "PE32 OutputDebugStringA: ") + debug_text(p, wide));
    }
    // Only this process exists, so every accepted handle is the calling process. The exit line is
    // unbudgeted: the process ends with it.
    void trace_terminate(uint32_t handle, uint32_t code) {
        if (!diag_enabled()) return;
        char b[160]; snprintf(b, sizeof b, "PE32 TerminateProcess: handle=0x%08x (self) exit=0x%08x", handle, code); diag(b);
    }
    // First-chance: the exception before any handler runs. Access violations add the access and address.
    // An MSVC C++ throw (0xE06D7363) adds the thrown type and the callers, see throw_context.
    void trace_first_chance(uint32_t code, uint32_t exception_eip, uint32_t nparams, const uint32_t* params, std::string_view detail = {}) {
        if (!diag_admit(exception_budget)) return;
        char b[200];
        if (code == 0xC0000005u && nparams >= 2)
            snprintf(b, sizeof b, "PE32 first-chance exception code=0x%08X eip=0x%08X access=%s address=0x%08X", code, exception_eip, params[0] ? "write" : "read", params[1]);
        else
            snprintf(b, sizeof b, "PE32 first-chance exception code=0x%08X eip=0x%08X", code, exception_eip);
        std::string line = b;
        if (code == 0xC0000005u && !detail.empty()) {
            line += " detail=";
            line.append(detail.data(), std::min<size_t>(detail.size(), 200));
        }
        if (code == 0xE06D7363u && nparams >= 3 && params[0] == 0x19930520u) line += throw_context(params[1], params[2]);
        diag(line);
    }
    // Reads a dword only when all four bytes are readable, so it never faults and maps nothing.
    bool peek32(uint64_t a, uint32_t& out) {
        if (a + 4 > 0x100000000ull || !mem.range_accessible(uint32_t(a), 4, PROT_R)) return false;
        out = mem.r32(uint32_t(a));
        return true;
    }
    // The NUL-terminated name at a, at most 96 bytes, sanitized by debug_text. Touches only readable bytes.
    std::string guest_name(uint64_t a) {
        uint32_t n = 0;
        while (n < 96 && a + n < 0x100000000ull && mem.range_accessible(uint32_t(a + n), 1, PROT_R) && mem.r8(uint32_t(a + n))) ++n;
        const bool next_readable = a + n < 0x100000000ull && mem.range_accessible(uint32_t(a + n), 1, PROT_R);
        if (n < 96 && !next_readable) return "<unreadable>";
        return debug_text(uint32_t(a), false, n < 96 ? n + 1 : 96);
    }
    // " object=.. throw_info=.. types=N type=NAME caller=LABEL frames=LABEL LABEL" for an MSVC C++ throw. ThrowInfo
    // +12 -> CatchableTypeArray, +0 its count (clamped 1..4), +4 the first CatchableType, +4 its TypeDescriptor,
    // +8 the mangled name. Caller: the dword at ESP, then up to two EBP-chain return addresses. Read-only, never throws.
    std::string throw_context(uint32_t object, uint32_t throw_info) {
        char head[96];
        snprintf(head, sizeof head, " object=0x%08x throw_info=0x%08x", object, throw_info);
        std::string s = head;
        uint32_t array = 0, count = 0, catchable = 0, type = 0;
        if (peek32(uint64_t(throw_info) + 12, array) && peek32(array, count) && peek32(uint64_t(array) + 4, catchable) &&
            peek32(uint64_t(catchable) + 4, type)) {
            char n[32]; snprintf(n, sizeof n, " types=%u", std::min(std::max(count, 1u), 4u)); s += n;
            s += " type=" + guest_name(uint64_t(type) + 8);
        } else s += " type=<unreadable>";
        auto label = [this](uint32_t at) {
            std::string l = label_eip(at);
            if (l.empty()) { char h[16]; snprintf(h, sizeof h, "0x%08x", at); l = h; }
            return l;
        };
        uint32_t ret = 0;
        if (peek32(reg[ESP], ret)) s += " caller=" + label(ret);
        uint32_t fp = reg[EBP];
        for (unsigned i = 0; i < 2; ++i) {
            uint32_t next = 0;
            if (!peek32(uint64_t(fp) + 4, ret) || !peek32(fp, next)) break;
            s += i ? " " : " frames=";
            s += label(ret);
            fp = next;
        }
        return s;
    }
    // int 0x29 is the __fastfail trap, its code in ECX. The interpreter stops there, so the line is unbudgeted.
    void trace_int_vector() {
        if (!diag_enabled()) return;
        uint32_t vector = 0;
        try { vector = mem.r8(start + 1); } catch (const Fault&) { return; }
        if (vector != 0x29) return;
        char b[128]; snprintf(b, sizeof b, "PE32 int 0x29 (__fastfail) code=0x%08X eip=0x%08X", reg[ECX], start); diag(b);
    }
    const char* phase = "load";                    // load | dllmains | entry
    uint32_t last_import_eip = 0;                  // stub address of the last host call while tracing (0 = none)
    uint64_t next_heartbeat_insns = 1ull << 20;
    bool heartbeat_seen = false;
    std::chrono::steady_clock::time_point last_heartbeat{};
    std::chrono::steady_clock::time_point wall_start = std::chrono::steady_clock::now();  // heartbeat wall_ms= origin
    // Snapshot the PE32 watchdog thread reads (x86_play.h). Written only while tracing, at each
    // heartbeat tick and at each host call entry, so it can lag the live fields by one checkpoint.
    struct WatchSnapshot {
        std::atomic<uint32_t> eip{0}, import_eip{0};
        std::atomic<uint64_t> executed{0};
        std::atomic<const char*> phase{"load"};
        std::atomic<int64_t> heartbeat_ns{0};  // steady clock of the last emitted heartbeat (0 = none yet)
        std::atomic<int64_t> host_call_ns{0};  // steady clock when the innermost host call began (0 = none)
    };
    // Shared so a Pe32Watchdog worker can co-own the snapshot past this Cpu; `watch` keeps existing callers unchanged.
    std::shared_ptr<WatchSnapshot> watch_box = std::make_shared<WatchSnapshot>();
    WatchSnapshot& watch = *watch_box;
    Cpu(const Cpu&) = delete;
    Cpu& operator=(const Cpu&) = delete;
    static int64_t steady_ns(std::chrono::steady_clock::time_point t) {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count();
    }
    void heartbeat_due() {
        auto now = std::chrono::steady_clock::now();
        if (heartbeat_seen && now - last_heartbeat < std::chrono::seconds(5)) return;
        heartbeat_seen = true; last_heartbeat = now;
        watch.eip = eip; watch.executed = executed; watch.phase = phase; watch.heartbeat_ns = steady_ns(now);
        if (!diag) return;
        const Thunk* import = thunks.at(last_import_eip);  // nullptr once the stub was truncated away
        std::string last = import ? import->dll + "!" + import->name : std::string("none");
        if (last.size() > 160) last.resize(160);
        char b[384];
        const auto wall_ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - wall_start).count();
        snprintf(b, sizeof b, "PE32 heartbeat: phase=%s insns=%llu eip=0x%08x translated=%llu interpreted=%llu last_import=%s wall_ms=%lld",
                 phase, (unsigned long long)executed, eip, (unsigned long long)translated_blocks,
                 (unsigned long long)interpreted_blocks, last.c_str(), (long long)wall_ms);
        diag(b);
    }
    void wait_heartbeat(uint32_t timeout_ms) {
        if (trace_fault_context && timeout_ms >= 500u) heartbeat_due();
    }
    std::function<std::string(uint32_t)> format_eip;
    // dll!name for a thunk stub (an ordinal keeps its #N name), else format_eip's module label.
    // Read-only and non-throwing: an address that is not a live stub falls through to format_eip.
    std::string label_eip(uint32_t at) const {
        if (const Thunk* t = thunks.at(at)) return t->dll + "!" + t->name;
        return format_eip ? format_eip(at) : std::string();
    }
    std::array<uint32_t, 12> recent_eip{};
    unsigned recent_next = 0, recent_count = 0;
    // Records a guest PC for fault context. A PC equal to the newest entry is not recorded again, so a block
    // that falls back to step() at its own start PC appears once.
    void record_recent_eip(uint32_t pc) {
        if (!trace_fault_context) return;
        if (recent_count && recent_eip[(recent_next + recent_eip.size() - 1) % recent_eip.size()] == pc) return;
        recent_eip[recent_next] = pc;
        recent_next = unsigned((recent_next + 1) % recent_eip.size());
        recent_count = std::min<unsigned>(recent_count + 1, unsigned(recent_eip.size()));
    }
    std::string fault_context() const {
        std::string s;
        for (unsigned i = 0; i < recent_count; ++i) {
            uint32_t at = recent_eip[(recent_next + recent_eip.size() - recent_count + i) % recent_eip.size()];
            std::string label = label_eip(at);
            s += i ? " " : "recent x86: ";
            if (label.empty()) { char b[16]; snprintf(b, sizeof b, "0x%08x", at); s += b; }
            else s += label;
        }
        return s;
    }
    // Up to 16 readable bytes at each of the last two distinct non-thunk PCs, newest first, then up to 64 readable bytes
    // before the newest one and up to 8 readable stack dwords. Only readable bytes are read, so it never throws, maps
    // memory or crosses 4 GiB.
    std::string code_dump_context() const {
        std::string s;
        unsigned picked = 0;
        uint32_t seen[2] = {};
        for (unsigned i = recent_count; i-- > 0 && picked < 2;) {
            const uint32_t at = recent_eip[(recent_next + recent_eip.size() - recent_count + i) % recent_eip.size()];
            if (at >= thunks.base && at < thunks.base + thunks.span()) continue;
            if (at < 0x10000u || !mem.mapped(at) || (picked && seen[0] == at)) continue;
            std::string bytes;
            for (uint64_t a = at, n = 0; n < 16 && a < Memory::ADDRESS_SPACE_SIZE && mem.range_accessible(uint32_t(a), 1, PROT_R); ++a, ++n) {
                char b[8]; snprintf(b, sizeof b, "%s%02x", n ? " " : "", unsigned(mem.r8(uint32_t(a)))); bytes += b;
            }
            if (bytes.empty()) continue;
            std::string label = label_eip(at);
            if (label.empty()) { char h[16]; snprintf(h, sizeof h, "0x%08x", at); label = h; }
            s += "; code@" + label + ": " + bytes;
            seen[picked++] = at;
        }
        if (picked) {
            uint32_t lo = seen[0];
            for (unsigned k = 0; k < 64 && lo > 0 && mem.range_accessible(lo - 1u, 1u, PROT_R); ++k) --lo;
            if (lo < seen[0]) {
                std::string bytes;
                for (uint32_t a = lo; a < seen[0]; ++a) { char b[8]; snprintf(b, sizeof b, "%s%02x", a != lo ? " " : "", unsigned(mem.r8(a))); bytes += b; }
                std::string label = label_eip(lo);
                if (label.empty()) { char h[16]; snprintf(h, sizeof h, "0x%08x", lo); label = h; }
                s += "; pre@" + label + ": " + bytes;
            }
        }
        std::string stack;
        uint64_t sp = reg[ESP];
        for (unsigned n = 0; n < 8 && sp + 4 <= Memory::ADDRESS_SPACE_SIZE && mem.range_accessible(uint32_t(sp), 4, PROT_R); ++n, sp += 4) {
            const uint32_t value = mem.r32(uint32_t(sp));
            std::string label = label_eip(value);
            if (label.empty()) { char h[16]; snprintf(h, sizeof h, "0x%08x", value); label = h; }
            stack += (n ? " " : "") + label;
        }
        if (!stack.empty()) s += "; stack: " + stack;
        return s;
    }
    std::string fault_text(const Fault& fault) const {
        if (!trace_fault_context || !recent_count) return fault.what();
        const std::string s = std::string(fault.what()) + "; " + fault_context();
        return fault.kind == FaultKind::ExecuteViolation && fault.addr < 0x10000u ? s + code_dump_context() : s;
    }
    // Up to 8 dwords at ESP, labelled by format_eip where it knows them. Stops at the first
    // dword that is unmapped or unreadable and never reads past the 4 GiB address space.
    std::string stack_context() {
        std::string s;
        uint64_t at = reg[ESP];
        for (unsigned i = 0; i < 8 && at + 4 <= Memory::ADDRESS_SPACE_SIZE; ++i, at += 4) {
            uint32_t a = uint32_t(at);
            if (!mem.mapped(a) || !mem.mapped(a + 3)) break;
            uint32_t value;
            try { value = mem.r32(a); } catch (const Fault&) { break; }
            std::string label = label_eip(value);
            if (i) s += ' ';
            if (label.empty()) { char b[16]; snprintf(b, sizeof b, "0x%08x", value); s += b; }
            else s += label;
        }
        return s;
    }
    Fpu fpu; Sse xmm; uint32_t mxcsr = 0x1f80;
    // MXCSR_MASK (fxsave +28) is CPU-specific silicon state, not an architectural
    // constant: e.g. this dev machine's CPU reads 0x0000ffff while a Zen runner
    // reads 0x0002ffff (bit 17 = FIZ-Z, writable). Probe the host's real mask
    // once with a genuine fxsave so the emulator reports what this CPU reports.
    uint32_t mxcsr_mask = [] {
        alignas(16) uint8_t buf[512] = {};
        asm volatile("fxsave %0" :: "m"(buf) : "memory");
        uint32_t mask; std::memcpy(&mask, buf + 28, 4);
        return mask ? mask : 0x0000ffffu;  // pre-SSE2 CPUs may leave it 0
    }();
    Cpu(Memory& m, ThunkTable& t, bool requested = false) : mem(m), thunks(t) {
        const char* value = std::getenv("X86_DBT");
        const bool env_requested = value && value[0] == '1' && value[1] == '\0';
        dbt_enabled = (requested || env_requested) && mem.base() != nullptr;
    }
    void clear_dbt_cache() { dbt_cache.clear(); dbt_code_pages.clear(); dbt_inline_cache.fill(nullptr); dbt_unsupported.clear(); }
    // Drops cached blocks and every pointer to them (inline cache, chain links).
    void dbt_erase(const std::vector<uint32_t>& pcs) {
        std::unordered_set<const dbt::RuntimeBlock*> gone;
        for (uint32_t pc : pcs) {
            auto it = dbt_cache.find(pc);
            if (it == dbt_cache.end()) continue;
            for (const auto& page : it->second.page_generations) {
                auto count = dbt_code_pages.find(page.first);
                if (count != dbt_code_pages.end() && !--count->second) dbt_code_pages.erase(count);
            }
            gone.insert(&it->second);
        }
        if (gone.empty()) return;
        for (auto& cached : dbt_inline_cache) if (gone.count(cached)) cached = nullptr;
        for (auto& candidate : dbt_cache)
            if (gone.count(candidate.second.linked_target)) candidate.second.linked_target = nullptr;
        for (uint32_t pc : pcs) dbt_cache.erase(pc);
    }
    // Drops only the blocks whose code lies in the range; unrelated blocks stay cached.
    void invalidate_dbt_range(uint32_t addr, uint32_t size) {
        if (!size || uint64_t(addr) + size > Memory::ADDRESS_SPACE_SIZE) { clear_dbt_cache(); return; }
        uint32_t first = addr >> 12, last = uint32_t((uint64_t(addr) + size - 1) >> 12);
        bool code_in_range = false;
        if (uint64_t(last - first) < dbt_code_pages.size()) {
            for (uint32_t page = first; !code_in_range; ++page) { code_in_range = dbt_code_pages.count(page) != 0; if (page == last) break; }
        } else {
            for (const auto& page : dbt_code_pages) code_in_range |= page.first >= first && page.first <= last;
        }
        if (code_in_range) {
            std::vector<uint32_t> stale;
            for (const auto& candidate : dbt_cache) {
                for (const auto& page : candidate.second.page_generations)
                    if (page.first >= first && page.first <= last) { stale.push_back(candidate.first); break; }
            }
            dbt_erase(stale);
        }
        for (auto it = dbt_unsupported.begin(); it != dbt_unsupported.end();) {
            bool touched = false;
            for (const auto& page : it->second.pages) touched |= page.first >= first && page.first <= last;
            if (touched) it = dbt_unsupported.erase(it); else ++it;
        }
    }
    std::string dbt_fallback_key(uint32_t pc, const char* reason) const {
        uint8_t bytes[8] = {};
        unsigned available = 0;
        try {
            for (; available != sizeof bytes; ++available) bytes[available] = mem.fetch8(pc + available);
        } catch (...) {}
        unsigned prefix = 0;
        auto legacy_prefix = [](uint8_t b) {
            return b == 0x66 || b == 0x67 || b == 0xf0 || b == 0xf2 || b == 0xf3 || b == 0x64 || b == 0x65 ||
                   b == 0x26 || b == 0x2e || b == 0x36 || b == 0x3e;
        };
        while (prefix < available && legacy_prefix(bytes[prefix])) ++prefix;
        unsigned opcode = prefix < available ? bytes[prefix] : 0;
        unsigned opcode_bytes = 1;
        if (opcode == 0x0f && prefix + 1 < available) { opcode = (opcode << 8) | bytes[prefix + 1]; opcode_bytes = 2; }
        bool modrm = (opcode_bytes == 2) ||
            (opcode <= 0x3b && (opcode & 7) != 4 && (opcode & 7) != 5) ||
            opcode == 0x62 || opcode == 0x63 || opcode == 0x69 || opcode == 0x6b ||
            (opcode >= 0x80 && opcode <= 0x8f) || opcode == 0xc0 || opcode == 0xc1 ||
            (opcode >= 0xd0 && opcode <= 0xd3) || opcode == 0xf6 || opcode == 0xf7 ||
            opcode == 0xfe || opcode == 0xff;
        char key[160];
        int n = 0;
        if (prefix) {  // the prefix bytes, in order, ahead of the opcode
            n += snprintf(key, sizeof key, "prefix=");
            for (unsigned i = 0; i != prefix; ++i) n += snprintf(key + n, sizeof key - size_t(n), "%02x", bytes[i]);
            n += snprintf(key + n, sizeof key - size_t(n), " ");
        }
        n += snprintf(key + n, sizeof key - size_t(n), "opcode=%04x", opcode);
        if (modrm && prefix + opcode_bytes < available)
            n += snprintf(key + n, sizeof key - size_t(n), " /%u", (bytes[prefix + opcode_bytes] >> 3) & 7);
        snprintf(key + n, sizeof key - size_t(n), " reason=%s", reason);
        return key;
    }

    // --- host-facing helpers (thunk handlers) ---
    uint32_t arg(unsigned i) const { return mem.r32(reg[ESP] + 4 + 4 * i); }  // valid inside a thunk handler
    void push(uint32_t v) { mem.w32(reg[ESP] - 4, v); reg[ESP] -= 4; }
    uint32_t pop() { uint32_t v = mem.r32(reg[ESP]); reg[ESP] += 4; return v; }
    void push16(uint16_t v) { mem.w(reg[ESP] - 2, v, 2); reg[ESP] -= 2; }
    uint16_t pop16() { uint16_t v = uint16_t(mem.r(reg[ESP], 2)); reg[ESP] += 2; return v; }
    // PUSHAW/POPAW move a 16-byte frame at [lo, lo + 16). Every byte is checked before any store or load, so a fault
    // leaves ESP and the registers as they were. A frame that wraps past 4 GiB faults at the wrap.
    void check_frame16(int64_t lo, uint8_t need) {
        if (lo >= 0 && lo + 16 <= int64_t(Memory::ADDRESS_SPACE_SIZE) && mem.range_accessible(uint32_t(lo), 16, need)) return;
        for (int64_t a = lo; a < lo + 16; ++a) {
            if (a < 0 || a >= int64_t(Memory::ADDRESS_SPACE_SIZE)) mem.fail(FaultKind::AccessViolation, uint32_t(a), "frame wraps 32-bit stack", need & PROT_W);
            mem.at(uint32_t(a), need, FaultKind::AccessViolation);
        }
    }
    // Host -> guest call (callbacks: WndProc, qsort comparator, TLS callbacks, DllMain...). Re-entrant.
    // Callee-saved registers and ESP are restored; EAX is the result either calling convention.
    uint32_t call(uint32_t fn, std::initializer_list<uint32_t> args) { return call_args(fn, args.begin(), args.size()); }
    // The same call with the arguments in a buffer. `edx_out`, when given, receives EDX as the callee left it
    // (the high half of a 64-bit return), set to 0 when the process has already exited.
    uint32_t call_args(uint32_t fn, const uint32_t* args, size_t argc, uint32_t* edx_out = nullptr) {
        if (edx_out) *edx_out = 0;
        if (exited) return 0;
        if (argc && !args) throw Fault(FaultKind::Unsupported, eip, fn, "null call_args buffer");
        if (depth >= 64) throw Fault(FaultKind::Unsupported, eip, fn, "guest callback nesting too deep");
        uint32_t saved_eip = eip, saved_esp = reg[ESP], keep[8]; memcpy(keep, reg, sizeof keep);
        // The x86 ABI hands every callee DF clear. It is cleared on entry and the pre-call DF is not restored afterwards;
        // an SEH handler's CONTEXT keeps the faulting eflags, which resume() restores.
        eflags &= ~uint32_t(DF);
        // Guest code a host call runs (a DllMain under LoadLibrary) is not a stalled host call:
        // the watchdog stays quiet until it returns, and the dispatch loop's heartbeat covers it.
        struct GuestTime {
            Cpu& c; int64_t saved; bool on;
            ~GuestTime() { if (on) c.watch.host_call_ns.store(saved); }
        } guest_time{*this, trace_fault_context ? watch.host_call_ns.exchange(0) : 0, trace_fault_context};
        for (size_t i = argc; i-- > 0;) push(args[i]);
        push(thunks.sentinel()); eip = fn; call_entry_esps.push_back(saved_esp); ++depth;
        try { run(thunks.sentinel()); } catch (...) { --depth; call_entry_esps.pop_back(); throw; }
        --depth; call_entry_esps.pop_back(); uint32_t r = reg[EAX];
        if (edx_out) *edx_out = reg[EDX];
        for (int i : {EBX, EBP, ESI, EDI}) reg[i] = keep[i];
        reg[ESP] = saved_esp; eip = saved_eip; reg[ECX] = keep[ECX]; reg[EDX] = keep[EDX];
        return r;
    }
    // Re-enters a guest thread whose CPU state the caller has loaded: eip at the blocking stub, ESP at that
    // stub's return address. A host handler that throws leaves exactly that state (host_call reads the return
    // address but moves neither ESP nor eip, and thunk PCs are never translated, so no DBT state is pending).
    // The thread's stack already holds the bottom frame that returns to the sentinel, pushed by the call() that
    // first entered the body; `entry_esp` is the entry ESP that call() recorded, so call_entry_esps reads the same
    // to SEH unwinding and longjmp as it did then. Returns EAX once that frame returns. Registers are the
    // thread's own afterwards: the caller restores its own state.
    uint32_t resume_call(uint32_t entry_esp) {
        if (exited) return 0;
        if (depth >= 64) throw Fault(FaultKind::Unsupported, eip, eip, "guest callback nesting too deep");
        if (!thunks.capacity) throw Fault(FaultKind::Unsupported, eip, eip, "resume_call: no fixed return sentinel (thunk page not mapped)");
        struct GuestTime {
            Cpu& c; int64_t saved; bool on;
            ~GuestTime() { if (on) c.watch.host_call_ns.store(saved); }
        } guest_time{*this, trace_fault_context ? watch.host_call_ns.exchange(0) : 0, trace_fault_context};
        call_entry_esps.push_back(entry_esp); ++depth;
        struct Frame { Cpu& c; ~Frame() { --c.depth; c.call_entry_esps.pop_back(); } } frame{*this};
        run(thunks.sentinel());
        return reg[EAX];
    }
    // Windows commits stack below ESP on demand while it builds the record/CONTEXT, so an exception
    // raised just above the committed limit still dispatches: touch the pages of [low, low+bytes)
    // top-down to grow the guard. Used by SEH dispatch and RtlUnwind for their scratch blocks.
    void grow_stack(uint32_t low, uint32_t bytes) {
        for (uint32_t p = (low + bytes - 1) & ~(Memory::PAGE - 1), first = low & ~(Memory::PAGE - 1);; p -= Memory::PAGE) {
            try { mem.at(p, PROT_W, FaultKind::AccessViolation); } catch (const Fault&) { break; }
            if (p == first) break;
        }
    }
    // Walks the guest FS:[0] chain for one exception, then the SetUnhandledExceptionFilter
    // filter. Returns true when control resumed (a handler returned ExceptionContinueExecution
    // or unwound to a recovery IP, or the filter continued): registers/EIP are then the new
    // guest state. Returns false when nothing handled it. caller_esp is the ESP the CONTEXT
    // resumes with, exception_eip both ExceptionAddress and the resume EIP.
    bool dispatch_exception(uint32_t code, uint32_t flags, uint32_t exception_eip, uint32_t nparams, const uint32_t* params, uint32_t caller_esp, std::string_view detail = {}) {
        seh_walked = 0; seh_last_handler = 0;
        trace_first_chance(code, exception_eip, nparams, params, detail);
        if (!fs_base) return false;
        if (seh_frames.size() >= 16) throw Fault(FaultKind::Unsupported, exception_eip, code, "SEH dispatch nesting limit exceeded (16 active dispatches) for exception " + hex32(code));
        const uint32_t saved_esp = reg[ESP], scratch = (saved_esp - 1024 - 864) & ~15u;
        if (scratch < saved_esp) grow_stack(scratch, 864);  // no 32-bit wrap
        if (!mem.range_accessible(scratch, 864, PROT_W)) return false;
        const uint32_t record = scratch, context = scratch + 96, dispatcher = scratch + 816, pointers = scratch + 852;
        nparams = std::min(nparams, 15u); flags &= 1u;
        for (uint32_t i = 0; i != 860; i += 4) mem.w32(scratch + i, 0);
        mem.w32(record + 0, code); mem.w32(record + 4, flags); mem.w32(record + 12, exception_eip); mem.w32(record + 16, nparams);
        for (uint32_t i = 0; i != nparams; ++i) mem.w32(record + 20 + 4 * i, params[i]);
        mem.w32(context + 0, 0x00010007u);
        mem.w32(context + 156, reg[EDI]); mem.w32(context + 160, reg[ESI]);
        mem.w32(context + 164, reg[EBX]); mem.w32(context + 168, reg[EDX]);
        mem.w32(context + 172, reg[ECX]); mem.w32(context + 176, reg[EAX]);
        mem.w32(context + 180, reg[EBP]); mem.w32(context + 184, exception_eip);
        mem.w32(context + 188, 0x1bu); mem.w32(context + 192, eflags);
        mem.w32(context + 196, caller_esp); mem.w32(context + 200, 0x23u);
        mem.w32(pointers, record); mem.w32(pointers + 4, context);
        auto resume = [&] {
            if (flags & 1u) throw Fault(FaultKind::Unsupported, exception_eip, code, "STATUS_NONCONTINUABLE_EXCEPTION (0xC0000025): guest continued noncontinuable exception " + hex32(code));
            reg[EDI] = mem.r32(context + 156); reg[ESI] = mem.r32(context + 160);
            reg[EBX] = mem.r32(context + 164); reg[EDX] = mem.r32(context + 168);
            reg[ECX] = mem.r32(context + 172); reg[EAX] = mem.r32(context + 176);
            reg[EBP] = mem.r32(context + 180); eip = mem.r32(context + 184);
            eflags = mem.r32(context + 192); reg[ESP] = mem.r32(context + 196);
        };
        seh_frames.push_back({depth, scratch, call_entry_esps.empty() ? 0u : call_entry_esps.back()});
        struct Pop { std::vector<ActiveSeh>& v; ~Pop() { v.pop_back(); } } pop{seh_frames};
        unsigned walked = 0; uint32_t last_handler = 0;
        try {
            reg[ESP] = scratch;  // handler frames grow below the record/CONTEXT, never over them
            // A corrupt chain stops the walk: the original fault is then reported, not a read fault from the stub.
            const bool teb_readable = mem.range_accessible(fs_base, 12, PROT_R);
            const uint32_t stack_base = teb_readable ? mem.r32(fs_base + 4) : 0, stack_limit = teb_readable ? mem.r32(fs_base + 8) : 0;
            uint32_t frame = teb_readable ? mem.r32(fs_base) : 0xffffffffu, prev_frame = 0;
            for (unsigned count = 0; count != 1024 && frame != 0xffffffffu; ++count) {
                if (frame == 0 || (frame & 3u) != 0 || (count != 0 && frame <= prev_frame)) break;
                if (stack_base >= 8 && stack_base > stack_limit && (frame < stack_limit || frame > stack_base - 8)) break;
                if (!mem.range_accessible(frame, 8, PROT_R)) break;
                prev_frame = frame;
                uint32_t next = mem.r32(frame), handler = mem.r32(frame + 4);
                if (!handler) break;
                mem.w32(dispatcher + 0, exception_eip); mem.w32(dispatcher + 12, frame);
                mem.w32(dispatcher + 20, context); mem.w32(dispatcher + 24, handler);
                uint32_t disposition = call(handler, {record, frame, context, dispatcher});
                if (exited) return true;
                ++walked; last_handler = handler;
                if (disposition == SEH_CONTINUE_EXECUTION) { resume(); return true; }
                if (disposition != SEH_CONTINUE_SEARCH)
                    throw Fault(FaultKind::Unsupported, exception_eip, handler, "guest SEH handler returned unsupported disposition " + std::to_string(disposition) + " (nested/collided unwind) for exception " + hex32(code));
                frame = next;
            }
            if (unhandled_filter && !unhandled_filter_active) {
                unhandled_filter_active = true;
                uint32_t verdict;
                try { verdict = call(unhandled_filter, {pointers}); } catch (...) { unhandled_filter_active = false; throw; }
                unhandled_filter_active = false;
                if (exited) return true;
                if (verdict == 0xffffffffu) { resume(); return true; }  // EXCEPTION_CONTINUE_EXECUTION
            }
        } catch (SehTransfer& transfer) {
            if (transfer.outer_dispatches) { --transfer.outer_dispatches; throw; }  // the target is beyond this dispatch too
            host_transfer_requested = false; return true;  // RtlUnwind already set EIP/ESP/EAX
        } catch (...) { reg[ESP] = saved_esp; throw; }
        reg[ESP] = saved_esp;
        seh_walked = walked; seh_last_handler = last_handler;
        return false;
    }
    static std::string hex32(uint32_t v) { char b[16]; snprintf(b, sizeof b, "0x%08X", v); return b; }
    bool dispatch_seh(const Fault& fault) {
        uint32_t code, params[2] = {fault.write ? 1u : 0u, fault.addr};
        switch (fault.kind) {  // never InstructionLimit or unresolved imports; Unsupported only with a status
            case FaultKind::AccessViolation: return dispatch_exception(0xC0000005u, 0, fault.eip, 2, params, reg[ESP], fault.what());
            case FaultKind::DivideError: code = 0xC0000094u; break;
            case FaultKind::InvalidOpcode: code = 0xC000001Du; break;
            case FaultKind::Breakpoint: return dispatch_exception(0x80000003u, 0, fault.eip, 0, params, reg[ESP]);
            case FaultKind::Unsupported: if (!fault.status) return false; code = fault.status; break;  // privileged instructions
            default: return false;
        }
        return dispatch_exception(code, 0, fault.eip, 0, params, reg[ESP]);
    }
    void run(uint32_t stop) {
        const uint32_t host_csr = _mm_getcsr();
        for (;;) {
            try { run_raw(stop); return; }
            // sse_host_begin() leaves the guest MXCSR on the host when an SSE convert faults mid-way.
            catch (const Fault& fault) { _mm_setcsr(host_csr); if (!dispatch_seh(fault)) throw; }
        }
    }
    uint32_t execute_dbt_block(dbt::RuntimeBlock* block, dbt::RuntimeState& state, bool xmm_live) {
#if !defined(_WIN32)
        dbt::HostFaultContext host_fault;
        host_fault.state = &state; host_fault.block = block;
        host_fault.code_address = reinterpret_cast<uintptr_t>(block->code->address);
        dbt::install_host_fault_signal();
        dbt::active_host_fault = &host_fault;
        if (sigsetjmp(host_fault.jump, 1) == 0) {
            uint32_t next = block->code->operator()(state);
            dbt::active_host_fault = nullptr;
            return next;
        }
        dbt::active_host_fault = nullptr;
        uint32_t fault_eip = dbt::recover_host_fault(host_fault);
        std::memcpy(reg, state.reg, sizeof reg);
        if (xmm_live) std::memcpy(xmm.r, state.xmm, sizeof xmm.r);
        fpu = state.fpu; eip = fault_eip; eflags = state.eflags; mxcsr = state.mxcsr;  // an LDMXCSR before the faulting instruction has taken effect, the faulting one has not
        mem.fault_eip = fault_eip;
        uint32_t fault_addr = state.memory && host_fault.fault_address >= reinterpret_cast<uintptr_t>(state.memory)
            ? uint32_t(host_fault.fault_address - reinterpret_cast<uintptr_t>(state.memory))
            : uint32_t(host_fault.fault_address);
        throw Fault(FaultKind::AccessViolation, fault_eip, fault_addr, "translated guest memory access fault");
#elif defined(_MSC_VER)
        dbt::HostFaultContext host_fault;
        host_fault.state = &state; host_fault.block = block;
        host_fault.code_address = reinterpret_cast<uintptr_t>(block->code->address);
        uint32_t next = 0; bool faulted = false;
        __try { next = block->code->operator()(state); }
        __except (dbt::host_fault_filter(GetExceptionInformation(), host_fault)) { faulted = true; }
        if (!faulted) return next;
        uint32_t fault_eip = dbt::recover_host_fault(host_fault);
        std::memcpy(reg, state.reg, sizeof reg);
        if (xmm_live) std::memcpy(xmm.r, state.xmm, sizeof xmm.r);
        fpu = state.fpu; eip = fault_eip; eflags = state.eflags; mxcsr = state.mxcsr;
        mem.fault_eip = fault_eip;
        uint32_t fault_addr = state.memory && host_fault.fault_address >= reinterpret_cast<uintptr_t>(state.memory)
            ? uint32_t(host_fault.fault_address - reinterpret_cast<uintptr_t>(state.memory))
            : uint32_t(host_fault.fault_address);
        throw Fault(FaultKind::AccessViolation, fault_eip, fault_addr, "translated guest memory access fault");
#else
        return block->code->operator()(state);
#endif
    }
    void run_raw(uint32_t stop) {
        dbt::RuntimeBlock* chained = nullptr;
        bool state_live = false, state_xmm_live = false;
        dbt::RuntimeState state;
        auto sync_state = [&] {
            std::memcpy(reg, state.reg, sizeof reg);
            if (state_xmm_live) std::memcpy(xmm.r, state.xmm, sizeof xmm.r);
            fpu = state.fpu; mxcsr = state.mxcsr; state_live = false; state_xmm_live = false;
        };
        while (!exited && eip != stop) {
            if (trace_fault_context && executed >= next_heartbeat_insns) { next_heartbeat_insns = executed + (1ull << 20); heartbeat_due(); }
            if (dbt_enabled && eip != thunks.sentinel() && !thunks.at(eip)) {
                mem.fault_eip = eip;  // validation, translation and dispatch fault at this block's PC, not a stale thunk address
                auto unsupported_it = dbt_unsupported.find(eip);
                if (unsupported_it != dbt_unsupported.end()) {
                    bool stale = false;
                    for (const auto& page : unsupported_it->second.pages)
                        stale |= mem.page_generation(page.first << 12) != page.second;
                    if (stale) dbt_unsupported.erase(unsupported_it);
                    else {
                        if (state_live) sync_state();
                        ++dbt_fallbacks[unsupported_it->second.key]; ++interpreted_blocks; step(); continue;
                    }
                }
                dbt::RuntimeBlock* block_ptr = chained && chained->guest_pc == eip ? chained : nullptr;
                chained = nullptr;
                auto it = dbt_cache.end();
                if (!block_ptr) {
                    for (dbt::RuntimeBlock* cached : dbt_inline_cache)
                        if (cached && cached->guest_pc == eip) { block_ptr = cached; break; }
                }
                if (!block_ptr) it = dbt_cache.find(eip);
                auto valid = [&](dbt::RuntimeBlock* block) {
                    if (!block) return false;
                    for (const auto& page : block->page_generations)
                        if (mem.page_generation(page.first << 12) != page.second) return false;
                    for (const auto& page : block->memory_generations)
                        if (mem.page_generation(page.first << 12) != page.second) return false;
                    for (uint32_t i = 0; i < block->guest_length; ++i)
                        if (mem.fetch8(block->guest_pc + i) != block->guest_bytes[i]) return false;
                    return true;
                };
                auto translatable_range = [&](uint32_t addr, uint8_t size, uint8_t need) {
                    uint64_t end = uint64_t(addr) + size;
                    if (!size || end > Memory::ADDRESS_SPACE_SIZE) return false;
                    uint32_t first = addr >> 12, last = uint32_t((end - 1) >> 12);
                    for (uint32_t page = first;; ++page) {
                        uint8_t protection = mem.protect_of(page << 12);
                        if (!mem.mapped(page << 12) || !(protection & need) ||
                            (need == PROT_W && !(protection & PROT_W))) return false;
                        if (page == last) break;
                    }
                    return true;
                };
                auto holds_translated_code = [&](uint32_t page) { return dbt_code_pages.count(page) != 0; };
                if (block_ptr && !valid(block_ptr)) { dbt_erase({eip}); block_ptr = nullptr; }
                if (!block_ptr && it != dbt_cache.end()) {
                    block_ptr = &it->second;
                    if (!valid(block_ptr)) { dbt_erase({eip}); block_ptr = nullptr; }
                }
                if (!block_ptr) {
                    std::vector<uint8_t> bytes;
                    std::vector<std::pair<uint32_t, uint32_t>> memory_generations;
                    auto note_generation = [&](uint32_t page) {
                        if (std::find_if(memory_generations.begin(), memory_generations.end(),
                                         [page](const auto& entry) { return entry.first == page; }) == memory_generations.end())
                            memory_generations.emplace_back(page, mem.page_generation(page << 12));
                    };
                    try {
                        std::vector<uint32_t> store_pages;
                        // Offset and opcode of each decoded instruction, with the block state before it was added.
                        struct StartEntry { size_t pc; uint8_t opcode; size_t store_pages_n; size_t mem_gen_n; bool may_fault; };
                        std::vector<StartEntry> starts;
                        size_t pc = 0; uint8_t last_opcode = 0; bool interpreter_boundary = false, may_fault = false;
                        bool needs_prot = false, needs_generation = false;
                        while (pc < 64 && uint64_t(eip) + pc < Memory::ADDRESS_SPACE_SIZE) {
                            // Prefetch the 15-byte architectural maximum: 0x83 /r with SIB+disp32+imm8 is 8 bytes.
                            // A fault past the instruction's own bytes only ends the prefetch.
                            while (bytes.size() < pc + 15 && uint64_t(eip) + bytes.size() < Memory::ADDRESS_SPACE_SIZE) {
                                try { bytes.push_back(mem.fetch8(eip + uint32_t(bytes.size()))); }
                                catch (const Fault&) { if (bytes.size() <= pc) throw; break; }
                            }
                            uint32_t ea = 0; bool memory = false, absolute_memory = false, memory_write = false;
                            uint8_t memory_size = 0, opcode = bytes[pc]; last_opcode = opcode;
                            size_t len;
                            try { len = dbt::runtime_instruction(bytes, pc, ea, memory, absolute_memory, memory_write, memory_size); }
                            catch (const std::runtime_error&) { if (!pc) throw; interpreter_boundary = true; break; }
                            const StartEntry entry{pc, opcode, store_pages.size(), memory_generations.size(), may_fault};  // state before this instruction's effects
                            if (memory && !absolute_memory) needs_prot = true;
                            if ((opcode >= 0x50 && opcode <= 0x5F) || opcode == 0x68 || opcode == 0x6A ||
                                opcode == 0x8F || opcode == 0x9C || opcode == 0xC2 || opcode == 0xC3 || opcode == 0xC9 || opcode == 0xE8 ||
                                (opcode == 0xFF && (((bytes[pc + 1] >> 3) & 7) == 2 || ((bytes[pc + 1] >> 3) & 7) == 6)))
                                needs_prot = true;
                            if ((memory && memory_write) || (opcode == 0xFF && ((bytes[pc + 1] >> 3) & 7) == 2)) needs_generation = true;  // CALL r/m32 stores its return address
                            if (memory && absolute_memory) may_fault = true;
                            if (memory && absolute_memory) {
                                uint8_t need = memory_write ? PROT_W : PROT_R;
                                // Record the operand pages first so a protection or mapping failure
                                // is retried once their generation moves.
                                for (uint64_t page = ea >> 12, stop = (std::min<uint64_t>(uint64_t(ea) + std::max<uint8_t>(memory_size, 1), Memory::ADDRESS_SPACE_SIZE) - 1) >> 12; page <= stop; ++page)
                                    note_generation(uint32_t(page));
                                if (!translatable_range(ea, memory_size, need))
                                    throw std::runtime_error(memory_write ? "DBT absolute store page is not writable" : "DBT absolute load page is not readable");
                                uint64_t end = uint64_t(ea) + memory_size;
                                uint32_t first = ea >> 12, last = uint32_t((end - 1) >> 12);
                                for (uint32_t page = first;; ++page) {
                                    if (memory_write && holds_translated_code(page))
                                        throw std::runtime_error("DBT store targets translated code");
                                    if (memory_write && std::find(store_pages.begin(), store_pages.end(), page) == store_pages.end())
                                        store_pages.push_back(page);
                                    if (page == last) break;
                                }
                            }
                            starts.push_back(entry);
                            pc += len;
                            // An F2 or F3 in front of a branch is a hint the hardware ignores: the branch opcode follows it.
                            const size_t branch_at = pc - len + (len > 1 && (bytes[pc - len] == 0xF2 || bytes[pc - len] == 0xF3) ? 1 : 0);
                            const uint8_t branch = bytes[branch_at];
                            if (branch_at != pc - len) last_opcode = branch;
                            if ((branch >= 0x70 && branch <= 0x7F) || (branch == 0x0F && (bytes[branch_at + 1] & 0xF0) == 0x80) || branch == 0xC2 || branch == 0xC3 || branch == 0xE8 || branch == 0xE9 || branch == 0xEB || branch == 0xE2 || branch == 0xE3 ||
                                (branch == 0xFF && (((bytes[branch_at + 1] >> 3) & 7) == 2 || ((bytes[branch_at + 1] >> 3) & 7) == 4))) break;
                        }
                        if (!pc) throw std::runtime_error("DBT block has no supported instruction");
                        bytes.resize(pc);
                        std::vector<dbt::InstructionMap> instruction_map;
                        std::vector<uint8_t> native;
                        // Drops the last instruction and restores the block state right after the one before it.
                        auto pop_last = [&] {
                            const StartEntry popped = starts.back(); starts.pop_back();
                            pc = popped.pc; last_opcode = starts.back().opcode;
                            store_pages.resize(popped.store_pages_n); memory_generations.resize(popped.mem_gen_n);
                            may_fault = popped.may_fault;
                            bytes.resize(pc); instruction_map.clear();
                        };
                        for (;;) {
                            try {
                                native = dbt::runtime_translate(bytes, eip, &instruction_map,
                                                                (needs_prot || needs_generation) ? mem.prot.data() : nullptr,
                                                                needs_generation ? mem.generation.data() : nullptr);
                            } catch (const std::runtime_error&) {
                                // Keep the translatable prefix of a rejected block (one ending in a call
                                // through a register, say): only the rejected instruction is interpreted,
                                // as its own block, instead of every instruction before it.
                                if (starts.size() < 2) throw;
                                pop_last(); interpreter_boundary = true;
                                continue;
                            }
                            if (native.size() <= dbt::Executable::max_code_size()) break;
                            // Too big for one page: end the block earlier. The instruction now at its end was
                            // translatable, so the block chains to the rest even if the decode stopped at an
                            // instruction that only the interpreter runs.
                            if (starts.size() < 2) throw std::runtime_error("translated block exceeds one page");
                            pop_last(); interpreter_boundary = false;
                        }
                        // Checked on the final block, so a store in a popped tail does not reject the prefix.
                        uint32_t code_first_page = eip >> 12, code_last_page = uint32_t((uint64_t(eip) + pc - 1) >> 12);
                        for (uint32_t page : store_pages)
                            if (page >= code_first_page && page <= code_last_page)
                                throw std::runtime_error("DBT store targets translated code");
                        dbt::RuntimeBlock block;
                        block.guest_pc = eip; block.guest_length = uint32_t(pc); block.exit_opcode = last_opcode;
                        block.interpreter_boundary = interpreter_boundary; block.xmm_mask = dbt::runtime_xmm_mask(bytes); block.uses_xmm = block.xmm_mask != 0; block.guest_bytes = bytes;
                        block.may_fault = may_fault;
                        block.memory_generations = memory_generations;
                        block.store_pages = std::move(store_pages);
                        uint32_t first_page = eip >> 12, last_page = uint32_t((uint64_t(eip) + pc - 1) >> 12);
                        if (last_page < first_page) throw std::runtime_error("DBT block page range wraps");
                        for (uint32_t page = first_page;; ++page) {
                            block.page_generations.emplace_back(page, mem.page_generation(page << 12));
                            if (page == last_page) break;
                        }
                        block.instruction_map = std::move(instruction_map);
                        block.code = std::make_unique<dbt::Executable>(native);
                        for (const auto& page : block.page_generations) ++dbt_code_pages[page.first];
                        block_ptr = &dbt_cache.emplace(eip, std::move(block)).first->second;
                    } catch (const std::exception& ex) {
                        std::string key = dbt_fallback_key(eip, ex.what());
                        // Cover every byte the decoder could have read (x86 instructions are <= 15 bytes).
                        const uint64_t reach = std::max<uint64_t>(bytes.size() + 1, 16);
                        for (uint64_t page = eip >> 12, stop = (std::min<uint64_t>(uint64_t(eip) + reach, Memory::ADDRESS_SPACE_SIZE) - 1) >> 12; page <= stop; ++page)
                            note_generation(uint32_t(page));
                        dbt_unsupported.emplace(eip, DbtUnsupported{key, std::move(memory_generations)});
                        if (state_live) sync_state();
                        ++dbt_fallbacks[key]; ++interpreted_blocks; step(); continue;
                    }
                }
                if (executed + block_ptr->instruction_map.size() > limit) {
                    if (state_live) sync_state();
                    ++interpreted_blocks; step(); continue;
                }
                state.fallback_eip = 0xffffffffu; state.exit_eip = 0xffffffffu; state.fs_base = fs_base;
                if (!state_live) {
                    std::memcpy(state.reg, reg, sizeof reg);
                    if (block_ptr->uses_xmm) {
                        std::memcpy(state.xmm, xmm.r, sizeof state.xmm);
                        state_xmm_live = true;
                    }
                    state.eip = eip; state.eflags = eflags; state.memory = mem.base(); state.fpu = fpu;
                    state.mxcsr = mxcsr;
                } else if (block_ptr->uses_xmm && !state_xmm_live) {
                    std::memcpy(state.xmm, xmm.r, sizeof state.xmm);
                    state_xmm_live = true;
                }
                record_recent_eip(eip);
                uint32_t next = block_ptr->may_fault ? execute_dbt_block(block_ptr, state, state_xmm_live) : block_ptr->code->operator()(state);
                const uint32_t fallback_eip = state.fallback_eip;
                const uint32_t exit_eip = state.exit_eip;
                eip = next; eflags = state.eflags; mxcsr = state.mxcsr;
                if (block_ptr->uses_xmm) state_xmm_live = true;
                ++translated_blocks;
                if (fallback_eip != 0xffffffffu) {
                    sync_state();
                    for (const auto& m : block_ptr->instruction_map) executed += m.guest_eip < fallback_eip;
                    ++interpreted_blocks;
                    step();
                    continue;
                }
                if (exit_eip != 0xffffffffu) {
                    sync_state();
                    for (const auto& m : block_ptr->instruction_map) executed += m.guest_eip < exit_eip;
                    continue;
                }
                executed += block_ptr->instruction_map.size();
                chained = nullptr;
                if (!block_ptr->interpreter_boundary) {
                    bool indirect = block_ptr->exit_opcode == 0xC2 || block_ptr->exit_opcode == 0xC3 || block_ptr->exit_opcode == 0xFF || block_ptr->exit_opcode == 0x8F;
                    auto successor = dbt_cache.find(next);
                    if (successor != dbt_cache.end()) {
                        if (indirect) {
                            dbt_inline_cache[next & 3] = &successor->second;
                            if (valid(&successor->second)) chained = &successor->second;
                        } else {
                            block_ptr->linked_target = &successor->second;
                            if (valid(block_ptr->linked_target)) chained = block_ptr->linked_target;
                        }
                    }
                }
                if (chained) state_live = true;
                else {
                    sync_state();
                }
                continue;
            }
            if (state_live) sync_state();
            ++interpreted_blocks; step();
        }
        if (state_live) sync_state();
    }

    // --- interpreter ---
    uint32_t mask(unsigned n) const { return n == 4 ? 0xffffffffu : n == 2 ? 0xffffu : 0xffu; }
    uint32_t msb(unsigned n) const { return 1u << (8 * n - 1); }
    uint32_t sx(uint32_t v, unsigned n) const { return n == 4 ? v : n == 2 ? uint32_t(int32_t(int16_t(v))) : uint32_t(int32_t(int8_t(v))); }
    void setf(uint32_t f, bool on) { eflags = on ? (eflags | f) : (eflags & ~f); }
    bool f(uint32_t m) const { return (eflags & m) != 0; }
    void szp(uint32_t r, unsigned n) {
        r &= mask(n); setf(ZF, !r); setf(SF, r & msb(n));
        uint8_t b = uint8_t(r); b ^= b >> 4; b ^= b >> 2; b ^= b >> 1; setf(PF, !(b & 1));
    }
    uint32_t getreg(unsigned i, unsigned n) const {
        if (n == 1) return i < 4 ? (reg[i] & 0xff) : ((reg[i - 4] >> 8) & 0xff);
        return reg[i] & mask(n);
    }
    void setreg(unsigned i, unsigned n, uint32_t v) {
        if (n == 4) reg[i] = v;
        else if (n == 2) reg[i] = (reg[i] & 0xffff0000u) | (v & 0xffff);
        else if (i < 4) reg[i] = (reg[i] & ~0xffu) | (v & 0xff);
        else reg[i - 4] = (reg[i - 4] & ~0xff00u) | ((v & 0xff) << 8);
    }
    uint32_t alu(unsigned op, uint32_t a, uint32_t b, unsigned n) {
        uint32_t m = mask(n), c = (op == 2 || op == 3) && f(CF) ? 1 : 0; uint64_t r;
        a &= m; b &= m;
        switch (op) {
        case 0: case 2: r = uint64_t(a) + b + c; setf(CF, r >> (8 * n) & 1); setf(OF, (a ^ r) & (b ^ r) & msb(n)); setf(AF, (a ^ b ^ r) & 0x10); break;
        case 3: case 5: case 7: r = uint64_t(a) - b - c; setf(CF, uint64_t(b) + c > a); setf(OF, (a ^ b) & (a ^ r) & msb(n)); setf(AF, (a ^ b ^ r) & 0x10); break;
        case 1: r = a | b; setf(CF, 0); setf(OF, 0); setf(AF, 0); break;
        case 4: r = a & b; setf(CF, 0); setf(OF, 0); setf(AF, 0); break;
        default: r = a ^ b; setf(CF, 0); setf(OF, 0); setf(AF, 0); break;
        }
        szp(uint32_t(r), n); return uint32_t(r) & m;
    }
    uint32_t incdec(bool dec, uint32_t a, unsigned n) {
        bool cf = f(CF); uint32_t r = alu(dec ? 5 : 0, a, 1, n); setf(CF, cf); return r;
    }
    uint32_t shift(unsigned op, uint32_t a, unsigned cnt, unsigned n) {
        cnt &= 31; if (!cnt) return a & mask(n);
        unsigned bits = 8 * n; uint32_t m = mask(n); a &= m; uint32_t r; bool cf;
        switch (op) {
        case 0: { unsigned k = cnt % bits; if (!k) { setf(CF, a & 1); return a; } r = ((a << k) | (a >> (bits - k))) & m; cf = r & 1; setf(CF, cf); if (cnt == 1) setf(OF, bool(r & msb(n)) != cf); return r; }
        case 1: { unsigned k = cnt % bits; if (!k) { setf(CF, a & msb(n)); return a; } r = ((a >> k) | (a << (bits - k))) & m; cf = r & msb(n); setf(CF, cf); if (cnt == 1) setf(OF, bool(r & msb(n)) != bool(r & (msb(n) >> 1))); return r; }
        case 2: case 3: {
            cf = f(CF);
            for (unsigned i = 0; i < cnt; ++i) {
                if (op == 2) { bool next = (a & msb(n)) != 0; a = ((a << 1) | uint32_t(cf)) & m; cf = next; }
                else { bool next = (a & 1) != 0; a = (a >> 1) | (uint32_t(cf) << (bits - 1)); cf = next; }
            }
            r = a; setf(CF, cf);
            if (cnt == 1) setf(OF, op == 2 ? bool(r & msb(n)) != cf : bool(r & msb(n)) != bool(r & (msb(n) >> 1)));
            return r;
        }
        case 4: case 6: { uint64_t t = uint64_t(a) << cnt; r = uint32_t(t) & m; cf = (t >> bits) & 1; setf(CF, cf); if (cnt == 1) setf(OF, bool(r & msb(n)) != cf); break; }
        case 5: r = a >> cnt; setf(CF, (a >> (cnt - 1)) & 1); if (cnt == 1) setf(OF, a & msb(n)); break;
        case 7: { int32_t s = int32_t(sx(a, n)); r = uint32_t(s >> cnt) & m; setf(CF, (uint32_t(s) >> (cnt - 1)) & 1); if (cnt == 1) setf(OF, 0); break; }
        default: unsupported("shift group");
        }
        szp(r, n); return r;
    }
    bool cond(unsigned c) const {
        bool r;
        switch (c >> 1) {
        case 0: r = f(OF); break; case 1: r = f(CF); break; case 2: r = f(ZF); break; case 3: r = f(CF) || f(ZF); break;
        case 4: r = f(SF); break; case 5: r = f(PF); break; case 6: r = f(SF) != f(OF); break;
        default: r = f(ZF) || (f(SF) != f(OF)); break;
        }
        return c & 1 ? !r : r;
    }

    // Instruction decode state (valid for the instruction being executed).
    uint32_t start = 0, seg = 0; unsigned osz = 4, rep = 0; bool lock = false, p66 = false, addr16 = false;
    uint8_t fetch() { mem.fault_eip = start; return mem.fetch8(eip++); }
    uint32_t fetchn(unsigned n) { uint32_t v = 0; for (unsigned i = 0; i < n; ++i) v |= uint32_t(fetch()) << (8 * i); return v; }
    [[noreturn]] void unsupported(const char* what, uint32_t status = 0) {
        char b[160]; int k = snprintf(b, sizeof b, "unsupported x86 instruction (%s) at 0x%08x:", what, start);
        for (unsigned i = 0; i < 6 && k < int(sizeof b) - 4; ++i) { try { k += snprintf(b + k, sizeof b - k, " %02x", mem.fetch8(start + i)); } catch (...) { break; } }
        Fault fault(FaultKind::Unsupported, start, 0, b); fault.status = status; throw fault;
    }
    [[noreturn]] void privileged(const char* what) { unsupported(what, 0xC0000096u); }  // STATUS_PRIVILEGED_INSTRUCTION
    struct Rm { bool isreg; uint32_t v; unsigned regno; uint32_t ea; };
    uint32_t modrm_reg = 0;
    // 16-bit ModR/M (the 0x67 prefix): the offset comes from BX, BP, SI, DI and a displacement and wraps at 16 bits
    // before the segment base is added, so it never leaves the first 64 KiB of the segment.
    uint32_t ea16(unsigned mod, unsigned rm) {
        if (mod == 0 && rm == 6) return fetchn(2);
        uint32_t ea;
        switch (rm) {
        case 0: ea = reg[EBX] + reg[ESI]; break; case 1: ea = reg[EBX] + reg[EDI]; break;
        case 2: ea = reg[EBP] + reg[ESI]; break; case 3: ea = reg[EBP] + reg[EDI]; break;
        case 4: ea = reg[ESI]; break; case 5: ea = reg[EDI]; break;
        case 6: ea = reg[EBP]; break; default: ea = reg[EBX]; break;
        }
        if (mod == 1) ea += uint32_t(int32_t(int8_t(fetch())));
        else if (mod == 2) ea += fetchn(2);
        return ea & 0xffffu;
    }
    Rm modrm() {
        uint8_t m = fetch(); unsigned mod = m >> 6, rm = m & 7; modrm_reg = (m >> 3) & 7;
        if (mod == 3) return {true, 0, rm, 0};
        if (addr16) return {false, 0, 0, ea16(mod, rm)};
        uint32_t ea = 0;
        if (rm == 4) {
            uint8_t sib = fetch(); unsigned sc = sib >> 6, idx = (sib >> 3) & 7, base = sib & 7;
            if (idx != 4) ea += reg[idx] << sc;
            if (base == 5 && mod == 0) ea += fetchn(4); else ea += reg[base];
        } else if (rm == 5 && mod == 0) ea = fetchn(4);
        else ea = reg[rm];
        if (mod == 1) ea += uint32_t(int32_t(int8_t(fetch())));
        else if (mod == 2) ea += fetchn(4);
        return {false, 0, 0, ea};
    }
    uint32_t rd(const Rm& r, unsigned n) { return r.isreg ? getreg(r.regno, n) : mem.r(r.ea + seg, n); }
    void wr(const Rm& r, unsigned n, uint32_t v) { if (r.isreg) setreg(r.regno, n, v); else mem.w(r.ea + seg, v, n); }

    void step() {
        if (++executed > limit) throw Fault(FaultKind::InstructionLimit, eip, 0, "instruction limit exceeded");
        record_recent_eip(eip);
        if (const Thunk* t = thunks.at(eip)) { host_call(*t); return; }
        if (eip >= thunks.base && eip < thunks.base + thunks.span()) { mem.fault_eip = eip; throw Fault(FaultKind::BadThunk, eip, eip, "execution inside thunk page off a stub boundary"); }
        start = eip; seg = 0; osz = 4; rep = 0; lock = false; p66 = false; addr16 = false; mem.fault_eip = eip;
        uint8_t op;
        for (;;) {  // prefixes
            op = fetch();
            if (op == 0x66) { osz = 2; p66 = true; } else if (op == 0xF3 || op == 0xF2) rep = op;
            else if (op == 0x64) seg = fs_base; else if (op == 0x65) seg = gs_base;
            else if (op == 0xF0) lock = true;
            else if (op == 0x67) addr16 = true;
            else if (op == 0x2E || op == 0x36 || op == 0x3E || op == 0x26) {}
            else break;
        }
        // 0x67 changes the ModR/M and moffs forms; the string, XLAT and loop forms would count in SI, DI and CX instead.
        if (addr16 && ((op >= 0xA4 && op <= 0xAF && op != 0xA8 && op != 0xA9) || op == 0xD7 || (op >= 0xE0 && op <= 0xE3)))
            unsupported("0x67 string, xlat or loop form");
        unsigned n = osz;
        if (op < 0x40 && (op & 7) < 6) {  // 00-3F ALU forms
            unsigned aop = op >> 3, form = op & 7;
            if (form < 4) {
                unsigned sz = (form & 1) ? n : 1; Rm r = modrm(); uint32_t a, b;
                if (form < 2) { a = rd(r, sz); b = getreg(modrm_reg, sz); uint32_t v = alu(aop, a, b, sz); if (aop != 7) wr(r, sz, v); }
                else { a = getreg(modrm_reg, sz); b = rd(r, sz); uint32_t v = alu(aop, a, b, sz); if (aop != 7) setreg(modrm_reg, sz, v); }
            } else {
                unsigned sz = form == 4 ? 1 : n; uint32_t imm = fetchn(sz); uint32_t v = alu(aop, getreg(0, sz), imm, sz);
                if (aop != 7) setreg(0, sz, v);
            }
            return;
        }
        switch (op) {
        case 0x0F: step0f(); return;
        case 0x60: {  // pushad / pushaw
            if (n == 2) {  // AX CX DX BX SP BP SI DI, 16 bits each; SP is its value before the push
                const uint32_t top = reg[ESP];
                check_frame16(int64_t(top) - 16, PROT_W);
                const uint32_t vals[8] = {reg[EAX], reg[ECX], reg[EDX], reg[EBX], top, reg[EBP], reg[ESI], reg[EDI]};
                for (unsigned i = 0; i < 8; ++i) mem.w(top - 2 * (i + 1), vals[i], 2);
                reg[ESP] = top - 16; return; }
            uint32_t sp = reg[ESP];
            for (int i : {EAX, ECX, EDX, EBX}) push(reg[i]);
            push(sp); for (int i : {EBP, ESI, EDI}) push(reg[i]); return; }
        case 0x61: {  // popad / popaw
            if (n == 2) {  // DI SI BP, skip SP, BX DX CX AX; the upper halves of the registers are kept
                const uint32_t base = reg[ESP];
                check_frame16(int64_t(base), PROT_R);
                setreg(EDI, 2, mem.r(base, 2)); setreg(ESI, 2, mem.r(base + 2, 2)); setreg(EBP, 2, mem.r(base + 4, 2));
                setreg(EBX, 2, mem.r(base + 8, 2)); setreg(EDX, 2, mem.r(base + 10, 2));
                setreg(ECX, 2, mem.r(base + 12, 2)); setreg(EAX, 2, mem.r(base + 14, 2));
                reg[ESP] = base + 16; return; }
            for (int i : {EDI, ESI, EBP}) reg[i] = pop();
            pop(); for (int i : {EBX, EDX, ECX, EAX}) reg[i] = pop(); return; }
        case 0x62: unsupported("bound");
        case 0x63: unsupported("arpl");
        case 0x6C: case 0x6D: case 0x6E: case 0x6F: privileged("ins/outs");
        case 0x9B: return;  // fwait: the interpreter is synchronous
        case 0x9C: {  // pushfd/pushfw
            uint32_t v = (eflags & 0x00200cd7u) | 2u; if (n == 2) push16(uint16_t(v)); else push(v); return; }
        case 0x9D: {  // popfd/popfw
            uint32_t v = n == 2 ? pop16() : pop();
            const uint32_t mask = n == 2 ? 0x0cd5u : 0x00200cd5u;  // popfw leaves EFLAGS.ID alone
            eflags = (eflags & ~mask) | (v & mask) | 2u; return; }
        case 0x9E: {  // sahf
            uint32_t ah = (reg[EAX] >> 8) & 0xff;
            eflags = (eflags & ~0xd5u) | (ah & 0xd5u) | 2u; return; }
        case 0x9F: reg[EAX] = (reg[EAX] & 0xffff00ffu) | ((eflags & 0xd5u) << 8); return;  // lahf
        case 0xC8: {  // enter imm16, imm8
            if (n != 4) unsupported("enter 16-bit");
            uint16_t alloc = uint16_t(fetchn(2)); unsigned level = fetch() & 31;
            push(reg[EBP]); uint32_t frame = reg[ESP];
            if (level > 0) for (unsigned i = 1; i < level; ++i) { reg[EBP] -= 4; push(mem.r32(reg[EBP])); }
            if (level > 0) push(frame);
            reg[EBP] = frame; reg[ESP] -= alloc; return; }
        case 0xCA: { uint16_t pop_n = uint16_t(fetchn(2)); eip = pop(); reg[ESP] += pop_n; return; }
        case 0xCB: eip = pop(); return;  // retf: flat model, same as ret
        case 0xCD: trace_int_vector(); unsupported("int imm8");
        case 0xCE: unsupported("into");
        case 0xCF: unsupported("iret");
        case 0xD7: setreg(EAX, 1, mem.r8((reg[EBX] + (reg[EAX] & 0xffu)) + seg)); return;  // xlatb
        case 0xD8: case 0xD9: case 0xDA: case 0xDB: case 0xDC: case 0xDD: case 0xDE: case 0xDF:
            x87(op); return;
        case 0xE0: case 0xE1: case 0xE2: {  // loopne/loope/loop rel8
            int32_t d = int8_t(fetch()); --reg[ECX];
            bool take = op == 0xE2 ? reg[ECX] != 0 : op == 0xE1 ? (reg[ECX] != 0 && f(ZF)) : (reg[ECX] != 0 && !f(ZF));
            if (take) eip += d;
            return; }
        case 0xE3: { int32_t d = int8_t(fetch()); if (!reg[ECX]) eip += d; return; }  // jecxz
        case 0xE4: case 0xE5: case 0xE6: case 0xE7: case 0xEC: case 0xED: case 0xEE: case 0xEF:
            privileged("in/out");
        case 0xF5: setf(CF, !f(CF)); return;  // cmc
        case 0xFA: case 0xFB: privileged("cli/sti");
        case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46: case 0x47:
            setreg(op & 7, n, incdec(false, getreg(op & 7, n), n)); return;
        case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4E: case 0x4F:
            setreg(op & 7, n, incdec(true, getreg(op & 7, n), n)); return;
        case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:
            if (n == 2) push16(uint16_t(reg[op & 7])); else push(reg[op & 7]); return;
        case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F:
            if (n == 2) setreg(op & 7, 2, pop16()); else { uint32_t v = pop(); reg[op & 7] = v; } return;
        case 0x06: if (n == 2) push16(seg_reg[0]); else push(seg_reg[0]); return;  // PUSH ES
        case 0x0E: if (n == 2) push16(seg_reg[1]); else push(seg_reg[1]); return;  // PUSH CS
        case 0x16: if (n == 2) push16(seg_reg[2]); else push(seg_reg[2]); return;  // PUSH SS
        case 0x1E: if (n == 2) push16(seg_reg[3]); else push(seg_reg[3]); return;  // PUSH DS
        case 0x07: seg_reg[0] = n == 2 ? pop16() : uint16_t(pop()); return;  // POP ES: the value is read before ESP moves
        case 0x17: seg_reg[2] = n == 2 ? pop16() : uint16_t(pop()); return;  // POP SS
        case 0x1F: seg_reg[3] = n == 2 ? pop16() : uint16_t(pop()); return;  // POP DS
        case 0x68: { uint32_t v = fetchn(n == 2 ? 2 : 4); if (n == 2) push16(uint16_t(v)); else push(v); return; }
        case 0x6A: { uint32_t v = sx(fetch(), 1); if (n == 2) push16(uint16_t(v)); else push(v); return; }
        case 0x69: case 0x6B: {
            Rm r = modrm(); uint32_t a = rd(r, n), b = op == 0x69 ? fetchn(n == 2 ? 2 : 4) : sx(fetch(), 1);
            setreg(modrm_reg, n, imul2(a, b, n)); return; }
        case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
        case 0x78: case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7E: case 0x7F: {
            int32_t d = int8_t(fetch()); if (cond(op & 15)) eip += d; return; }
        case 0x80: case 0x81: case 0x82: case 0x83: {
            unsigned sz = (op & 1) ? n : 1; Rm r = modrm(); unsigned aop = modrm_reg;
            uint32_t imm = op == 0x83 ? sx(fetch(), 1) : fetchn(sz);
            uint32_t v = alu(aop, rd(r, sz), imm, sz); if (aop != 7) wr(r, sz, v); return; }
        case 0x84: case 0x85: { unsigned sz = (op & 1) ? n : 1; Rm r = modrm(); alu(4, rd(r, sz), getreg(modrm_reg, sz), sz); return; }
        case 0x86: case 0x87: { unsigned sz = (op & 1) ? n : 1; Rm r = modrm(); uint32_t a = rd(r, sz), b = getreg(modrm_reg, sz); wr(r, sz, b); setreg(modrm_reg, sz, a); return; }
        case 0x88: case 0x89: { unsigned sz = (op & 1) ? n : 1; Rm r = modrm(); wr(r, sz, getreg(modrm_reg, sz)); return; }
        case 0x8A: case 0x8B: { unsigned sz = (op & 1) ? n : 1; Rm r = modrm(); setreg(modrm_reg, sz, rd(r, sz)); return; }
        case 0x8C: {  // MOV r/m16, Sreg: a memory destination is always 16 bits, a 32-bit register is zero extended
            Rm r = modrm();
            if (modrm_reg >= 6) unsupported("8c /6-7");
            const uint16_t v = seg_reg[modrm_reg];
            if (!r.isreg) mem.w(r.ea + seg, v, 2);
            else if (n == 2) setreg(r.regno, 2, v);
            else reg[r.regno] = v;
            return;
        }
        case 0x8E: {  // MOV Sreg, r/m16: always reads 16 bits; CS is not loadable
            Rm r = modrm();
            if (modrm_reg == 1 || modrm_reg >= 6) unsupported("8e /1,6,7");
            const uint16_t v = uint16_t(rd(r, 2));
            seg_reg[modrm_reg] = v;
            return;
        }
        case 0x8D: { Rm r = modrm(); if (r.isreg) unsupported("lea reg"); setreg(modrm_reg, n, r.ea); return; }
        case 0x8F: {  // a memory destination is written before ESP moves, so a fault leaves ESP alone; POP ESP keeps x86 semantics
            Rm r = modrm(); if (modrm_reg) unsupported("8f /n");
            if (r.isreg) { uint32_t v = n == 2 ? pop16() : pop(); wr(r, n, v); }
            else { uint32_t v = mem.r(reg[ESP], n); wr(r, n, v); reg[ESP] += n; }
            return; }
        case 0x90: return;  // nop / pause
        case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97: { uint32_t a = getreg(0, n), b = getreg(op & 7, n); setreg(0, n, b); setreg(op & 7, n, a); return; }
        case 0x98: if (n == 4) reg[EAX] = sx(reg[EAX], 2); else setreg(0, 2, sx(reg[EAX], 1)); return;
        case 0x99: if (n == 4) reg[EDX] = int32_t(reg[EAX]) < 0 ? 0xffffffffu : 0; else setreg(2, 2, int16_t(reg[EAX]) < 0 ? 0xffff : 0); return;
        case 0xA0: case 0xA1: { unsigned sz = (op & 1) ? n : 1; setreg(0, sz, mem.r(fetchn(addr16 ? 2 : 4) + seg, sz)); return; }
        case 0xA2: case 0xA3: { unsigned sz = (op & 1) ? n : 1; mem.w(fetchn(addr16 ? 2 : 4) + seg, getreg(0, sz), sz); return; }
        case 0xA4: case 0xA5: case 0xA6: case 0xA7: case 0xAA: case 0xAB: case 0xAC: case 0xAD: case 0xAE: case 0xAF:
            stringop(op, (op & 1) ? n : 1); return;
        case 0xA8: case 0xA9: { unsigned sz = (op & 1) ? n : 1; alu(4, getreg(0, sz), fetchn(sz), sz); return; }
        case 0xB0: case 0xB1: case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: case 0xB7: setreg(op & 7, 1, fetch()); return;
        case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD: case 0xBE: case 0xBF: setreg(op & 7, n, fetchn(n)); return;
        case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3: {
            unsigned sz = (op & 1) ? n : 1; Rm r = modrm(); unsigned sop = modrm_reg;
            unsigned cnt = op < 0xD0 ? fetch() : op < 0xD2 ? 1 : reg[ECX] & 0xff;
            wr(r, sz, shift(sop, rd(r, sz), cnt, sz)); return; }
        case 0xC2: { uint16_t pop_n = uint16_t(fetchn(2)); eip = pop(); reg[ESP] += pop_n; return; }
        case 0xC3: eip = pop(); return;
        case 0xC6: case 0xC7: { unsigned sz = (op & 1) ? n : 1; Rm r = modrm(); if (modrm_reg) unsupported("c6/c7 /n"); wr(r, sz, fetchn(sz)); return; }
        case 0xC9: reg[ESP] = reg[EBP]; reg[EBP] = pop(); return;
        case 0xCC: throw Fault(FaultKind::Breakpoint, start, start, "int3 breakpoint");
        case 0xE8: { int32_t d = int32_t(fetchn(4)); push(eip); eip += d; return; }
        case 0xE9: { int32_t d = int32_t(fetchn(4)); eip += d; return; }
        case 0xEB: { int32_t d = int8_t(fetch()); eip += d; return; }
        case 0xF4: unsupported("hlt");  // 0xF4 is the test harness stop sentinel: a plain Unsupported fault, never SEH
        case 0xF8: setf(CF, 0); return; case 0xF9: setf(CF, 1); return;
        case 0xFC: setf(DF, 0); return; case 0xFD: setf(DF, 1); return;
        case 0xF6: case 0xF7: group3((op & 1) ? n : 1); return;
        case 0xFE: case 0xFF: group45(op, n); return;
        default: unsupported("opcode");
        }
    }
    uint32_t imul2(uint32_t a, uint32_t b, unsigned n) {
        int64_t p = int64_t(int32_t(sx(a, n))) * int32_t(sx(b, n)); uint32_t r = uint32_t(p) & mask(n);
        bool ov = p != int64_t(int32_t(sx(r, n))); setf(CF, ov); setf(OF, ov); szp(r, n); setf(AF, 0); return r;
    }
    void stringop(uint8_t op, unsigned sz) {
        int step = f(DF) ? -int(sz) : int(sz);
        bool repeat = rep != 0;
        bool repne = rep == 0xF2;
        if (repeat && reg[ECX] && !f(DF) && (op <= 0xA5 || op == 0xAA || op == 0xAB)) {
            uint64_t bytes = uint64_t(reg[ECX]) * sz;
            if (bytes <= UINT32_MAX) {
                if (op <= 0xA5) {
                    uint64_t source = uint64_t(reg[ESI]) + seg;
                    if (source <= UINT32_MAX && mem.copy_forward(uint32_t(source), reg[EDI], uint32_t(bytes))) {
                        reg[ESI] += uint32_t(bytes); reg[EDI] += uint32_t(bytes); reg[ECX] = 0; return;
                    }
                } else if (mem.fill_forward(reg[EDI], getreg(0, sz), sz, uint32_t(bytes))) {
                    reg[EDI] += uint32_t(bytes); reg[ECX] = 0; return;
                }
            }
        }
        do {
            if (repeat && !reg[ECX]) break;
            if (op <= 0xA7) {  // movs copies; cmps compares and sets flags only
                // A segment override applies to DS:ESI only; ES:EDI is fixed.
                // movs never reads [EDI], so a store to a read-only page faults as a write.
                uint32_t a = mem.r(reg[ESI] + seg, sz);
                if (op <= 0xA5) mem.w(reg[EDI], a, sz);
                else alu(7, a, mem.r(reg[EDI], sz), sz);  // cmps: sub for flags only
                reg[ESI] += step; reg[EDI] += step;
            } else if (op <= 0xAB) { mem.w(reg[EDI], getreg(0, sz), sz); reg[EDI] += step; }
            else if (op <= 0xAD) { setreg(0, sz, mem.r(reg[ESI] + seg, sz)); reg[ESI] += step; }
            else {  // scas: cmp al/ax/eax against [edi] (ES-based, no override)
                uint32_t b = mem.r(reg[EDI], sz);
                alu(7, getreg(0, sz), b, sz);
                reg[EDI] += step;
            }
            if (repeat) --reg[ECX];
        } while (repeat && reg[ECX] &&
                 (((op >= 0xA6 && op <= 0xA7) || (op >= 0xAE && op <= 0xAF)) ? !(repne ? f(ZF) : !f(ZF)) : true));
        // rep movs/stos/lods run to ECX=0; only cmps/scas set ZF and stop early
        // (repe on ZF=1, repne on ZF=0). The old code only ran F3 movs-class ops.
    }
    void group3(unsigned sz) {
        Rm r = modrm(); unsigned sop = modrm_reg; uint32_t v = rd(r, sz);
        switch (sop) {
        case 0: case 1: alu(4, v, fetchn(sz), sz); return;
        case 2: wr(r, sz, ~v & mask(sz)); return;
        case 3: { uint32_t res = alu(5, 0, v, sz); setf(CF, v != 0); wr(r, sz, res); return; }
        case 4: case 5: {
            bool sg = sop == 5; uint64_t p; uint32_t lo, hi;
            if (sg) p = uint64_t(int64_t(int32_t(sx(getreg(0, sz), sz))) * int32_t(sx(v, sz)));
            else p = uint64_t(getreg(0, sz)) * v;
            lo = uint32_t(p) & mask(sz); hi = uint32_t(p >> (8 * sz)) & mask(sz);
            if (sz == 1) setreg(0, 2, uint32_t(p)); else { setreg(0, sz, lo); setreg(2, sz, hi); }
            bool ov = sg ? int64_t(p) != int64_t(int32_t(sx(lo, sz))) : hi != 0;
            setf(CF, ov); setf(OF, ov); return; }
        default: {
            bool sg = sop == 7; uint32_t d = v & mask(sz); if (!d) divfault();
            uint64_t num = sz == 1 ? getreg(0, 2) : sz == 2 ? (uint64_t(getreg(2, 2)) << 16 | getreg(0, 2)) : (uint64_t(reg[EDX]) << 32 | reg[EAX]);
            uint64_t q, rem; unsigned bits = 8 * sz;
            if (sg) {
                int64_t sn = sz == 1 ? int16_t(num) : sz == 2 ? int32_t(num) : int64_t(num), sd = int32_t(sx(d, sz));
                if (sn == INT64_MIN && sd == -1) divfault();
                int64_t sq = sn / sd, sr = sn % sd; int64_t lim = int64_t(1) << (bits - 1);
                if (sq >= lim || sq < -lim) divfault();
                q = uint64_t(sq); rem = uint64_t(sr);
            } else { q = num / d; rem = num % d; if (q >> bits) divfault(); }
            if (sz == 1) setreg(0, 2, uint32_t((rem & 0xff) << 8 | (q & 0xff)));
            else { setreg(0, sz, uint32_t(q)); setreg(2, sz, uint32_t(rem)); }
            return; }
        }
    }
    [[noreturn]] void divfault() { throw Fault(FaultKind::DivideError, start, 0, "divide error"); }
    void group45(uint8_t op, unsigned n) {
        unsigned sz = (op & 1) ? n : 1; Rm r = modrm(); unsigned sop = modrm_reg;
        if (sop < 2) { wr(r, sz, incdec(sop == 1, rd(r, sz), sz)); return; }
        if (op == 0xFE) unsupported("fe /n");
        switch (sop) {
        case 2: { uint32_t t = rd(r, 4); push(eip); eip = t; return; }
        case 4: eip = rd(r, 4); return;
        case 6: { uint32_t v = rd(r, n); if (n == 2) push16(uint16_t(v)); else push(v); return; }
        default: unsupported("ff far/ill");
        }
    }
    void step0f() {
        unsigned n = osz; uint8_t op = fetch();
        if (op >= 0x80 && op <= 0x8F) { int32_t d = int32_t(fetchn(4)); if (cond(op & 15)) eip += d; return; }
        if (op >= 0x90 && op <= 0x9F) { Rm r = modrm(); wr(r, 1, cond(op & 15)); return; }
        if (op >= 0x40 && op <= 0x4F) { Rm r = modrm(); uint32_t v = rd(r, n); if (cond(op & 15)) setreg(modrm_reg, n, v); return; }
        switch (op) {
        case 0x0B: throw Fault(FaultKind::InvalidOpcode, start, 0, "ud2");
        case 0x1F: { modrm(); return; }
        case 0xA0: if (n == 2) push16(seg_reg[4]); else push(seg_reg[4]); return;  // PUSH FS
        case 0xA8: if (n == 2) push16(seg_reg[5]); else push(seg_reg[5]); return;  // PUSH GS
        case 0xA1: seg_reg[4] = n == 2 ? pop16() : uint16_t(pop()); return;  // POP FS
        case 0xA9: seg_reg[5] = n == 2 ? pop16() : uint16_t(pop()); return;  // POP GS
        case 0xAF: { Rm r = modrm(); setreg(modrm_reg, n, imul2(getreg(modrm_reg, n), rd(r, n), n)); return; }
        case 0xB6: case 0xB7: { unsigned s = op == 0xB6 ? 1 : 2; Rm r = modrm(); setreg(modrm_reg, n, rd(r, s)); return; }
        case 0xBE: case 0xBF: { unsigned s = op == 0xBE ? 1 : 2; Rm r = modrm(); setreg(modrm_reg, n, sx(rd(r, s), s) & mask(n)); return; }
        case 0xC8: case 0xC9: case 0xCA: case 0xCB: case 0xCC: case 0xCD: case 0xCE: case 0xCF: {
            uint32_t v = reg[op & 7]; reg[op & 7] = v >> 24 | (v >> 8 & 0xff00) | (v << 8 & 0xff0000) | v << 24; return; }
        case 0xBC: case 0xBD: {  // bsf/bsr, and tzcnt/lzcnt under the F3 prefix
            Rm r = modrm(); uint32_t v = rd(r, n) & mask(n);
            unsigned bits = 8 * n, i = 0;
            if (rep == 0xF3) {  // CF = source is zero, ZF = result is zero; a zero source counts the full width
                unsigned count = bits;
                if (v) {
                    if (op == 0xBC) { while (!((v >> i) & 1)) ++i; count = i; }
                    else { i = bits - 1; while (!((v >> i) & 1)) --i; count = bits - 1 - i; }
                }
                setreg(modrm_reg, n, count); setf(CF, !v); setf(ZF, count == 0); return;
            }
            if (!v) { setf(ZF, 1); return; }  // the destination is left alone (undefined by Intel SDM; documented on AMD, observed on Intel)
            if (op == 0xBC) { while (!((v >> i) & 1)) ++i; } else { i = bits - 1; while (!((v >> i) & 1)) --i; }
            setreg(modrm_reg, n, i); setf(ZF, 0); return; }
        case 0xA3: { Rm r = modrm(); bt(r, modrm_reg, n, 0); return; }
        case 0xAB: { Rm r = modrm(); bt(r, modrm_reg, n, 1); return; }
        case 0xB3: { Rm r = modrm(); bt(r, modrm_reg, n, 2); return; }
        case 0xBB: { Rm r = modrm(); bt(r, modrm_reg, n, 3); return; }
        case 0xA4: case 0xA5: {  // shld r/m, r, imm8/cl
            Rm r = modrm(); unsigned cnt = op == 0xA4 ? fetch() : (reg[ECX] & 31); shld(r, modrm_reg, n, cnt, false); return; }
        case 0xAC: case 0xAD: {  // shrd r/m, r, imm8/cl
            Rm r = modrm(); unsigned cnt = op == 0xAC ? fetch() : (reg[ECX] & 31); shld(r, modrm_reg, n, cnt, true); return; }
        case 0xBA: {  // bt/bts/btr/btc r/m, imm8
            // The bit index is the encoded immediate, not a register: bt() reads
            // a register for the other form, so the immediate gets its own path.
            Rm r = modrm(); uint32_t bit = fetch();
            if (modrm_reg < 4) throw Fault(FaultKind::InvalidOpcode, start, 0, "0f ba /0-3 (undefined)");
            bt_imm(r, bit, n, modrm_reg & 3); return; }
        case 0xB0: case 0xB1: {  // cmpxchg r/m, r
            unsigned sz = (op & 1) ? n : 1; Rm r = modrm();
            uint32_t dst = rd(r, sz), src = getreg(modrm_reg, sz);
            uint32_t res = alu(5, getreg(0, sz), dst, sz);  // cmp dst with AL/AX/EAX
            if (f(ZF)) wr(r, sz, src); else setreg(0, sz, dst);
            (void)res; return; }
        case 0xC0: case 0xC1: {  // xadd r/m, r
            unsigned sz = (op & 1) ? n : 1; Rm r = modrm();
            uint32_t dst = rd(r, sz), src = getreg(modrm_reg, sz);
            uint32_t saved_flags = eflags, sum = alu(0, dst, src, sz);
            // Commit a memory store before updating the source register so a faulting write leaves the register
            // and flags intact for SEH/CoW retry. For register destinations, write sum last so `xadd eax, eax` doubles eax.
            if (r.isreg) { setreg(modrm_reg, sz, dst); wr(r, sz, sum); }
            else {
                try { wr(r, sz, sum); } catch (...) { eflags = saved_flags; throw; }
                setreg(modrm_reg, sz, dst);
            }
            return; }
        case 0xC7: {  // group 9: cmpxchg8b (and rdrand/rdseed under its prefixes)
            Rm r = modrm();
            if (modrm_reg == 1) {
                if (r.isreg) throw Fault(FaultKind::InvalidOpcode, start, 0, "cmpxchg8b with a register operand");
                uint64_t memv = mem.r64(r.ea + seg), cmp = uint64_t(reg[EDX]) << 32 | reg[EAX];
                if (memv == cmp) { setf(ZF, 1); mem.w64(r.ea + seg, uint64_t(reg[ECX]) << 32 | reg[EBX]); }
                else { setf(ZF, 0); reg[EDX] = uint32_t(memv >> 32); reg[EAX] = uint32_t(memv); }
                return;
            }
            unsupported("0f c7 /n"); }
        case 0xAE: {  // group 15: fences, fxsave/fxrstor, ldmxcsr/stmxcsr
            Rm r = modrm();
            switch (modrm_reg) {
            case 0: {  // fxsave: the real 512-byte layout (x87 env, state, xmm) games snapshot
                if (r.isreg) unsupported("fxsave reg");
                uint32_t ea = r.ea + seg;
                mem.w(ea, fpu.cw, 2); mem.w(ea + 2, fpu.status(), 2);
                uint8_t ftw = 0;  // abridged tag word: bit i = 1 if PHYSICAL slot i is non-empty
                for (int i = 0; i < 8; ++i) if (!fpu.empty[i]) ftw |= uint8_t(1u << i);
                mem.w8(ea + 4, ftw); mem.w8(ea + 5, 0);       // +5..7 reserved
                mem.w(ea + 6, 0, 2);                          // fop: no real 8087-style tracking
                mem.w(ea + 8, 0, 8);                          // fip: documented zeros
                mem.w(ea + 16, 0, 8);                         // fdp (with cs/ds halves): documented zeros
                mem.w(ea + 24, mxcsr, 4); mem.w(ea + 28, mxcsr_mask, 4);  // mxcsr + the host CPU's real mask (probed with a genuine fxsave; silicon-specific)
                for (int i = 0; i < 8; ++i) {  // ST(i) at 32 + 16*i: 10 bytes + 6 reserved.
                    // ST(i) is relative to TOP: physical slot (top+i)&7.
                    int ph = (fpu.top + i) & 7;
                    for (int k = 0; k < 10; ++k) mem.w8(ea + 32 + 16 * i + k, fpu.st[ph][k]);
                    mem.w(ea + 32 + 16 * i + 10, 0, 6);
                }
                for (int i = 0; i < 8; ++i) mem.w128(ea + 160 + 16 * i, xmm.r[i]);
                return; }
            case 1: {  // fxrstor
                if (r.isreg) unsupported("fxrstor reg");
                uint32_t ea = r.ea + seg;
                fpu.cw = mem.r(ea, 2);
                fpu.sw = mem.r(ea + 2, 2) & ~uint16_t(0x3800);  // bits 11-13 are TOP, restored below
                fpu.top = (mem.r(ea + 2, 2) >> 11) & 7;
                uint8_t ftw = mem.r8(ea + 4);  // abridged: bit i = physical slot i non-empty; 0 -> empty (tag 11)
                for (int i = 0; i < 8; ++i) {  // STi relative to TOP (see fxsave)
                    int ph = (fpu.top + i) & 7;
                    for (int k = 0; k < 10; ++k) fpu.st[ph][k] = mem.r8(ea + 32 + 16 * i + k);
                    fpu.empty[ph] = (ftw >> ph) & 1 ? false : true;
                }
                mxcsr = mem.r(ea + 24, 4);
                for (int i = 0; i < 8; ++i) mem.r128(ea + 160 + 16 * i, xmm.r[i]);
                return; }
            case 5: case 6: return;  // xsave/xrstor: same treatment as before (not implemented)
            case 2: mxcsr = rd(r, 4); return;        // ldmxcsr
            case 3: wr(r, 4, mxcsr); return;         // stmxcsr: a save/restore pair must round-trip
            case 7: return;                          // clflush
            default: unsupported("0f ae /n"); }
        }
        case 0x10: case 0x11: sse_move(op); return;
        case 0x28: case 0x29: sse_move(op); return;
        case 0x12: case 0x13: case 0x16: case 0x17: sse_move(op); return;
        case 0x14: case 0x15: {  // unpcklps/unpckhps: dest and src interleaved (dest first)
            Rm r = modrm(); uint32_t a[4], b[4]; sse_read(r, a); sse_reg(modrm_reg, b);
            bool hi = op == 0x15; uint32_t out[4];
            if (p66) { unsigned off = hi ? 2 : 0; out[0] = b[off]; out[1] = b[off + 1]; out[2] = a[off]; out[3] = a[off + 1]; }
            else for (int i = 0; i < 2; ++i) { out[i * 2] = b[i + (hi ? 2 : 0)]; out[i * 2 + 1] = a[i + (hi ? 2 : 0)]; }
            sse_write_reg(modrm_reg, out); return; }
        case 0x2B: { Rm r = modrm(); if (r.isreg) unsupported("movntps reg"); uint32_t v[4]; sse_reg(modrm_reg, v); mem.w128(r.ea + seg, v); return; }
        case 0x2E: case 0x2F: {  // ucomiss/comiss or ucomisd/comisd (same flags; NaNs unordered)
            Rm r = modrm(); bool un;
            if (p66) {
                double a = xmm.fd(modrm_reg), b = sse_f64(r); un = std::isnan(a) || std::isnan(b);
                eflags = (eflags & ~(ZF | PF | CF | OF | SF | AF)) | 2u;
                if (un) eflags |= ZF | PF | CF; else if (a < b) eflags |= CF; else if (a == b) eflags |= ZF;
            } else {
                float a = xf32(modrm_reg), b = sse_f32(r); un = std::isnan(a) || std::isnan(b);
                eflags = (eflags & ~(ZF | PF | CF | OF | SF | AF)) | 2u;
                if (un) eflags |= ZF | PF | CF; else if (a < b) eflags |= CF; else if (a == b) eflags |= ZF;
            }
            return; }
        case 0x2A: {  // cvtsi2ss/cvtsi2sd
            if (!p66 && !rep) {  // cvtpi2ps xmm, mm/m64: two int32 -> the low two floats, upper two untouched
                Rm r = modrm(); uint64_t q = mm_src(r); uint32_t old = sse_host_begin();
                float f0 = _mm_cvtss_f32(_mm_cvtsi32_ss(_mm_setzero_ps(), int32_t(uint32_t(q))));
                float f1 = _mm_cvtss_f32(_mm_cvtsi32_ss(_mm_setzero_ps(), int32_t(uint32_t(q >> 32))));
                sse_host_end(old); xmm.r[modrm_reg][0] = f32b(f0); xmm.r[modrm_reg][1] = f32b(f1); fpu.mmx_enter(); return;
            }
            Rm r = modrm(); int32_t iv = n == 2 ? int16_t(rd(r, 2)) : int32_t(rd(r, 4));
            uint32_t old = sse_host_begin();
            if (rep == 0xF3) {
                __m128 v = _mm_cvtsi32_ss(_mm_castsi128_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(xmm.r[modrm_reg]))), iv);
                _mm_storeu_si128(reinterpret_cast<__m128i*>(xmm.r[modrm_reg]), _mm_castps_si128(v));
            } else if (rep == 0xF2) {
                __m128d v = _mm_cvtsi32_sd(_mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(xmm.r[modrm_reg]))), iv);
                _mm_storeu_si128(reinterpret_cast<__m128i*>(xmm.r[modrm_reg]), _mm_castpd_si128(v));
            } else { sse_host_end(old); unsupported("cvtpi2ps (MMX)"); }
            sse_host_end(old); return; }
        case 0x2C: case 0x2D: {  // cvttss2si/cvtss2si and the sd forms
            if (!p66 && !rep) {  // cvttps2pi/cvtps2pi mm, xmm/m64: the low two floats -> two int32
                Rm r = modrm(); uint64_t q = sse_rd64(r); uint32_t old = sse_host_begin(); int32_t v[2];
                for (int i = 0; i < 2; ++i) {
                    __m128 f = _mm_castsi128_ps(_mm_cvtsi32_si128(int32_t(uint32_t(q >> (32 * i)))));
                    v[i] = op == 0x2C ? _mm_cvttss_si32(f) : _mm_cvtss_si32(f);
                }
                sse_host_end(old); fpu.mm_set(modrm_reg, uint64_t(uint32_t(v[0])) | uint64_t(uint32_t(v[1])) << 32); return;
            }
            Rm r = modrm(); bool trunc = op == 0x2C; uint32_t old = sse_host_begin();
            int32_t iv;
            if (rep == 0xF2) { __m128d d = _mm_castsi128_pd(_mm_cvtsi64_si128(int64_t(sse_rd64(r)))); iv = trunc ? _mm_cvttsd_si32(d) : _mm_cvtsd_si32(d); }
            else { __m128 f = _mm_castsi128_ps(_mm_cvtsi32_si128(int32_t(sse_rd32(r)))); iv = trunc ? _mm_cvttss_si32(f) : _mm_cvtss_si32(f); }
            sse_host_end(old);
            if (n == 2) setreg(modrm_reg, 2, uint32_t(uint16_t(iv)));
            else setreg(modrm_reg, 4, uint32_t(iv));
            return; }
        case 0x6E: {  // movd/movq xmm, r/m (66 prefix; F3 0F 7E is the movq load)
            if (!p66) {  // movd mm, r/m32: the upper 32 bits of the 64-bit register are zeroed
                if (rep) unsupported("movd (MMX) with a repeat prefix");
                Rm r = modrm(); fpu.mm_set(modrm_reg, rd(r, 4)); return;
            }
            // A load into an XMM register zeroes the rest of it (Intel: the
            // destination is the full 128 bits, not a partial write).
            Rm r = modrm();
            uint32_t v[4] = {rd(r, 4), 0, 0, 0};
            sse_write_reg(modrm_reg, v); return; }
        case 0x7E: {  // movd/movq r/m, xmm (66) or movq xmm, xmm/m64 (F3)
            Rm r = modrm();
            if (!p66 && !rep) {  // movd r/m32, mm
                uint32_t v = uint32_t(fpu.mm_get(modrm_reg));
                if (r.isreg) setreg(r.regno, 4, v); else mem.w32(r.ea + seg, v);
                fpu.mmx_enter(); return;
            }
            if (rep == 0xF3) { uint32_t v[4] = {0, 0, 0, 0}; uint64_t q = sse_rd64(r); v[0] = uint32_t(q); v[1] = uint32_t(q >> 32); sse_write_reg(modrm_reg, v); return; }
            // 66 0F 7E with a register operand is a GP destination (movd r32, xmm).
            if (r.isreg) { setreg(r.regno, 4, xmm.u32(modrm_reg)); return; }
            mem.w32(r.ea + seg, xmm.u32(modrm_reg)); return; }
        case 0xD6: {
            if (!p66 && rep == 0xF3) {  // movq2dq xmm, mm: the upper 64 bits of the xmm register are zeroed
                Rm r = modrm(); if (!r.isreg) unsupported("movq2dq memory operand");
                uint64_t q = fpu.mm_get(r.regno); uint32_t v[4] = {uint32_t(q), uint32_t(q >> 32), 0, 0};
                sse_write_reg(modrm_reg, v); fpu.mmx_enter(); return;
            }
            if (!p66 && rep == 0xF2) {  // movdq2q mm, xmm: the low 64 bits
                Rm r = modrm(); if (!r.isreg) unsupported("movdq2q memory operand");
                fpu.mm_set(modrm_reg, xmm.u64(r.regno)); return;
            }
            Rm r = modrm(); if (r.isreg) unsupported("movq2dq reg"); mem.w64(r.ea + seg, xmm.u64(modrm_reg)); return; }
        case 0x50: {  // movmskps/movmskpd: the source is the r/m XMM, the destination a GPR
            Rm r = modrm();
            if (!r.isreg) unsupported("movmskps memory operand");
            uint32_t m = 0; if (p66) for (int i = 0; i < 2; ++i) m |= (xmm.r[r.regno][i * 2 + 1] >> 31) << i;
            else for (int i = 0; i < 4; ++i) m |= (xmm.r[r.regno][i] >> 31) << i;
            setreg(modrm_reg, 4, m); return; }
        case 0x5A: case 0x5B: sse_convert(op); return;
        case 0x5C: case 0x5D: case 0x5E: case 0x5F: sse_arith(op); return;
        case 0xE6: sse_convert(op); return;
        case 0xC2: {  // cmpps/cmppd/cmpss/cmpsd, imm8 predicate
            Rm r = modrm(); uint8_t pred = fetch() & 7; uint32_t a[4], b[4] = {}, out[4];
            sse_reg(modrm_reg, a);
            if (rep == 0xF2) { uint64_t q = sse_rd64(r); memcpy(b, &q, 8); }
            else if (rep == 0xF3) b[0] = sse_rd32(r);
            else sse_read(r, b);
            if (p66 || rep == 0xF2) {
                int lanes = rep == 0xF2 ? 1 : 2;
                for (int i = 0; i < lanes; ++i) {
                    double x = bf64(uint64_t(a[i * 2 + 1]) << 32 | a[i * 2]);
                    double y = bf64(uint64_t(b[i * 2 + 1]) << 32 | b[i * 2]);
                    bool un = std::isnan(x) || std::isnan(y);
                    bool yes = pred == 0 ? !un && x == y : pred == 1 ? !un && x < y : pred == 2 ? !un && x <= y :
                               pred == 3 ? un : pred == 4 ? un || x != y : pred == 5 ? un || x >= y : pred == 6 ? un || x > y : !un;
                    uint64_t q = yes ? ~uint64_t(0) : 0; out[i * 2] = uint32_t(q); out[i * 2 + 1] = uint32_t(q >> 32);
                }
                if (rep == 0xF2) { out[2] = a[2]; out[3] = a[3]; }
            } else {
                int lanes = rep == 0xF3 ? 1 : 4;
                for (int i = 0; i < lanes; ++i) {
                    float x = bf32(a[i]), y = bf32(b[i]); bool un = std::isnan(x) || std::isnan(y);
                    bool yes = pred == 0 ? !un && x == y : pred == 1 ? !un && x < y : pred == 2 ? !un && x <= y :
                               pred == 3 ? un : pred == 4 ? un || x != y : pred == 5 ? un || x >= y : pred == 6 ? un || x > y : !un;
                    out[i] = yes ? 0xffffffffu : 0;
                }
                if (rep == 0xF3) { out[1] = a[1]; out[2] = a[2]; out[3] = a[3]; }
            }
            sse_write_reg(modrm_reg, out); return; }
        case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57: sse_arith(op); return;
        case 0x58: case 0x59: sse_arith(op); return;
        case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: case 0x66: case 0x67:
        case 0x68: case 0x69: case 0x6A: case 0x6B: case 0x6C: case 0x6D: case 0x6F: case 0x7F:
        case 0x74: case 0x75: case 0x76: case 0xD7: case 0xE7: case 0xEB: case 0xEF:
        case 0xD1: case 0xD2: case 0xD3: case 0xD4: case 0xD5: case 0xE1: case 0xE2:
        case 0xF1: case 0xF2: case 0xF3: case 0xF4: case 0xF5: case 0xF6:
        case 0xD8: case 0xD9: case 0xDA: case 0xDB: case 0xDC: case 0xDD: case 0xDE: case 0xDF: case 0xE0: case 0xE8: case 0xE9: case 0xEA:
        case 0xEC: case 0xED: case 0xEE:
        case 0xF8: case 0xF9: case 0xFA: case 0xFB: case 0xFC: case 0xFD: case 0xFE:
            if (!p66 && !rep) { mmx_int(op); return; }  // no prefix: the 64-bit MMX form, never the 128-bit one
            sse_int(op); return;
        case 0xE3: case 0xE4: case 0xE5:  // pavgw / pmulhuw / pmulhw: only the MMX forms are modeled
            if (!p66 && !rep) { mmx_int(op); return; }
            unsupported("0f e3/e4/e5 (SSE2 form)");
        case 0x77:  // emms
            if (p66 || rep) unsupported("0f 77 with a prefix");
            fpu.emms(); return;
        case 0x70: {  // pshufd (66) / pshuflw (F2) / pshufhw (F3), imm8 selects lanes
            if (!p66 && !rep) {  // pshufw mm, mm/m64, imm8
                Rm r = modrm(); uint8_t imm = fetch(); uint64_t q = mm_src(r), out = 0;
                for (int i = 0; i < 4; ++i) out |= ((q >> (16 * ((imm >> (2 * i)) & 3))) & 0xffff) << (16 * i);
                fpu.mm_set(modrm_reg, out); return;
            }
            Rm r = modrm(); uint8_t imm = fetch(); uint32_t a[4]; sse_read(r, a);
            uint32_t out[4];
            if (p66) { for (int i = 0; i < 4; ++i) out[i] = a[(imm >> (2 * i)) & 3]; }
            else if (rep == 0xF2 || rep == 0xF3) {  // shuffle four 16-bit lanes in one half
                uint16_t src[8], orig[8]; memcpy(orig, a, 16); memcpy(src, a, 16);
                unsigned base = rep == 0xF2 ? 0 : 4;
                for (int i = 0; i < 4; ++i) src[base + i] = orig[base + ((imm >> (2 * i)) & 3)];  // selects read the ORIGINAL lanes
                memcpy(out, src, 16);
            } else unsupported("0f 70 (MMX pshufw)");
            sse_write_reg(modrm_reg, out); return; }
        case 0x71: case 0x72: case 0x73: {  // packed shifts by imm8: /2 sr, /4 sar, /6 sl, 73 /3 psrldq /7 pslldq
            if (!p66) {  // psrl/psra/psll mm, imm8 (register only; no psrldq/pslldq form)
                if (rep) unsupported("0f 71/72/73 with a repeat prefix");
                Rm r = modrm(); unsigned sop = modrm_reg; uint8_t cnt = fetch();
                if (!r.isreg) unsupported("0f 71/72/73 memory destination");
                unsigned base = op == 0x71 ? 0xD1 : op == 0x72 ? 0xD2 : 0xD3;  // the srl form of this lane width
                if (!(sop == 2 || sop == 6 || (sop == 4 && op != 0x73))) unsupported("invalid opcode form (mmx shift /n)");
                uint8_t sel = sop == 2 ? uint8_t(base) : sop == 4 ? uint8_t(base + 0x10) : uint8_t(base + 0x20);  // D1-D3, E1-E2, F1-F3
                fpu.mm_set(r.regno, mmx_op(sel, fpu.mm_get(r.regno), cnt)); return;
            }
            // Here the reg field is the /n shift selector; the XMM operand is r/m
            // and must be a register (mod=11): the imm8 forms have no memory
            // destination (verified #UD on real hardware; the memory-count form
            // is 0F F1/F2/F3/D1-D3 with an xmm destination instead).
            Rm r = modrm(); unsigned sop = modrm_reg; uint8_t cnt = fetch();
            if (!r.isreg) unsupported("0f 71/72/73 memory destination");
            uint32_t a[4]; sse_read(r, a);
            sse_shift(op, sop, cnt, a);
            sse_write(r, a); return; }
        case 0x18: modrm(); return;  // prefetchnta/t0/t1/t2 + reserved /4../7: all no-op hints (verified on real hardware, /0-/7 execute as NOPs in both mem and mod11 forms)
        case 0x31: {  // rdtsc: a synthetic counter that only ever advances (games poll it for timing)
            uint64_t t = tsc += 1000;
            reg[EAX] = uint32_t(t); reg[EDX] = uint32_t(t >> 32); return; }
        case 0xA2: {  // cpuid: deterministic leaves; feature bits only for what we implement
            switch (reg[EAX]) {
            case 0: reg[EAX] = 1; reg[EBX] = 0x756e6547u; reg[EDX] = 0x49656e69u; reg[ECX] = 0x6c65746eu; return;  // "GenuineIntel"
            case 1: reg[EAX] = 0x000006b4u; reg[EBX] = 0; reg[ECX] = 0;
                    reg[EDX] = (1u << 0) | (1u << 4) | (1u << 15) | (1u << 19) | (1u << 23) | (1u << 24) | (1u << 25) | (1u << 26); return;
                    // fpu tsc cmov clflush mmx fxsr sse sse2
            default: reg[EAX] = reg[EBX] = reg[ECX] = reg[EDX] = 0; return; } }
        case 0xC4: {  // pinsrw xmm, r32/m16, imm8 (66 form): replaces one 16-bit lane
            if (!p66 && rep) unsupported("0f c4 with a repeat prefix");
            Rm r = modrm(); uint8_t imm = fetch();
            uint16_t lane = r.isreg ? uint16_t(reg[r.regno]) : uint16_t(mem.r(r.ea + seg, 2));
            if (!p66) {  // pinsrw mm, r32/m16, imm8
                unsigned sh = 16 * (imm & 3); uint64_t q = fpu.mm_get(modrm_reg);
                fpu.mm_set(modrm_reg, (q & ~(uint64_t(0xffff) << sh)) | uint64_t(lane) << sh); return;
            }
            uint16_t w[8]; memcpy(w, xmm.r[modrm_reg], 16); w[imm & 7] = lane; memcpy(xmm.r[modrm_reg], w, 16); return; }
        case 0xC5: {  // pextrw r32, xmm, imm8 (66 form): zero-extended lane, source must be a register
            if (!p66 && rep) unsupported("0f c5 with a repeat prefix");
            Rm r = modrm(); uint8_t imm = fetch();
            if (!r.isreg) throw Fault(FaultKind::InvalidOpcode, start, 0, "pextrw with a memory source");
            if (!p66) {  // pextrw r32, mm, imm8
                setreg(modrm_reg, 4, uint32_t((fpu.mm_get(r.regno) >> (16 * (imm & 3))) & 0xffff)); fpu.mmx_enter(); return;
            }
            uint16_t w[8]; memcpy(w, xmm.r[r.regno], 16); setreg(modrm_reg, 4, w[imm & 7]); return; }
        case 0xC3: {  // movnti: 0F C3 r/m32 — a dword store in 32-bit mode; the
                      // m64 form needs REX.W (unreachable here). The 66 prefix has
                      // no MOVNTI form: #UD (verified on real hardware).
            if (p66) unsupported("66 0f c3 (no 66 movnti form)");
            Rm r = modrm(); if (r.isreg) unsupported("movnti reg");
            mem.w32(r.ea + seg, getreg(modrm_reg, 4)); return; }
        case 0xC6: {  // shufps (no prefix) / shufpd (66)
            Rm r = modrm(); uint8_t imm = fetch(); uint32_t a[4], b[4]; sse_reg(modrm_reg, a); sse_read(r, b);
            uint32_t out[4];
            if (p66) { out[0] = a[(imm & 1) * 2]; out[1] = a[(imm & 1) * 2 + 1];
                       out[2] = b[((imm >> 1) & 1) * 2]; out[3] = b[((imm >> 1) & 1) * 2 + 1]; }
            else { out[0] = a[imm & 3]; out[1] = a[(imm >> 2) & 3]; out[2] = b[(imm >> 4) & 3]; out[3] = b[(imm >> 6) & 3]; }
            sse_write_reg(modrm_reg, out); return; }
        default: unsupported("0f opcode");
        }
    }
    // bt/bts/btr/btc r/m, r|imm. `action`: 0 test, 1 set, 2 reset, 3 complement.
    void bt(const Rm& r, unsigned regno, unsigned n, unsigned action) {
        uint32_t index = getreg(regno, n);
        Rm target = r;
        if (!r.isreg) {
            int32_t signed_index = n == 2 ? int16_t(index) : int32_t(index);
            int32_t words = signed_index / int32_t(8 * n);
            if (signed_index < 0 && signed_index % int32_t(8 * n)) --words;
            target.ea += uint32_t(words * int32_t(n));
        }
        bt_bit(target, index & (8 * n - 1), n, action);
    }
    // bt/bts/btr/btc r/m, imm8: the bit index is the immediate itself.
    void bt_imm(const Rm& r, uint32_t bit, unsigned n, unsigned action) {
        bt_bit(r, bit & (8 * n - 1), n, action);
    }
    void bt_bit(const Rm& r, uint32_t bit, unsigned n, unsigned action) {
        uint32_t v = rd(r, n);
        setf(CF, (v >> bit) & 1);
        if (!action) return;
        if (action == 1) v |= 1u << bit; else if (action == 2) v &= ~(1u << bit); else v ^= 1u << bit;
        wr(r, n, v);
    }
    void shld(const Rm& r, unsigned regno, unsigned n, unsigned cnt, bool right) {
        cnt &= 31;
        if (!cnt) return;
        unsigned bits = 8 * n; uint32_t m = mask(n);
        uint64_t dst = rd(r, n) & m, src = getreg(regno, n) & m;
        uint32_t out;
        if (right) {
            // 16-bit counts 17..31 are architecturally undefined; tests skip them.
            if (cnt > bits) { out = 0; setf(CF, 0); }
            else { uint64_t v = (dst >> cnt) | (src << (bits - cnt)); out = uint32_t(v) & m; setf(CF, (dst >> (cnt - 1)) & 1); }
        } else {
            // 16-bit counts 17..31 are architecturally undefined; tests skip them.
            if (cnt > bits) { out = 0; setf(CF, 0); }
            else { uint64_t v = (dst << cnt) | (src >> (bits - cnt)); out = uint32_t(v) & m; setf(CF, (dst >> (bits - cnt)) & 1); }
        }
        szp(out, n); setf(AF, 0);
        setf(OF, ((out ^ uint32_t(dst)) >> (bits - 1)) & 1);  // a sign change (defined for count 1)
        wr(r, n, out);
    }
    // ---- MMX (0F xx with no 66/F2/F3 prefix) ----
    // MM0..MM7 alias the low 64 bits of the physical x87 registers (Fpu::mm_get/mm_set). The 64-bit
    // operations run on the low half of an XMM temporary, which gives the same per-lane result.
    uint64_t mm_src(const Rm& r) const { return r.isreg ? fpu.mm_get(r.regno) : mem.r64(r.ea + seg); }
    // dst op src for the lane-wise integer group; `a` is the destination, `b` the source or shift count.
    uint64_t mmx_op(uint8_t op, uint64_t a, uint64_t b) {
        const __m128i x = _mm_cvtsi64_si128(int64_t(a)), y = _mm_cvtsi64_si128(int64_t(b));
        const __m128i xy = _mm_unpacklo_epi64(x, y);  // pack*: dst lanes then src lanes in the low 64 bits of the result
        __m128i z;
        switch (op) {
        case 0x60: z = _mm_unpacklo_epi8(x, y); break;
        case 0x61: z = _mm_unpacklo_epi16(x, y); break;
        case 0x62: z = _mm_unpacklo_epi32(x, y); break;
        case 0x68: z = _mm_srli_si128(_mm_unpacklo_epi8(x, y), 8); break;   // the high halves interleave into bytes 8..15
        case 0x69: z = _mm_srli_si128(_mm_unpacklo_epi16(x, y), 8); break;
        case 0x6A: z = _mm_srli_si128(_mm_unpacklo_epi32(x, y), 8); break;
        case 0x63: z = _mm_packs_epi16(xy, xy); break;
        case 0x67: z = _mm_packus_epi16(xy, xy); break;
        case 0x6B: z = _mm_packs_epi32(xy, xy); break;
        case 0x64: z = _mm_cmpgt_epi8(x, y); break;
        case 0x65: z = _mm_cmpgt_epi16(x, y); break;
        case 0x66: z = _mm_cmpgt_epi32(x, y); break;
        case 0x74: z = _mm_cmpeq_epi8(x, y); break;
        case 0x75: z = _mm_cmpeq_epi16(x, y); break;
        case 0x76: z = _mm_cmpeq_epi32(x, y); break;
        case 0xDB: z = _mm_and_si128(x, y); break;
        case 0xDF: z = _mm_andnot_si128(x, y); break;
        case 0xEB: z = _mm_or_si128(x, y); break;
        case 0xEF: z = _mm_xor_si128(x, y); break;
        case 0xFC: z = _mm_add_epi8(x, y); break;
        case 0xFD: z = _mm_add_epi16(x, y); break;
        case 0xFE: z = _mm_add_epi32(x, y); break;
        case 0xD4: z = _mm_add_epi64(x, y); break;
        case 0xF8: z = _mm_sub_epi8(x, y); break;
        case 0xF9: z = _mm_sub_epi16(x, y); break;
        case 0xFA: z = _mm_sub_epi32(x, y); break;
        case 0xFB: z = _mm_sub_epi64(x, y); break;
        case 0xDC: z = _mm_adds_epu8(x, y); break;
        case 0xDD: z = _mm_adds_epu16(x, y); break;
        case 0xD8: z = _mm_subs_epu8(x, y); break;
        case 0xD9: z = _mm_subs_epu16(x, y); break;
        case 0xEC: z = _mm_adds_epi8(x, y); break;
        case 0xED: z = _mm_adds_epi16(x, y); break;
        case 0xE8: z = _mm_subs_epi8(x, y); break;
        case 0xE9: z = _mm_subs_epi16(x, y); break;
        case 0xDA: z = _mm_min_epu8(x, y); break;
        case 0xDE: z = _mm_max_epu8(x, y); break;
        case 0xEA: z = _mm_min_epi16(x, y); break;
        case 0xEE: z = _mm_max_epi16(x, y); break;
        case 0xE0: z = _mm_avg_epu8(x, y); break;
        case 0xE3: z = _mm_avg_epu16(x, y); break;
        case 0xD5: z = _mm_mullo_epi16(x, y); break;
        case 0xE5: z = _mm_mulhi_epi16(x, y); break;
        case 0xE4: z = _mm_mulhi_epu16(x, y); break;
        case 0xF4: z = _mm_mul_epu32(x, y); break;
        case 0xF5: z = _mm_madd_epi16(x, y); break;
        case 0xF6: z = _mm_sad_epu8(x, y); break;
        case 0xD1: z = _mm_srl_epi16(x, y); break;   // shifts: y's low 64 bits are the count, as for MMX
        case 0xD2: z = _mm_srl_epi32(x, y); break;
        case 0xD3: z = _mm_srl_epi64(x, y); break;
        case 0xE1: z = _mm_sra_epi16(x, y); break;
        case 0xE2: z = _mm_sra_epi32(x, y); break;
        case 0xF1: z = _mm_sll_epi16(x, y); break;
        case 0xF2: z = _mm_sll_epi32(x, y); break;
        case 0xF3: z = _mm_sll_epi64(x, y); break;
        default: unsupported("0f opcode (no MMX form)");
        }
        return uint64_t(_mm_cvtsi128_si64(z));
    }
    void mmx_int(uint8_t op) {
        Rm r = modrm();
        if (op == 0x7F || op == 0xE7) {  // movq mm/m64, mm; movntq m64, mm (memory only)
            uint64_t v = fpu.mm_get(modrm_reg);
            if (r.isreg) { if (op == 0xE7) unsupported("movntq reg"); fpu.mm_set(r.regno, v); }
            else { mem.w64(r.ea + seg, v); fpu.mmx_enter(); }
            return;
        }
        if (op == 0xD7) {  // pmovmskb r32, mm: the byte sign bits, register source only
            if (!r.isreg) unsupported("pmovmskb memory operand");
            uint64_t q = fpu.mm_get(r.regno); uint32_t m = 0;
            for (int i = 0; i < 8; ++i) m |= uint32_t((q >> (8 * i + 7)) & 1) << i;
            setreg(modrm_reg, 4, m); fpu.mmx_enter(); return;
        }
        uint64_t b = mm_src(r);
        if (op == 0x6F) { fpu.mm_set(modrm_reg, b); return; }  // movq mm, mm/m64
        fpu.mm_set(modrm_reg, mmx_op(op, fpu.mm_get(modrm_reg), b));
    }
    // ---- SSE/SSE2 ----
    // Encoding conventions (what MSVC and mingw emit): no prefix = packed
    // single, 66 = packed double / integer, F3 = scalar single, F2 = scalar
    // double. SSE is exact on every host because the register bytes are the
    // value; MXCSR is kept but no floating-point exception is ever raised.
    void sse_reg(int i, uint32_t out[4]) const { for (int k = 0; k < 4; ++k) out[k] = xmm.r[i][k]; }
    void sse_write_reg(int i, const uint32_t v[4]) { for (int k = 0; k < 4; ++k) xmm.r[i][k] = v[k]; }
    void sse_read(const Rm& r, uint32_t out[4]) const { if (r.isreg) { for (int k = 0; k < 4; ++k) out[k] = xmm.r[r.regno][k]; } else mem.r128(r.ea + seg, out); }
    void sse_write(const Rm& r, const uint32_t v[4]) { if (r.isreg) { for (int k = 0; k < 4; ++k) xmm.r[r.regno][k] = v[k]; } else mem.w128(r.ea + seg, v); }
    uint32_t sse_rd32(const Rm& r, int off = 0) const { return r.isreg ? xmm.r[r.regno][off / 4] : mem.r32(r.ea + seg + off); }
    uint64_t sse_rd64(const Rm& r, int off = 0) const {
        if (r.isreg) { uint64_t q; memcpy(&q, reinterpret_cast<const uint8_t*>(xmm.r[r.regno]) + off, 8); return q; }
        return mem.r64(r.ea + seg + off);
    }
    float sse_f32(const Rm& r, int off = 0) const { uint32_t v = sse_rd32(r, off); float f; memcpy(&f, &v, 4); return f; }
    double sse_f64(const Rm& r, int off = 0) const { uint64_t v = sse_rd64(r, off); double d; memcpy(&d, &v, 8); return d; }
    float xf32(int i) const { return xmm.fs(i); }
    static uint32_t f32b(float f) { uint32_t v; memcpy(&v, &f, 4); return v; }
    static float bf32(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }
    static uint64_t f64b(double d) { uint64_t v; memcpy(&v, &d, 8); return v; }
    uint32_t sse_host_begin() const {
        uint32_t old = _mm_getcsr();
        _mm_setcsr((mxcsr & 0xe07fu) | 0x1f80u);  // guest controls/status, but mask host traps
        return old;
    }
    void sse_host_end(uint32_t old) {
        mxcsr = (mxcsr & ~0x3fu) | (_mm_getcsr() & 0x3fu);
        _mm_setcsr(old);
    }
    static double bf64(uint64_t v) { double d; memcpy(&d, &v, 8); return d; }
    void sse_move(uint8_t op) {
        Rm r = modrm();
        bool ss = rep == 0xF3, sd = rep == 0xF2;
        if (op == 0x10 || op == 0x11) {  // movss/movsd/movups/movupd
            if (op == 0x11) {
                uint32_t v[4]; sse_reg(modrm_reg, v);
                if ((ss || sd) && r.isreg) {
                    uint32_t keep[4]; sse_reg(r.regno, keep);
                    keep[0] = v[0]; if (sd) keep[1] = v[1];
                    sse_write_reg(r.regno, keep);
                } else if (ss) mem.w32(r.ea + seg, v[0]);
                else if (sd) mem.w64(r.ea + seg, uint64_t(v[1]) << 32 | v[0]);
                else sse_write(r, v);
            } else if (ss || sd) {
                uint32_t keep[4] = {}; if (r.isreg) sse_reg(modrm_reg, keep);
                if (ss) keep[0] = sse_rd32(r);
                else { uint64_t q = sse_rd64(r); keep[0] = uint32_t(q); keep[1] = uint32_t(q >> 32); }
                sse_write_reg(modrm_reg, keep);
            } else { uint32_t v[4]; sse_read(r, v); sse_write_reg(modrm_reg, v); }
            return;
        }
        if (op == 0x28 || op == 0x29) {  // movaps/movapd (the guest arena is page aligned)
            uint32_t v[4];
            if (op == 0x29) { sse_reg(modrm_reg, v); sse_write(r, v); } else { sse_read(r, v); sse_write_reg(modrm_reg, v); }
            return;
        }
        if (op == 0x12 || op == 0x16) {  // movlps/movhps/movlpd/movhpd load, movhlps/movlhps
            uint32_t keep[4]; sse_reg(modrm_reg, keep);
            if (r.isreg) {
                uint32_t src[4]; sse_reg(r.regno, src);
                if (op == 0x12) { keep[0] = src[2]; keep[1] = src[3]; } else { keep[2] = src[0]; keep[3] = src[1]; }
            } else {
                uint64_t q = mem.r64(r.ea + seg);
                if (op == 0x12) { keep[0] = uint32_t(q); keep[1] = uint32_t(q >> 32); }
                else { keep[2] = uint32_t(q); keep[3] = uint32_t(q >> 32); }
            }
            sse_write_reg(modrm_reg, keep); return;
        }
        if (op == 0x13 || op == 0x17) {  // movlps/movhps store
            if (r.isreg) unsupported("movhps reg");
            uint32_t v[4]; sse_reg(modrm_reg, v);
            uint32_t lo = op == 0x13 ? v[0] : v[2], hi = op == 0x13 ? v[1] : v[3];
            mem.w64(r.ea + seg, uint64_t(hi) << 32 | lo); return;
        }
    }
    // Integer SIMD group (all 66-prefixed in MSVC code).
    // Packed shift shared by the imm8 (0F 71/72/73 /n) and register (D1-D3,
    // E1-E3, F1-F3) forms. `sop` is the /n from the ModRM byte; for the
    // register forms it comes from the opcode's low three bits.
    //   71: word lanes   72: dword lanes   73: qword lanes (and byte shifts)
    //   /2 = right logical, /4 = right arithmetic (words/dwords), /6 = left,
    //   73 /3 = pslldq, 73 /7 = psrldq (whole-register byte shifts).
    void sse_shift(uint8_t op, unsigned sop, uint64_t cnt, uint32_t a[4]) {
        uint8_t* ab = reinterpret_cast<uint8_t*>(a);
        // Selector check first, before the count clamp: the imm8 group defines
        // only /2 (right), /4 (arithmetic) and /6 (left) for 71/72, and /2
        // psrlq, /3 psrldq, /6 psllq, /7 pslldq for 73 — psra has no 73 form.
        // Any other /n is #UD even when the count saturates.
        bool sel = op == 0x71 || op == 0x72 ? (sop == 2 || sop == 4 || sop == 6)
                                             : (sop == 2 || sop == 3 || sop == 6 || sop == 7);
        if (!sel) unsupported("invalid opcode form (sse shift /n)");
        if (op == 0x73 && (sop == 3 || sop == 7)) {  // pslldq/psrldq: shift the whole 128 bits by bytes
            unsigned k = cnt >= 16 ? 16 : cnt;
            uint8_t tmp[16];
            memcpy(tmp, ab, 16);
            std::memset(ab, 0, 16);
            if (sop == 7) memcpy(ab + k, tmp, 16 - k); else memcpy(ab, tmp + k, 16 - k);  // /7 pslldq (left), /3 psrldq (right)
            return;
        }
        unsigned gran = op == 0x71 ? 2 : op == 0x72 ? 4 : 8;
        unsigned maxcnt = gran == 2 ? 16 : gran == 4 ? 32 : 64;
        if (cnt >= maxcnt) {  // counts >= lane width: zero, or per-lane sign fill for the arithmetic shifts
            if (sop == 4 && gran == 2) { for (unsigned i = 0; i < 8; ++i) { uint16_t fill = (ab[2 * i + 1] & 0x80) ? 0xffffu : 0; memcpy(ab + 2 * i, &fill, 2); } }
            else if (sop == 4 && gran == 4) { for (int i = 0; i < 4; ++i) a[i] = (ab[4 * i + 3] & 0x80) ? 0xffffffffu : 0; }
            else std::memset(ab, 0, 16);
            return;
        }
        unsigned lanes = 16 / gran;
        for (unsigned i = 0; i < lanes; ++i) {
            if (sop == 6) {  // left
                if (gran == 8) { uint64_t v; memcpy(&v, ab + 8 * i, 8); v <<= cnt; memcpy(ab + 8 * i, &v, 8); }
                else if (gran == 4) a[i] <<= cnt;
                else { uint16_t v; memcpy(&v, ab + 2 * i, 2); v = uint16_t(v << cnt); memcpy(ab + 2 * i, &v, 2); }
            } else if (sop == 4 && gran == 2) {  // psraw
                int16_t v; memcpy(&v, ab + 2 * i, 2); v = int16_t(v >> cnt); memcpy(ab + 2 * i, &v, 2);
            } else if (sop == 4 && gran == 4) {  // psrad
                int32_t v; memcpy(&v, ab + 4 * i, 4); v >>= cnt; memcpy(ab + 4 * i, &v, 4);
            } else if (sop == 2) {  // right logical
                if (gran == 8) { uint64_t v; memcpy(&v, ab + 8 * i, 8); v >>= cnt; memcpy(ab + 8 * i, &v, 8); }
                else if (gran == 4) a[i] >>= cnt;
                else { uint16_t v; memcpy(&v, ab + 2 * i, 2); v = uint16_t(v >> cnt); memcpy(ab + 2 * i, &v, 2); }
            } else unsupported("sse shift /n unreachable");  // selectors validated at the top
        }
    }
    // Arithmetic and compare group (0F 51-5F). `op` is the second opcode byte.
    void sse_arith(uint8_t op) {
        Rm r = modrm();
        bool ss = rep == 0xF3, sd = rep == 0xF2, pd = p66;
        uint32_t a[4], b[4];
        switch (op) {
        case 0x51: {  // sqrt: the r/m operand is the source; the destination keeps its upper lanes
            sse_reg(modrm_reg, a);
            if (ss) a[0] = f32b(std::sqrt(sse_f32(r)));
            else if (sd) { double x = std::sqrt(sse_f64(r)); uint64_t q = f64b(x); a[0] = uint32_t(q); a[1] = uint32_t(q >> 32); }
            else if (pd) { uint32_t b[4]; sse_read(r, b); uint32_t old = sse_host_begin();
                __m128d x = _mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(b)));
                _mm_storeu_si128(reinterpret_cast<__m128i*>(a), _mm_castpd_si128(_mm_sqrt_pd(x))); sse_host_end(old); }
            else { for (int i = 0; i < 4; ++i) a[i] = f32b(std::sqrt(sse_f32(r, i * 4))); }
            sse_write_reg(modrm_reg, a); return; }
        case 0x52: case 0x53: {  // rsqrtps/rcpps, and the F3 scalar rsqrtss/rcpss
            sse_reg(modrm_reg, a);
            // The scalar forms read one float and leave lanes 1-3 alone; a
            // memory source is only 4 bytes, so reading four would fault.
            int lanes = ss ? 1 : 4;
            for (int i = 0; i < lanes; ++i) { float x = sse_f32(r, i * 4); a[i] = f32b(op == 0x52 ? 1.0f / std::sqrt(x) : 1.0f / x); }
            sse_write_reg(modrm_reg, a); return; }
        case 0x54: case 0x55: case 0x56: case 0x57: {  // and/andn/or/xor
            sse_reg(modrm_reg, a); sse_read(r, b);
            for (int i = 0; i < 4; ++i) a[i] = op == 0x54 ? (a[i] & b[i]) : op == 0x55 ? (~a[i] & b[i]) : op == 0x56 ? (a[i] | b[i]) : (a[i] ^ b[i]);
            sse_write_reg(modrm_reg, a); return; }
        case 0x5A: {  // cvtps2pd / cvtpd2ps / cvtss2sd / cvtsd2ss
            sse_reg(modrm_reg, a);
            if (sd) { float f = float(sse_f64(r)); a[0] = f32b(f); }
            else if (ss) { double d = double(sse_f32(r)); uint64_t q = f64b(d); a[0] = uint32_t(q); a[1] = uint32_t(q >> 32); }
            else if (pd) { a[0] = f32b(float(sse_f64(r, 0))); a[1] = f32b(float(sse_f64(r, 8))); }
            else { double d0 = double(sse_f32(r, 0)), d1 = double(sse_f32(r, 4)); uint64_t q0 = f64b(d0), q1 = f64b(d1);
                   a[0] = uint32_t(q0); a[1] = uint32_t(q0 >> 32); a[2] = uint32_t(q1); a[3] = uint32_t(q1 >> 32); }
            sse_write_reg(modrm_reg, a); return; }
        case 0x5B: {  // cvtdq2ps / cvtps2dq / cvttps2dq
            sse_read(r, b);
            if (ss) { for (int i = 0; i < 4; ++i) a[i] = uint32_t(int32_t(std::trunc(bf32(b[i])))); }
            else if (pd) { for (int i = 0; i < 4; ++i) a[i] = uint32_t(int32_t(std::nearbyint(bf32(b[i])))); }
            else { for (int i = 0; i < 4; ++i) a[i] = f32b(float(int32_t(b[i]))); }
            sse_write_reg(modrm_reg, a); return; }
        case 0x58: case 0x59: case 0x5C: case 0x5D: case 0x5E: case 0x5F: {  // add/mul/sub/min/div/max
            sse_reg(modrm_reg, a); sse_read(r, b);
            if (ss) a[0] = f32b(fold(op, bf32(a[0]), bf32(b[0])));
            else if (sd) { double x = fold(op, bf64(uint64_t(a[1]) << 32 | a[0]), bf64(uint64_t(b[1]) << 32 | b[0])); uint64_t q = f64b(x); a[0] = uint32_t(q); a[1] = uint32_t(q >> 32); }
            else if (pd) { uint32_t old = sse_host_begin();
                __m128d x = _mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a)));
                __m128d y = _mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(b)));
                __m128d z = op == 0x58 ? _mm_add_pd(x, y) : op == 0x5C ? _mm_sub_pd(x, y) :
                            op == 0x59 ? _mm_mul_pd(x, y) : op == 0x5E ? _mm_div_pd(x, y) :
                            op == 0x5D ? _mm_min_pd(x, y) : _mm_max_pd(x, y);
                _mm_storeu_si128(reinterpret_cast<__m128i*>(a), _mm_castpd_si128(z)); sse_host_end(old); }
            else { for (int i = 0; i < 4; ++i) a[i] = f32b(fold(op, bf32(a[i]), bf32(b[i]))); }
            sse_write_reg(modrm_reg, a); return; }
        default: unsupported("sse arith");
        }
    }
    void sse_convert(uint8_t op) {
        if ((op == 0xE6 && !((p66 && !rep) || (!p66 && (rep == 0xF2 || rep == 0xF3)))) ||
            (op == 0x5B && rep == 0xF2)) unsupported("invalid sse conversion prefix");
        Rm r = modrm(); uint32_t src[4] = {}, out[4] = {};
        uint32_t old = sse_host_begin();
        if (op == 0x5A) {
            sse_reg(modrm_reg, out);
            if (rep == 0xF2) {  // cvtsd2ss, preserve destination bits 127:32
                uint64_t q = sse_rd64(r); memcpy(src, &q, 8);
                __m128d d = _mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src)));
                __m128 f = _mm_cvtsd_ss(_mm_castsi128_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(out))), d);
                _mm_storeu_si128(reinterpret_cast<__m128i*>(out), _mm_castps_si128(f));
            } else if (rep == 0xF3) {  // cvtss2sd, preserve destination bits 127:64
                src[0] = sse_rd32(r);
                __m128 f = _mm_castsi128_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src)));
                __m128d d = _mm_cvtss_sd(_mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(out))), f);
                _mm_storeu_si128(reinterpret_cast<__m128i*>(out), _mm_castpd_si128(d));
            } else if (p66) {  // cvtpd2ps: upper 64 result bits are zero
                uint64_t lo = sse_rd64(r), hi = sse_rd64(r, 8);
                memcpy(src, &lo, 8); memcpy(src + 2, &hi, 8);
                __m128d d = _mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src)));
                _mm_storeu_si128(reinterpret_cast<__m128i*>(out), _mm_castps_si128(_mm_cvtpd_ps(d)));
            } else {  // cvtps2pd reads only the low two source floats
                src[0] = sse_rd32(r); src[1] = sse_rd32(r, 4);
                __m128 f = _mm_castsi128_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src)));
                _mm_storeu_si128(reinterpret_cast<__m128i*>(out), _mm_castpd_si128(_mm_cvtps_pd(f)));
            }
        } else if (op == 0x5B) {
            sse_read(r, src);
            __m128i i = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src));
            if (rep == 0xF3) _mm_storeu_si128(reinterpret_cast<__m128i*>(out), _mm_cvttps_epi32(_mm_castsi128_ps(i)));
            else if (p66) _mm_storeu_si128(reinterpret_cast<__m128i*>(out), _mm_cvtps_epi32(_mm_castsi128_ps(i)));
            else _mm_storeu_si128(reinterpret_cast<__m128i*>(out), _mm_castps_si128(_mm_cvtepi32_ps(i)));
        } else if (op == 0xE6 && rep == 0xF3) {  // cvtdq2pd reads two packed int32 values
            uint64_t q = sse_rd64(r); memcpy(src, &q, 8);
            __m128i i = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out), _mm_castpd_si128(_mm_cvtepi32_pd(i)));
        } else {  // cvtpd2dq (F2) / cvttpd2dq (66)
            sse_read(r, src); __m128d d = _mm_castsi128_pd(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src)));
            __m128i q = rep == 0xF2 ? _mm_cvtpd_epi32(d) : _mm_cvttpd_epi32(d);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out), q);
        }
        sse_host_end(old);
        sse_write_reg(modrm_reg, out);
    }
    static double fold(uint8_t op, double x, double y) {
        switch (op) {
        case 0x58: return x + y;
        case 0x59: return x * y;
        case 0x5C: return x - y;
        case 0x5E: return x / y;
        case 0x5D: return std::isnan(x) || std::isnan(y) ? std::nan("") : x < y ? x : y;
        default: return std::isnan(x) || std::isnan(y) ? std::nan("") : x > y ? x : y;
        }
    }
    // Integer SIMD group (all 66-prefixed in MSVC code).
    void sse_int(uint8_t op) {
        Rm r = modrm();
        uint32_t a[4], b[4];
        switch (op) {
        case 0x60: case 0x61: case 0x62: case 0x6C: {  // punpcklbw/wd/dq/qdq
            unsigned gran = op == 0x60 ? 1 : op == 0x61 ? 2 : op == 0x62 ? 4 : 8;
            sse_reg(modrm_reg, a); sse_read(r, b);
            uint32_t out[4] = {}; uint8_t* o = reinterpret_cast<uint8_t*>(out);
            const uint8_t* ab = reinterpret_cast<const uint8_t*>(a); const uint8_t* bb = reinterpret_cast<const uint8_t*>(b);
            for (unsigned i = 0; i < 8 / gran; ++i) { memcpy(o + i * 2 * gran, ab + i * gran, gran); memcpy(o + i * 2 * gran + gran, bb + i * gran, gran); }
            sse_write_reg(modrm_reg, out); return; }
        case 0x68: case 0x69: case 0x6A: case 0x6D: {  // punpckhbw/wd/dq/qdq
            unsigned gran = op == 0x68 ? 1 : op == 0x69 ? 2 : op == 0x6A ? 4 : 8;
            sse_reg(modrm_reg, a); sse_read(r, b);
            uint32_t out[4] = {}; uint8_t* o = reinterpret_cast<uint8_t*>(out);
            const uint8_t* ab = reinterpret_cast<const uint8_t*>(a) + 8; const uint8_t* bb = reinterpret_cast<const uint8_t*>(b) + 8;
            for (unsigned i = 0; i < 8 / gran; ++i) { memcpy(o + i * 2 * gran, ab + i * gran, gran); memcpy(o + i * 2 * gran + gran, bb + i * gran, gran); }
            sse_write_reg(modrm_reg, out); return; }
        case 0x63: case 0x67: case 0x6B: {  // packsswb / packuswb / packssdw
            sse_reg(modrm_reg, a); sse_read(r, b);
            uint32_t out[4] = {}; uint8_t* o = reinterpret_cast<uint8_t*>(out);
            if (op == 0x63) {
                for (int i = 0; i < 8; ++i) { int v = int16_t(uint16_t(a[i / 2] >> (16 * (i % 2)))); o[i] = uint8_t(v < -128 ? -128 : v > 127 ? 127 : v); }
                for (int i = 0; i < 8; ++i) { int v = int16_t(uint16_t(b[i / 2] >> (16 * (i % 2)))); o[8 + i] = uint8_t(v < -128 ? -128 : v > 127 ? 127 : v); }
            } else if (op == 0x67) {  // packuswb: signed 16-bit in, unsigned 8-bit saturate
                for (int i = 0; i < 8; ++i) { int v = int16_t(uint16_t(a[i / 2] >> (16 * (i % 2)))); o[i] = uint8_t(v < 0 ? 0 : v > 255 ? 255 : v); }
                for (int i = 0; i < 8; ++i) { int v = int16_t(uint16_t(b[i / 2] >> (16 * (i % 2)))); o[8 + i] = uint8_t(v < 0 ? 0 : v > 255 ? 255 : v); }
            } else {
                for (int i = 0; i < 4; ++i) { int v = int32_t(a[i]); int16_t s = int16_t(v < -32768 ? -32768 : v > 32767 ? 32767 : v); memcpy(o + 2 * i, &s, 2); }
                for (int i = 0; i < 4; ++i) { int v = int32_t(b[i]); int16_t s = int16_t(v < -32768 ? -32768 : v > 32767 ? 32767 : v); memcpy(o + 8 + 2 * i, &s, 2); }
            }
            sse_write_reg(modrm_reg, out); return; }
        case 0x64: case 0x65: case 0x66: {  // pcmpgtb/w/d
            unsigned gran = op == 0x64 ? 1 : op == 0x65 ? 2 : 4;
            sse_reg(modrm_reg, a); sse_read(r, b);
            uint32_t out[4] = {}; uint8_t* o = reinterpret_cast<uint8_t*>(out);
            const uint8_t* ab = reinterpret_cast<const uint8_t*>(a); const uint8_t* bb = reinterpret_cast<const uint8_t*>(b);
            for (unsigned i = 0; i < 16 / gran; ++i) {
                bool gt;
                if (gran == 1) gt = int8_t(ab[i]) > int8_t(bb[i]);
                else if (gran == 2) { int16_t x, y; memcpy(&x, ab + 2 * i, 2); memcpy(&y, bb + 2 * i, 2); gt = x > y; }
                else { int32_t x, y; memcpy(&x, ab + 4 * i, 4); memcpy(&y, bb + 4 * i, 4); gt = x > y; }
                memset(o + i * gran, gt ? 0xff : 0, gran);
            }
            sse_write_reg(modrm_reg, out); return; }
        case 0x6F: {  // movdqa/movdqu load
            uint32_t v[4]; sse_read(r, v); sse_write_reg(modrm_reg, v); return; }
        case 0x7F: {  // movdqa/movdqu store
            uint32_t v[4]; sse_reg(modrm_reg, v); sse_write(r, v); return; }
        case 0x74: case 0x75: case 0x76: {  // pcmpeqb/w/d
            unsigned gran = op == 0x74 ? 1 : op == 0x75 ? 2 : 4;
            sse_reg(modrm_reg, a); sse_read(r, b);
            uint32_t out[4] = {}; uint8_t* o = reinterpret_cast<uint8_t*>(out);
            const uint8_t* ab = reinterpret_cast<const uint8_t*>(a); const uint8_t* bb = reinterpret_cast<const uint8_t*>(b);
            for (unsigned i = 0; i < 16 / gran; ++i) memset(o + i * gran, memcmp(ab + i * gran, bb + i * gran, gran) == 0 ? 0xff : 0, gran);
            sse_write_reg(modrm_reg, out); return; }
        case 0xD7: {  // pmovmskb: the source is the r/m XMM, the destination a GPR
            if (!r.isreg) unsupported("pmovmskb memory operand");
            sse_reg(r.regno, a);
            uint32_t m = 0; const uint8_t* ab = reinterpret_cast<const uint8_t*>(a);
            for (int i = 0; i < 16; ++i) m |= ((ab[i] >> 7) & 1) << i;
            setreg(modrm_reg, 4, m); return; }
        case 0xE7: {  // movntdq
            if (r.isreg) unsupported("movntdq reg");
            uint32_t v[4]; sse_reg(modrm_reg, v); mem.w128(r.ea + seg, v); return; }
        case 0xEB: case 0xEF: {  // por / pxor
            sse_reg(modrm_reg, a); sse_read(r, b);
            for (int i = 0; i < 4; ++i) a[i] = op == 0xEB ? (a[i] | b[i]) : (a[i] ^ b[i]);
            sse_write_reg(modrm_reg, a); return; }
        case 0xF8: case 0xF9: case 0xFA: case 0xFB: case 0xFC: case 0xFD: case 0xFE: {  // psubb/w/d/q, paddb/w/d/q
            unsigned gran = (op == 0xF8 || op == 0xFC) ? 1 : (op == 0xF9 || op == 0xFD) ? 2 : (op == 0xFA || op == 0xFE) ? 4 : 8;
            bool add = op >= 0xFC;
            sse_reg(modrm_reg, a); sse_read(r, b);
            uint32_t out[4] = {}; uint8_t* o = reinterpret_cast<uint8_t*>(out);
            const uint8_t* ab = reinterpret_cast<const uint8_t*>(a); const uint8_t* bb = reinterpret_cast<const uint8_t*>(b);
            for (unsigned i = 0; i < 16 / gran; ++i) {
                uint64_t x = 0, y = 0;
                memcpy(&x, ab + i * gran, gran); memcpy(&y, bb + i * gran, gran);
                uint64_t v = add ? x + y : x - y;
                memcpy(o + i * gran, &v, gran);
            }
            sse_write_reg(modrm_reg, out); return; }
        case 0xD1: case 0xD2: case 0xD3:   // psrlw/d/q  r/m, xmm
        case 0xE1: case 0xE2: case 0xE3:   // psraw/d/q  r/m, xmm
        case 0xF1: case 0xF2: case 0xF3: { // psllw/d/q  r/m, xmm
            if (!p66) unsupported("0f d1..f3 (MMX)");
            uint32_t a[4], b[4]; sse_reg(modrm_reg, a); sse_read(r, b);
            uint64_t cnt; memcpy(&cnt, b, 8);  // the count is the low 64 bits of the source
            unsigned sop = op == 0xD1 ? 2 : op == 0xD2 ? 2 : op == 0xD3 ? 2
                         : op == 0xE1 ? 4 : op == 0xE2 ? 4
                         : op == 0xF1 ? 6 : op == 0xF2 ? 6 : 6;
            unsigned opb = op == 0xD1 || op == 0xE1 || op == 0xF1 ? 0x71
                         : op == 0xD2 || op == 0xE2 || op == 0xF2 ? 0x72 : 0x73;
            sse_shift(opb, sop, cnt, a);
            sse_write_reg(modrm_reg, a); return; }
        case 0xD4: {  // paddq (66 0F D4): both 64-bit lanes
            sse_reg(modrm_reg, a); sse_read(r, b);
            const uint64_t* ax = reinterpret_cast<const uint64_t*>(a); const uint64_t* bx = reinterpret_cast<const uint64_t*>(b);
            uint64_t lo = ax[0] + bx[0], hi = ax[1] + bx[1];
            uint32_t out[4] = {uint32_t(lo), uint32_t(lo >> 32), uint32_t(hi), uint32_t(hi >> 32)};
            sse_write_reg(modrm_reg, out); return; }
        case 0xD5: {  // pmullw: 16x16 -> low 16 bits
            sse_reg(modrm_reg, a); sse_read(r, b);
            uint32_t out[4] = {}; uint8_t* o = reinterpret_cast<uint8_t*>(out);
            const uint8_t* ab = reinterpret_cast<const uint8_t*>(a); const uint8_t* bb = reinterpret_cast<const uint8_t*>(b);
            for (int i = 0; i < 8; ++i) { int16_t x, y, m; memcpy(&x, ab + 2 * i, 2); memcpy(&y, bb + 2 * i, 2); m = int16_t(x * y); memcpy(o + 2 * i, &m, 2); }
            sse_write_reg(modrm_reg, out); return; }
        case 0xF4: {  // pmuludq: unsigned dword 0 -> qword lanes
            sse_reg(modrm_reg, a); sse_read(r, b);
            uint64_t lo = uint64_t(a[0]) * b[0], hi = uint64_t(a[2]) * b[2];
            uint32_t out[4] = {uint32_t(lo), uint32_t(lo >> 32), uint32_t(hi), uint32_t(hi >> 32)};
            sse_write_reg(modrm_reg, out); return; }
        case 0xF5: {  // pmaddwd: signed dwords from adjacent word pairs
            sse_reg(modrm_reg, a); sse_read(r, b);
            uint32_t out[4] = {}; uint8_t* o = reinterpret_cast<uint8_t*>(out);
            const uint8_t* ab = reinterpret_cast<const uint8_t*>(a); const uint8_t* bb = reinterpret_cast<const uint8_t*>(b);
            for (int i = 0; i < 4; ++i) { int32_t x0, x1, y0, y1;
                int16_t t; memcpy(&t, ab + 4 * i, 2); x0 = t; memcpy(&t, ab + 4 * i + 2, 2); x1 = t;
                memcpy(&t, bb + 4 * i, 2); y0 = t; memcpy(&t, bb + 4 * i + 2, 2); y1 = t;
                int32_t s = x0 * y0 + x1 * y1; memcpy(o + 4 * i, &s, 4); }
            sse_write_reg(modrm_reg, out); return; }
        case 0xF6: {  // psadbw: |a-b| sums of 8-byte halves
            sse_reg(modrm_reg, a); sse_read(r, b);
            uint32_t out[4] = {}; uint8_t* o = reinterpret_cast<uint8_t*>(out);
            const uint8_t* ab = reinterpret_cast<const uint8_t*>(a); const uint8_t* bb = reinterpret_cast<const uint8_t*>(b);
            for (int h = 0; h < 2; ++h) { unsigned s = 0;
                for (int i = 0; i < 8; ++i) s += unsigned(std::abs(int(ab[8 * h + i]) - int(bb[8 * h + i])));
                uint16_t s16 = uint16_t(s); memcpy(o + 8 * h, &s16, 2); }
            sse_write_reg(modrm_reg, out); return; }
        case 0xE0: {  // pavgb (66 0F E0)
            sse_reg(modrm_reg, a); sse_read(r, b);
            uint32_t out[4] = {}; uint8_t* o = reinterpret_cast<uint8_t*>(out);
            const uint8_t* ab = reinterpret_cast<const uint8_t*>(a); const uint8_t* bb = reinterpret_cast<const uint8_t*>(b);
            for (int i = 0; i < 16; ++i) o[i] = uint8_t((unsigned(ab[i]) + unsigned(bb[i]) + 1) >> 1);
            sse_write_reg(modrm_reg, out); return; }
        case 0xD8: case 0xD9: case 0xDC: case 0xDD:  // psubusb/psubusw, paddusb/paddusw
        case 0xE8: case 0xE9: case 0xEC: case 0xED: {  // psubsb/psubsw, paddsb/paddsw
            // Intel map: D8 psubusb, D9 psubusw, DC paddusb, DD paddusw,
            //            E8 psubsb,  E9 psubsw,  EC paddsb,  ED paddsw.
            unsigned gran = (op == 0xD8 || op == 0xDC || op == 0xE8 || op == 0xEC) ? 1 : 2;
            bool add = (op == 0xDC || op == 0xDD || op == 0xEC || op == 0xED);
            bool sgn = op >= 0xE0;
            sse_reg(modrm_reg, a); sse_read(r, b);
            uint32_t out[4] = {}; uint8_t* o = reinterpret_cast<uint8_t*>(out);
            const uint8_t* ab = reinterpret_cast<const uint8_t*>(a); const uint8_t* bb = reinterpret_cast<const uint8_t*>(b);
            if (sgn) {  // signed saturation (paddsw/psubsw)
                for (unsigned i = 0; i < 16 / gran; ++i) {
                    int32_t x, y;
                    if (gran == 1) { x = int8_t(ab[i]); y = int8_t(bb[i]); }
                    else { int16_t t, u; memcpy(&t, ab + 2 * i, 2); memcpy(&u, bb + 2 * i, 2); x = t; y = u; }
                    int32_t v = add ? x + y : x - y;
                    int32_t lo = gran == 1 ? -128 : -32768, hi = gran == 1 ? 127 : 32767;
                    if (v < lo) v = lo;
                    if (v > hi) v = hi;
                    if (gran == 1) o[i] = uint8_t(v); else memcpy(o + 2 * i, &v, 2);
                }
            } else {  // unsigned saturation (paddusb/psubusb)
                for (unsigned i = 0; i < 16 / gran; ++i) {
                    int32_t x, y;
                    if (gran == 1) { x = ab[i]; y = bb[i]; }
                    else { uint16_t t, u; memcpy(&t, ab + 2 * i, 2); memcpy(&u, bb + 2 * i, 2); x = t; y = u; }
                    int32_t v = add ? x + y : x - y;
                    int32_t hi = gran == 1 ? 255 : 65535;
                    if (v < 0) v = 0;
                    if (v > hi) v = hi;
                    if (gran == 1) o[i] = uint8_t(v); else memcpy(o + 2 * i, &v, 2);
                }
            }
            sse_write_reg(modrm_reg, out); return; }
        case 0xDA: case 0xDE:  // pminub/pmaxub
        case 0xEA: case 0xEE: {  // pminsw/pmaxsw
            bool ismin = op == 0xDA || op == 0xEA;
            bool sgn = op >= 0xEA;
            sse_reg(modrm_reg, a); sse_read(r, b);
            uint32_t out[4] = {}; uint8_t* o = reinterpret_cast<uint8_t*>(out);
            const uint8_t* ab = reinterpret_cast<const uint8_t*>(a); const uint8_t* bb = reinterpret_cast<const uint8_t*>(b);
            unsigned gran = sgn ? 2 : 1;
            for (unsigned i = 0; i < 16 / gran; ++i) {
                bool take_a;
                if (sgn) { int16_t x, y; memcpy(&x, ab + 2 * i, 2); memcpy(&y, bb + 2 * i, 2); take_a = ismin ? x < y : x > y; }
                else take_a = ismin ? ab[i] < bb[i] : ab[i] > bb[i];
                if (take_a) memcpy(o + i * gran, ab + i * gran, gran); else memcpy(o + i * gran, bb + i * gran, gran);
            }
            sse_write_reg(modrm_reg, out); return; }
        case 0xDB: case 0xDF: {  // pand / pandn (66 forms)
            sse_reg(modrm_reg, a); sse_read(r, b);
            for (int i = 0; i < 4; ++i) a[i] = op == 0xDB ? (a[i] & b[i]) : (~a[i] & b[i]);
            sse_write_reg(modrm_reg, a); return; }
        default: unsupported("sse integer");
        }
    }
    // ---- x87 ----
    // The encodings below are the ones an i686 MSVC/mingw CRT and game emit;
    // each was checked against the assembler's own encoding (see the x87 test
    // suite, which compares every one of them with this machine's real FPU).
    // Anything else faults by encoding rather than guessing.
    void x87(uint8_t op) {
        uint8_t m = fetch(); unsigned mod = m >> 6, regno = (m >> 3) & 7, rm = m & 7;
        unsigned rno = regno;
        Rm r = mod == 3 ? Rm{true, 0, rm, 0} : modrm_ea(m);
        auto st = [this](int i) { return fpu.get(i); };
        auto setst = [this](int i, Wide v) { fpu.set(i, v); };
        auto m32 = [&]() { float f; uint32_t v = mem.r32(r.ea + seg); memcpy(&f, &v, 4); return double(f); };
        auto m64 = [&]() { return bf64(mem.r64(r.ea + seg)); };
        auto m80 = [&]() { uint8_t b[10]; for (int i = 0; i < 10; ++i) b[i] = mem.r8(r.ea + seg + i); return Fpu::to_wide(b); };
        auto st32 = [&](double v) { float f = float(v); uint32_t b; memcpy(&b, &f, 4); mem.w32(r.ea + seg, b); };
        auto st64 = [&](double v) { mem.w64(r.ea + seg, f64b(v)); };
        auto st80 = [&](Wide v) { uint8_t b[10]; Fpu::from_wide(b, v); for (int i = 0; i < 10; ++i) mem.w8(r.ea + seg + i, b[i]); };
        auto to_int = [&](Wide v) { return int64_t(fpu.round_int(v)); };
        if (mod != 3) {
            switch (op) {
            case 0xD8: { double v = m32(); switch (rno) {
                case 0: setst(0, st(0) + v); return; case 1: setst(0, st(0) * v); return;
                case 2: fpu.compare(st(0), v); return; case 3: fpu.compare(st(0), v); fpu.pop(); return;
                case 4: setst(0, st(0) - v); return; case 5: setst(0, v - st(0)); return;
                case 6: setst(0, st(0) / v); return; default: setst(0, v / st(0)); return; } }
            case 0xDC: { double v = m64(); switch (rno) {
                case 0: setst(0, st(0) + v); return; case 1: setst(0, st(0) * v); return;
                case 2: fpu.compare(st(0), v); return; case 3: fpu.compare(st(0), v); fpu.pop(); return;
                case 4: setst(0, st(0) - v); return; case 5: setst(0, v - st(0)); return;
                case 6: setst(0, st(0) / v); return; default: setst(0, v / st(0)); return; } }
            case 0xDA: case 0xDE: { int32_t v = op == 0xDA ? int32_t(mem.r32(r.ea + seg)) : int32_t(int16_t(mem.r(r.ea + seg, 2))); switch (rno) {
                case 0: setst(0, st(0) + v); return; case 1: setst(0, st(0) * v); return;
                case 2: fpu.compare(st(0), v); return; case 3: fpu.compare(st(0), v); fpu.pop(); return;
                case 4: setst(0, st(0) - v); return; case 5: setst(0, v - st(0)); return;
                case 6: setst(0, st(0) / v); return; default: setst(0, v / st(0)); return; } }
            case 0xD9: switch (rno) {
                case 0: fpu.push(Wide(m32())); return;
                case 2: st32(double(st(0))); return;
                case 3: st32(double(st(0))); fpu.pop(); return;
                case 4: x87_fldenv(r.ea + seg); return;
                case 5: fpu.cw = uint16_t(mem.r(r.ea + seg, 2)); return;
                case 6: x87_fnstenv(r.ea + seg); return;
                default: mem.w(r.ea + seg, fpu.cw, 2); return; }  // fnstcw
            case 0xDD: switch (rno) {
                case 0: fpu.push(Wide(m64())); return;
                case 2: st64(double(st(0))); return;
                case 3: st64(double(st(0))); fpu.pop(); return;
                case 4: x87_frstor(r.ea + seg); return;
                case 6: x87_fnsave(r.ea + seg); return;
                case 7: mem.w(r.ea + seg, fpu.status() & ~uint16_t(0x7f), 2); return;  // fnstsw m16 (DD /7 — verified on real hardware; fstp m80 is DB /7)
                default: unsupported("dd /n"); }
            case 0xDB: switch (rno) {
                case 0: fpu.push(Wide(int32_t(mem.r32(r.ea + seg)))); return;   // fild m32int
                case 2: mem.w32(r.ea + seg, uint32_t(int32_t(to_int(st(0))))); return;   // fist m32int
                case 3: mem.w32(r.ea + seg, uint32_t(int32_t(to_int(st(0))))); fpu.pop(); return;  // fistp
                case 5: fpu.push(m80()); return;                                // fld m80real
                case 7: st80(st(0)); fpu.pop(); return;                         // fstp m80real
                default: unsupported("db /n"); }
            case 0xDF: switch (rno) {
                case 0: fpu.push(Wide(int16_t(mem.r(r.ea + seg, 2)))); return;  // fild m16int
                case 2: mem.w(r.ea + seg, uint32_t(int16_t(to_int(st(0)))), 2); return;  // fist m16int
                case 3: mem.w(r.ea + seg, uint32_t(int16_t(to_int(st(0)))), 2); fpu.pop(); return;  // fistp m16int
                case 4: unsupported("fbld");                                    // packed BCD: not in the CRT path
                case 5: fpu.push(Wide(int64_t(mem.r64(r.ea + seg)))); return;   // fild m64int
                case 6: unsupported("fbstp");
                default: mem.w64(r.ea + seg, uint64_t(to_int(st(0)))); fpu.pop(); return;  // fistp m64int
            }
            default: unsupported("x87 memory form");
            }
        }
        switch (op) {
        case 0xD8: switch (rno) {
            case 0: setst(0, st(0) + st(rm)); return; case 1: setst(0, st(0) * st(rm)); return;
            case 2: fpu.compare(st(0), st(rm)); return; case 3: fpu.compare(st(0), st(rm)); fpu.pop(); return;
            case 4: setst(0, st(0) - st(rm)); return; case 5: setst(0, st(rm) - st(0)); return;
            case 6: setst(0, st(0) / st(rm)); return; default: setst(0, st(rm) / st(0)); return; }
        case 0xDC: switch (rno) {  // DC E0+i is the reversed form: st(i) = st(0) op st(i)
            case 0: setst(rm, st(rm) + st(0)); return; case 1: setst(rm, st(rm) * st(0)); return;
            case 2: fpu.compare(st(rm), st(0)); return; case 3: fpu.compare(st(rm), st(0)); fpu.pop(); return;
            case 4: setst(rm, st(0) - st(rm)); return; case 5: setst(rm, st(rm) - st(0)); return;
            case 6: setst(rm, st(0) / st(rm)); return; default: setst(rm, st(rm) / st(0)); return; }
        case 0xDE: switch (rno) {  // st(i) op= st(0), then pop
            case 0: setst(rm, st(rm) + st(0)); fpu.pop(); return;
            case 1: setst(rm, st(rm) * st(0)); fpu.pop(); return;
            case 3: if (rm != 1) unsupported("de /3"); fpu.pop(); fpu.pop(); return;  // fcompp
            case 4: setst(rm, st(0) - st(rm)); fpu.pop(); return;  // fsubrp
            case 5: setst(rm, st(rm) - st(0)); fpu.pop(); return;  // fsubp
            case 6: setst(rm, st(0) / st(rm)); fpu.pop(); return;  // fdivrp
            case 7: setst(rm, st(rm) / st(0)); fpu.pop(); return;  // fdivp
            default: unsupported("de /n"); }
        case 0xDA: switch (rno) {
            case 0: if (f(CF)) setst(0, st(rm)); return;  // fcmovb
            case 1: if (f(ZF)) setst(0, st(rm)); return;  // fcmove
            case 2: if (f(CF) || f(ZF)) setst(0, st(rm)); return;  // fcmovbe
            case 3: if (f(PF)) setst(0, st(rm)); return;  // fcmovu
            case 5: if (rm == 1) { fpu.compare(st(0), st(1)); fpu.pop(); fpu.pop(); return; }  // fucompp
                unsupported("da /5");
            default: unsupported("da /n"); }
        case 0xDB: switch (rno) {
            case 0: if (!f(CF)) setst(0, st(rm)); return;  // fcmovnb
            case 1: if (!f(ZF)) setst(0, st(rm)); return;  // fcmovne
            case 2: if (!f(CF) && !f(ZF)) setst(0, st(rm)); return;  // fcmovnbe
            case 3: if (!f(PF)) setst(0, st(rm)); return;  // fcmovnu
            // DB E2 fnclex, DB E3 fninit; DB E0/E1/E4-E7 are the obsolete
            // FENI/FDISI/FSETPM, which do nothing on anything since a 387.
            case 4: if (rm == 2) fpu.sw &= ~uint16_t(0x7f); else if (rm == 3) fpu.init(); return;
            case 5: fpu.compare(st(0), st(rm)); x87_flags(); return;  // fucomi st, st(i)
            case 6: fpu.compare(st(0), st(rm)); x87_flags(); return;  // fcomi st, st(i)
            default: unsupported("db /n"); }
        case 0xDF: switch (rno) {
            case 4: if (rm == 0) { reg[EAX] = (reg[EAX] & 0xffff0000u) | (fpu.status() & 0xffff); return; }  // fnstsw ax
                unsupported("df /4");
            case 5: fpu.compare(st(0), st(rm)); x87_flags(); fpu.pop(); return;  // fucomip st, st(i)
            case 6: fpu.compare(st(0), st(rm)); x87_flags(); fpu.pop(); return;  // fcomip st, st(i)
            default: unsupported("df /n"); }
        case 0xDD: switch (rno) {
            case 0: fpu.empty[fpu.idx(rm)] = true; return;  // ffree
            case 1: fpu.swap(0, rm); return;                // fxch
            case 2: setst(rm, st(0)); return;               // fst st(i)
            case 3: setst(rm, st(0)); fpu.pop(); return;    // fstp st(i)
            case 4: fpu.compare(st(0), st(rm)); return;     // fucom
            case 5: fpu.compare(st(0), st(rm)); fpu.pop(); return;  // fucomp
            default: unsupported("dd /n"); }
        case 0xD9: switch (m & 0x3f) {
            case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07:
                fpu.push(st(m & 7)); return;  // fld st(i)
            case 0x08: case 0x09: case 0x0a: case 0x0b: case 0x0c: case 0x0d: case 0x0e: case 0x0f:
                fpu.swap(0, m & 7); return;   // fxch st(i)
            case 0x10: return;                // fnop
            case 0x20: setst(0, -st(0)); return;             // fchs
            case 0x21: setst(0, std::fabs(st(0))); return;   // fabs
            case 0x24: fpu.compare(st(0), 0.0L); return;     // ftst
            case 0x25: {  // fxam: C1 = sign, C0/C2/C3 = class (Intel's table)
                Wide v = st(0);
                fpu.sw &= ~uint16_t(0x4700);
                if (std::signbit(v)) fpu.sw |= 0x0200;          // C1
                if (fpu.is_empty(0)) fpu.sw |= 0x4100;          // empty:    C3 C0
                else if (std::isnan(v)) fpu.sw |= 0x0100;       // NaN:      C0
                else if (std::isinf(v)) fpu.sw |= 0x0500;       // infinity: C2 C0
                else if (v == 0) fpu.sw |= 0x4000;              // zero:     C3
                else if (std::fpclassify(v) == FP_SUBNORMAL) fpu.sw |= 0x4400;  // denormal: C3 C2
                else fpu.sw |= 0x0400;                          // normal:   C2
                return; }
            case 0x28: fpu.push(1.0L); return;               // fld1
            case 0x29: fpu.push(3.32192809488736234787L); return;  // fldl2t
            case 0x2a: fpu.push(1.44269504088896340736L); return;  // fldl2e
            case 0x2b: fpu.push(3.14159265358979323846L); return;  // fldpi
            case 0x2c: fpu.push(0.30102999566398119521L); return;  // fldlg2
            case 0x2d: fpu.push(0.69314718055994530942L); return;  // fldln2
            case 0x2e: fpu.push(0.0L); return;               // fldz
            case 0x30: setst(0, std::exp2(st(0)) - 1.0L); return;  // f2xm1
            case 0x31: setst(1, st(1) * std::log2(st(0))); fpu.pop(); return;  // fyl2x
            case 0x32: setst(0, std::tan(st(0))); fpu.push(1.0L); return;  // fptan: st0 = tan(x), push 1.0
            case 0x33: setst(1, std::atan2(st(1), st(0))); fpu.pop(); return;  // fpatan
            case 0x34: {  // fxtract: st0 = significand in [1,2), st1 = unbiased exponent
                Wide v = st(0); int e; Wide m = std::frexp(v, &e); fpu.push(Wide(m * 2)); setst(1, Wide(e - 1)); return; }
            case 0x35: setst(0, std::remainder(st(0), st(1))); return;  // fprem1 (IEEE remainder, one iteration)
            case 0x36: fpu.top = (fpu.top + 7) & 7; return;  // fdecstp
            case 0x37: fpu.top = (fpu.top + 1) & 7; return;  // fincstp
            case 0x38: setst(0, std::fmod(st(0), st(1))); return;  // fprem (one iteration)
            case 0x39: setst(1, st(1) * std::log2(st(0) + 1.0L)); fpu.pop(); return;  // fyl2xp1
            case 0x3a: setst(0, std::sqrt(st(0))); return;   // fsqrt
            case 0x3b: { Wide s = std::sin(st(0)); fpu.push(std::cos(st(0))); setst(1, s); return; }  // fsincos
            case 0x3c: setst(0, fpu.round_int(st(0))); return;  // frndint
            case 0x3d: setst(0, std::ldexp(st(0), int(st(1)))); return;  // fscale
            case 0x3e: setst(0, std::sin(st(0))); return;    // fsin
            case 0x3f: setst(0, std::cos(st(0))); return;    // fcos
            default: unsupported("d9 mod3");
            }
        default: unsupported("x87");
        }
    }
    // FNSTENV, FLDENV, FNSAVE and FRSTOR use the protected-mode 32-bit layout: CW at +0, SW at +4 (TOP in bits 11 to 13), the
    // tag word at +8 (two bits per physical register: 0 valid, 1 zero, 2 special, 3 empty), then FIP, FCS/FOP, FDP and FDS at +12,
    // +16, +20 and +24, which are not tracked and are written as zero. FNSAVE and FRSTOR add ST(0)..ST(7) at +28, ten bytes
    // each. Every byte is checked or read before any memory or FPU state changes, so a fault leaves both as they were.
    void x87_span(uint32_t ea, uint32_t size, uint8_t need) {
        for (uint32_t i = 0; i < size; i += Memory::PAGE - ((ea + i) & (Memory::PAGE - 1))) mem.at(ea + i, need, FaultKind::AccessViolation);
    }
    uint16_t x87_tag_word() const {
        uint16_t tw = 0;
        for (unsigned p = 0; p != 8; ++p) {
            unsigned tag = 3;
            if (!fpu.empty[p]) {
                uint64_t sig; uint16_t se; memcpy(&sig, fpu.st[p], 8); memcpy(&se, fpu.st[p] + 8, 2);
                const unsigned e = se & 0x7fffu;
                tag = e == 0x7fffu ? 2u : e == 0 ? (sig ? 2u : 1u) : ((sig >> 63) ? 0u : 2u);  // NaN, infinity, denormal and unnormal are special
            }
            tw = uint16_t(tw | (tag << (2 * p)));
        }
        return tw;
    }
    void x87_env_pack(uint8_t* b) const {
        memset(b, 0, 28);
        const uint16_t words[3] = {fpu.cw, fpu.status(), x87_tag_word()};
        for (unsigned i = 0; i != 3; ++i) { b[4 * i] = uint8_t(words[i]); b[4 * i + 1] = uint8_t(words[i] >> 8); }
    }
    void x87_env_load(const uint8_t* b) {
        const uint16_t sw = uint16_t(b[4] | b[5] << 8), tw = uint16_t(b[8] | b[9] << 8);
        fpu.cw = uint16_t(b[0] | b[1] << 8);
        fpu.sw = uint16_t(sw & ~0x3800u); fpu.top = (sw >> 11) & 7;
        for (unsigned p = 0; p != 8; ++p) fpu.empty[p] = ((tw >> (2 * p)) & 3) == 3;
    }
    void x87_fnstenv(uint32_t ea) {
        uint8_t b[28]; x87_span(ea, sizeof b, PROT_W); x87_env_pack(b);
        for (unsigned i = 0; i != sizeof b; ++i) mem.w8(ea + i, b[i]);
        fpu.cw = uint16_t(fpu.cw | 0x3fu);  // the instruction then masks every exception
    }
    void x87_fldenv(uint32_t ea) {
        uint8_t b[28]; for (unsigned i = 0; i != sizeof b; ++i) b[i] = mem.r8(ea + i);
        x87_env_load(b);
    }
    void x87_fnsave(uint32_t ea) {
        uint8_t b[108]; x87_span(ea, sizeof b, PROT_W); x87_env_pack(b);
        for (unsigned i = 0; i != 8; ++i) memcpy(b + 28 + 10 * i, fpu.st[fpu.idx(int(i))], 10);
        for (unsigned i = 0; i != sizeof b; ++i) mem.w8(ea + i, b[i]);
        fpu.init();
    }
    void x87_frstor(uint32_t ea) {
        uint8_t b[108]; for (unsigned i = 0; i != sizeof b; ++i) b[i] = mem.r8(ea + i);
        x87_env_load(b);
        for (unsigned i = 0; i != 8; ++i) memcpy(fpu.st[fpu.idx(int(i))], b + 28 + 10 * i, 10);
    }
    // fcomi/fucomi set the integer flags from the x87 condition bits:
    // ZF=C3 (equal), PF=C2 (unordered), CF=C0 (less).
    void x87_flags() {
        eflags = (eflags & ~uint32_t(ZF | PF | CF)) | 2u;
        if (fpu.sw & 0x4000) eflags |= ZF;
        if (fpu.sw & 0x0100) eflags |= CF;
        if (fpu.sw & 0x0400) eflags |= PF;  // C2 only: C0/C3 are the ordered outcomes
    }
    // ModRM/SIB/displacement decode for a ModRM byte already fetched (x87).
    Rm modrm_ea(uint8_t m) {
        unsigned mod = m >> 6, rm = m & 7;
        if (addr16) return {false, 0, 0, ea16(mod, rm)};
        uint32_t ea = 0;
        if (rm == 4) {
            uint8_t sib = fetch(); unsigned sc = sib >> 6, idx = (sib >> 3) & 7, base = sib & 7;
            if (idx != 4) ea += reg[idx] << sc;
            if (base == 5 && mod == 0) ea += fetchn(4); else ea += reg[base];
        } else if (rm == 5 && mod == 0) ea = fetchn(4);
        else ea = reg[rm];
        if (mod == 1) ea += uint32_t(int32_t(int8_t(fetch())));
        else if (mod == 2) ea += fetchn(4);
        return {false, 0, 0, ea};
    }
    void host_call(const Thunk& t) {
        mem.fault_eip = eip;
        if (trace_fault_context) last_import_eip = eip;  // host_call runs at the stub address
        // While tracing, the watchdog sees this call as running until it returns or throws. The
        // previous start is restored on exit, so a host call nested in guest code keeps the outer one.
        struct WatchCall {
            Cpu& c; int64_t saved; bool on;
            ~WatchCall() { if (on) c.watch.host_call_ns.store(saved); }
        } watch_call{*this, 0, trace_fault_context};
        if (trace_fault_context) {
            watch_call.saved = watch.host_call_ns.exchange(steady_ns(std::chrono::steady_clock::now()));
            watch.import_eip = eip; watch.eip = eip; watch.executed = executed; watch.phase = phase;
        }
        uint32_t ret = mem.r32(reg[ESP]);
        // The x86 ABI requires DF clear at a call: a host handler runs with it clear, and the first violation is reported.
        if (eflags & DF) {
            if (!df_at_host_call_logged) {
                df_at_host_call_logged = true;
                if (on_df_at_host_call) on_df_at_host_call(eip, ret, t.dll + "!" + t.name);
            }
            eflags &= ~uint32_t(DF);
        }
        // Copy the callable out before invoking: the handler may add thunks to
        // the table (a COM proxy created inside a guest callback builds its
        // vtable right here). deque keeps the Thunk's address stable, but a
        // copied std::function costs nothing and makes the invariant explicit
        // — the running handler can never execute on storage that a nested
        // add() could touch.
        std::function<uint32_t(Cpu&)> fn = t.fn;
        Conv conv = t.conv; unsigned argc = t.argc;
        host_transfer_requested=false;
        uint32_t r = fn(*this);
        if (exited) return;
        if (host_transfer_requested) { host_transfer_requested=false; return; }
        reg[EAX] = r;
        reg[ESP] += 4 + (conv == Conv::Stdcall ? 4 * argc : 0); eip = ret;
    }
};
}
