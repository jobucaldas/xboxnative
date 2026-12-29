// SPDX-License-Identifier: GPL-3.0-or-later
// Host-invoked PE32 libraries: a session that loads guest DLLs without a program to run. The process around
// them is a small stub image (one `ret`), mapped the way run_image maps its top image, so GetModuleHandle(NULL),
// GetModuleFileName(NULL), PEB.Ldr and the loader behave as they do for a real program. The host then loads
// DLLs by name, resolves exports and calls them with Cpu::call_args.
//
// Threading: one dedicated worker thread builds and owns the Memory, thunk table, Host, Registry, Guest and Cpu,
// so the TEB, TLS and the thread_local fault and DBT state stay on that one thread. Every public method posts
// a job to it and blocks until it finishes, so any host thread may call, one call at a time. A call from the
// worker itself (a host hook that re-enters the session) fails cleanly instead of deadlocking.
//
// Failure model: a guest Fault (or a fatal host exception) while guest code runs latches the session broken.
// The guest state is unknown after that, so every later load, lookup, allocation and call fails without
// entering guest code. A missing DLL is an ordinary failure (0) and does not latch. Nothing escapes the worker,
// the public methods or the destructor.
//
// Budget: instruction_limit applies per top-level entry. The instruction counter and limit are reset before
// each load_dll, call and detach.
#pragma once
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include "x86_play.h"
namespace x86 {

struct LibraryOptions {
    std::string exe_name = "host-stub";  // the logical host image: GetModuleFileName(NULL), the PEB image path
    std::string cmdline;                 // empty = exe_name
    DllSource dll_source;                // bytes of a DLL by lowercase file name; empty vector = not found
    std::function<void(const std::string&)> tee;          // guest stdout and stderr text, as run_image's tee
    std::function<void(Host&)> configure_host;            // runs on the worker, before the Guest exists
    std::function<bool(const char*, const std::u16string&)> destructive_file_guard;
    uint64_t instruction_limit = 500ull * 1000 * 1000;    // per top-level entry
    bool dbt_requested = false;
    bool trace_fault_context = false;
    uint32_t scratch_size = 64u * 1024u;  // rounded up to a page, at least one page, at most 64 MiB
};

struct CallResult {
    bool ok = false;
    uint32_t eax = 0, edx = 0;  // EDX:EAX is a 64-bit return
    std::string fault;          // why ok is false
};

class LibrarySession {
public:
    explicit LibrarySession(LibraryOptions options) : options_(std::move(options)) {
        std::unique_lock<std::mutex> lock(mutex_);
        thread_ = std::thread([this] { worker_main(); });
        cv_.wait(lock, [this] { return init_done_; });
    }
    ~LibrarySession() { shutdown(); }
    LibrarySession(const LibrarySession&) = delete;
    LibrarySession& operator=(const LibrarySession&) = delete;
    LibrarySession(LibrarySession&&) = delete;
    LibrarySession& operator=(LibrarySession&&) = delete;

    bool ready() const { return ready_.load(); }
    bool broken() const { return broken_.load(); }
    std::string last_error() const { std::lock_guard<std::mutex> lock(error_mutex_); return error_; }

    // Maps `name` (and its dependencies) and runs DLL_PROCESS_ATTACH in load order. Returns the base, or 0.
    // A DllMain that ends the process (ExitProcess) fails the load and latches the session broken.
    uint32_t load_dll(const std::string& name) {
        uint32_t base = 0;
        post([&](Env& e) {
            if (broken_) return;
            guarded([&] {
                enter(e);
                base = e.guest.load_guest_dll(&e.cpu, name, e.table);
                if (e.cpu.exited) { base = 0; latch(e, "guest process exited"); }
            }, e);
        });
        return base;
    }
    // The name is copied to a buffer of its own, so a live scratch string is never touched.
    uint32_t get_proc_address(uint32_t module, const std::string& name) {
        uint32_t address = 0;
        post([&](Env& e) {
            if (broken_ || name.empty() || name.find('\0') != std::string::npos || name.size() + 1 > kLookupSize) return;
            guarded([&] {
                e.mem.write_bytes(e.lookup, name.c_str(), uint32_t(name.size() + 1));
                address = e.guest.get_proc_address(module, e.lookup, e.table);
            }, e);
        });
        return address;
    }
    uint32_t get_proc_address_ordinal(uint32_t module, uint16_t ordinal) {
        uint32_t address = 0;
        post([&](Env& e) {
            if (broken_) return;
            guarded([&] { address = e.guest.get_proc_address(module, ordinal, e.table); }, e);
        });
        return address;
    }

    // Bump allocation in the scratch arena: zero-filled, aligned to max(align, 8) (a power of two). 0 on failure.
    uint32_t scratch_alloc(uint32_t bytes, uint32_t align = 8) {
        uint32_t at = 0;
        post([&](Env& e) { if (!broken_) guarded([&] { at = bump(e, bytes, align); }, e); });
        return at;
    }
    uint32_t write_scratch_bytes(const void* data, size_t size, uint32_t align = 8) {
        if (!data || !size || size > 0xffffffffu) return 0;
        uint32_t at = 0;
        post([&](Env& e) {
            if (broken_) return;
            guarded([&] { at = bump(e, uint32_t(size), align); if (at) e.mem.write_bytes(at, data, uint32_t(size)); }, e);
        });
        return at;
    }
    // The bytes of `text` and a terminating NUL.
    uint32_t write_scratch_cstr(std::string_view text) {
        if (text.size() >= 0xffffffffu) return 0;
        uint32_t at = 0;
        post([&](Env& e) {
            if (broken_) return;
            guarded([&] {
                at = bump(e, uint32_t(text.size() + 1), 1);
                if (!at) return;
                if (!text.empty()) e.mem.write_bytes(at, text.data(), uint32_t(text.size()));
                e.mem.w8(at + uint32_t(text.size()), 0);
            }, e);
        });
        return at;
    }
    // Readable even after the session broke, to inspect what the guest left behind.
    bool read_guest_bytes(uint32_t addr, void* out, size_t size) {
        if (!size) return true;
        if (!out || size > 0x7fffffffu || uint64_t(addr) + size > Memory::ADDRESS_SPACE_SIZE) return false;
        bool ok = false;
        post([&](Env& e) {
            try {
                if (!e.mem.range_accessible(addr, uint32_t(size), PROT_R)) return;
                const std::vector<uint8_t> bytes = e.mem.read_bytes(addr, uint32_t(size));
                memcpy(out, bytes.data(), size);
                ok = true;
            } catch (...) {}
        });
        return ok;
    }
    void scratch_reset() { post([](Env& e) { e.scratch_used = 0; }); }

    // Calls a guest function: cdecl or stdcall, the caller's stack is restored either way.
    CallResult call(uint32_t fn, const uint32_t* args, size_t argc) {
        CallResult result;
        result.fault = "library session unavailable";
        if (broken_) { result.fault = "library session is broken: " + last_error(); return result; }
        if (argc && !args) { result.fault = "null argument buffer"; return result; }
        if (!fn) { result.fault = "null function address"; return result; }
        post([&](Env& e) {
            if (broken_) { result.fault = "library session is broken"; return; }
            uint32_t edx = 0;
            std::string fault;
            const uint32_t eax = guarded_call(e, [&] { enter(e); return e.cpu.call_args(fn, args, argc, &edx); }, fault);
            if (fault.empty() && e.cpu.exited) { fault = "guest process exited"; latch(e, fault); }
            result.ok = fault.empty(); result.eax = result.ok ? eax : 0; result.edx = result.ok ? edx : 0; result.fault = fault;
        });
        return result;
    }
    CallResult call(uint32_t fn, const std::vector<uint32_t>& args) { return call(fn, args.data(), args.size()); }
    CallResult call(uint32_t fn, std::initializer_list<uint32_t> args) { return call(fn, args.begin(), args.size()); }

    // DLL_PROCESS_DETACH in reverse load order, then the worker ends and the guest state is torn down on it.
    // Idempotent; a detach that faults does not stop the rest. Detach is skipped when the session is already
    // broken: the guest state is unknown, so no more guest code runs.
    void shutdown() noexcept {
        try {
            if (std::this_thread::get_id() == worker_id_.load()) return;
            std::lock_guard<std::mutex> once(shutdown_mutex_);
            if (!thread_.joinable()) return;
            if (ready_ && !broken_) post([this](Env& e) { detach_all(e); });
            ready_ = false;
            { std::lock_guard<std::mutex> lock(mutex_); stop_ = true; }
            cv_.notify_all();
            thread_.join();
        } catch (...) {}
    }

private:
    static constexpr uint32_t kLookupSize = Memory::PAGE, kMaxScratch = 64u * 1024u * 1024u;
    struct Env {
        Memory& mem; ThunkTable& table; Host& host; Guest& guest; Cpu& cpu;
        uint32_t arena = 0, arena_size = 0, lookup = 0, scratch_used = 0;
    };
    struct SocketGuard {
        Host& h;
        ~SocketGuard() {
            h.close_open_sockets();
            while (h.wsa_startup_count > 0 && h.socket_call) {
                Host::SocketCall q{};
                q.kind = Host::SocketCall::Kind::Cleanup;
                h.socket_call(q);
                --h.wsa_startup_count;
            }
        }
    };

    // A PE32 image of one executable page holding `ret`, no imports, preferred base 0x00400000.
    static std::vector<uint8_t> stub_image() {
        std::vector<uint8_t> b(0x400, 0);
        auto put = [&b](size_t at, uint32_t v, unsigned n) { for (unsigned i = 0; i < n; ++i) b[at + i] = uint8_t(v >> (8 * i)); };
        const size_t nt = 0x40, opt = nt + 24, section = opt + 0xE0;
        put(0, 0x5a4d, 2); put(0x3c, uint32_t(nt), 4);
        put(nt, 0x4550, 4);
        put(nt + 4, 0x14c, 2); put(nt + 6, 1, 2); put(nt + 20, 0xE0, 2); put(nt + 22, 0x0102, 2);  // i386, 1 section, executable 32-bit
        put(opt, 0x10b, 2);
        put(opt + 16, 0x1000, 4);  // AddressOfEntryPoint: the ret
        put(opt + 28, 0x00400000, 4);
        put(opt + 32, 0x1000, 4); put(opt + 36, 0x200, 4);  // SectionAlignment, FileAlignment
        put(opt + 40, 4, 2); put(opt + 48, 4, 2);           // OS and subsystem versions
        put(opt + 56, 0x2000, 4); put(opt + 60, 0x200, 4);  // SizeOfImage, SizeOfHeaders
        put(opt + 68, 3, 2);                                // console subsystem
        put(opt + 92, 16, 4);                               // no data directories in use
        std::memcpy(&b[section], ".text", 5);
        put(section + 8, 1, 4); put(section + 12, 0x1000, 4);  // VirtualSize, VirtualAddress
        put(section + 16, 0x200, 4); put(section + 20, 0x200, 4);  // SizeOfRawData, PointerToRawData
        put(section + 36, 0x60000020u, 4);                  // code, executable, readable
        b[0x200] = 0xC3;
        return b;
    }

    void worker_main() {
        worker_id_ = std::this_thread::get_id();
        bool serving = false;
        try {
            const LibraryOptions& o = options_;
            const std::string name = o.exe_name.empty() ? "host-stub" : o.exe_name;
            auto mem = std::make_unique<Memory>(); auto table = std::make_unique<ThunkTable>();
            auto host = std::make_unique<Host>(); auto reg = std::make_unique<Registry>();
            SocketGuard socket_guard{*host};
            host->destructive_file_guard = o.destructive_file_guard;
#if defined(_WIN32)
            host->file_call = play_file_call;
            host->socket_call = play_socket_call;
            host->tick_count = []() { return uint64_t(::GetTickCount64()); };
            host->locale_call = play_locale_call;
#endif
            host->tee = o.tee;
            if (o.configure_host) o.configure_host(*host);
#if defined(_WIN32)
            install_nls_host(*host);
#endif
            auto guest = std::make_unique<Guest>(*mem, *host, *reg);
            guest->exe_path = guest_exe_path(host->app_root, name);
            guest->cmdline = o.cmdline.empty() ? name : o.cmdline;
            guest->dll_source = o.dll_source;
            guest->register_all();
            guest->preseed_os_modules(*table);
            // The stub loads once, through load_dll, so it takes its preferred base as an executable does.
            std::map<std::string, Dll> dlls; std::vector<std::string> dll_order;
            Dll top = x86::load_dll(*mem, *table, *reg, stub_image(), o.dll_source, dlls, 0, &dll_order);
            mem->dep_optin_off = (top.image.dll_characteristics & 0x0100u) == 0;
            dlls.emplace("__top__", std::move(top));
            Image img = dlls["__top__"].image;
            guest->dlls = std::move(dlls);
            guest->dll_order = std::move(dll_order);
            for (const auto& kv : guest->dlls) {
                if (kv.second.image.entry_rva && kv.second.image.is_dll) guest->dll_entries[kv.first] = kv.second.image.entry;
                guest->add_module(kv.first, kv.second.image.base);
            }
            guest->image_base = img.base; guest->image_size = img.size;
            guest->exe_tls = img.tls;
            guest->add_module(name, img.base);
            map_thunk_page(*mem, *table);
            auto cpu = std::make_unique<Cpu>(*mem, *table, o.dbt_requested);
            Guest* g = guest.get(); Cpu* c = cpu.get();
            guest->invalidate_dbt = [c](uint32_t base, uint32_t size) { c->invalidate_dbt_range(base, size); };
            c->limit = o.instruction_limit;
            c->trace_fault_context = o.trace_fault_context;
            c->diag = host->diag;
            c->on_df_at_host_call = [c](uint32_t stub_eip, uint32_t ret_eip, const std::string& label) {
                if (!c->diag) return;
                char hex[40]; std::snprintf(hex, sizeof hex, "stub=0x%08x ret=0x%08x", stub_eip, ret_eip);
                c->diag("PE32 warning: direction flag set at host call " + label + " (" + hex + "); cleared per the x86 ABI");
            };
            c->format_eip = [g, &img](uint32_t eip) {
                for (const auto& module : g->modules) {
                    if (module.first == "__top__") continue;
                    uint32_t size = module.second == img.base ? img.size : 0;
                    auto dll = g->dlls.find(module.first);
                    if (dll != g->dlls.end()) size = dll->second.image.size;
                    if (size && eip >= module.second && eip - module.second < size) {
                        char label[128];
                        snprintf(label, sizeof label, "%s+0x%08x", module.first.c_str(), eip - module.second);
                        return std::string(label);
                    }
                }
                return std::string();
            };
            init_process(*mem, *cpu, img);
            guest->image_entry = img.entry;
            guest->sync_ldr();
            init_process_parameters(*guest);
            // Host-owned guest memory comes from the guest heap, which keeps clear of the image, stack, OS modules and
            // thunk page, and holds these blocks live. The lookup buffer is separate so a symbol lookup never touches scratch.
            uint64_t scratch = (uint64_t(std::min(o.scratch_size, kMaxScratch)) + Memory::PAGE - 1) & ~uint64_t(Memory::PAGE - 1);
            if (scratch < Memory::PAGE) scratch = Memory::PAGE;
            Env env{*mem, *table, *host, *guest, *cpu};
            env.arena_size = uint32_t(scratch);
            env.arena = guest->heap.alloc(env.arena_size);
            env.lookup = guest->heap.alloc(kLookupSize);
            serving = true;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                ready_ = true; init_done_ = true;
            }
            cv_.notify_all();
            serve(env);
        } catch (const std::exception& ex) {
            if (!serving) fail_init(std::string("library session init: ") + ex.what());
        } catch (...) {
            if (!serving) fail_init("library session init: unknown exception");
        }
    }
    void fail_init(const std::string& why) {
        { std::lock_guard<std::mutex> lock(error_mutex_); error_ = why; }
        broken_ = true;
        { std::lock_guard<std::mutex> lock(mutex_); init_done_ = true; }
        cv_.notify_all();
    }
    // Runs posted jobs one at a time until shutdown. Jobs never throw out of here.
    void serve(Env& env) {
        std::unique_lock<std::mutex> lock(mutex_);
        for (;;) {
            cv_.wait(lock, [this] { return has_job_ || stop_; });
            if (!has_job_) break;
            std::function<void(Env&)> job = std::move(job_);
            has_job_ = false;
            lock.unlock();
            try { job(env); } catch (...) {}
            lock.lock();
            job_done_ = true;
            cv_.notify_all();
        }
        accepting_ = false;
    }
    // Runs `job` on the worker and waits. False when the worker is gone or the caller is the worker.
    bool post(std::function<void(Env&)> job) {
        if (std::this_thread::get_id() == worker_id_.load()) return false;
        std::lock_guard<std::mutex> one_at_a_time(post_mutex_);
        std::unique_lock<std::mutex> lock(mutex_);
        if (!init_done_ || !ready_ || stop_ || !accepting_) return false;
        job_ = std::move(job); has_job_ = true; job_done_ = false;
        cv_.notify_all();
        cv_.wait(lock, [this] { return job_done_; });
        return true;
    }
    void note(Env& e, const std::string& text) {
        try {
            if (e.host.diag) e.host.diag(text);
            else if (e.host.tee) e.host.tee(text + "\n");
        } catch (...) {}
    }
    void latch(Env& e, const std::string& why) {
        { std::lock_guard<std::mutex> lock(error_mutex_); if (error_.empty()) error_ = why; }
        broken_ = true;
        note(e, "x86 library: " + why);
    }
    std::string fault_message(Env& e, const Fault& f) {
        std::string text = e.cpu.fault_text(f);
        if (options_.trace_fault_context && (f.kind == FaultKind::AccessViolation || f.kind == FaultKind::ExecuteViolation)) {
            const std::string stack = e.cpu.stack_context();
            if (!stack.empty() && text.find("; stack: ") == std::string::npos) text += "; stack: " + stack;
        }
        return text;
    }
    // Each top-level entry gets the whole instruction budget.
    void enter(Env& e) { e.cpu.executed = 0; e.cpu.limit = options_.instruction_limit; }
    // Runs guest-touching work; a Fault or exception latches the session instead of escaping.
    template <class F> void guarded(F&& work, Env& e) {
        std::string fault;
        guarded_call(e, [&] { work(); return 0u; }, fault);
    }
    template <class F> uint32_t guarded_call(Env& e, F&& work, std::string& fault) {
        try { return work(); }
        catch (const Fault& f) { fault = fault_message(e, f); }
        catch (const std::exception& ex) { fault = ex.what(); }
        catch (...) { fault = "unknown exception"; }
        latch(e, fault);
        return 0;
    }
    uint32_t bump(Env& e, uint32_t bytes, uint32_t align) {
        if (!bytes || !align || (align & (align - 1)) || align > Memory::PAGE) return 0;
        align = std::max(align, 8u);
        const uint64_t start = (uint64_t(e.arena) + e.scratch_used + align - 1) & ~uint64_t(align - 1);
        const uint64_t end = start + bytes;
        if (end > uint64_t(e.arena) + e.arena_size) return 0;
        e.scratch_used = uint32_t(end - e.arena);
        const std::vector<uint8_t> zeros(bytes, 0);
        e.mem.write_bytes(uint32_t(start), zeros.data(), bytes);
        return uint32_t(start);
    }
    void detach_all(Env& e) {
        const std::vector<std::string> order = e.guest.dll_order;
        for (auto it = order.rbegin(); it != order.rend(); ++it) {
            auto attached = e.guest.attached.find(*it);
            auto entry = e.guest.dll_entries.find(*it);
            auto dll = e.guest.dlls.find(*it);
            if (attached == e.guest.attached.end() || !attached->second || entry == e.guest.dll_entries.end() || dll == e.guest.dlls.end()) continue;
            const uint32_t esp = e.cpu.reg[ESP], eip = e.cpu.eip, base = dll->second.image.base, dll_main = entry->second;
            std::string fault;
            guarded_call(e, [&] { enter(e); return e.cpu.call(dll_main, {base, 0 /*DLL_PROCESS_DETACH*/, 0}); }, fault);
            if (!fault.empty()) { e.cpu.reg[ESP] = esp; e.cpu.eip = eip; }  // a faulted call leaves the stack where it stopped
        }
    }

    LibraryOptions options_;
    std::thread thread_;
    std::atomic<std::thread::id> worker_id_{};
    std::mutex mutex_, post_mutex_, shutdown_mutex_;
    mutable std::mutex error_mutex_;
    std::condition_variable cv_;
    std::function<void(Env&)> job_;
    bool has_job_ = false, job_done_ = false, init_done_ = false, stop_ = false, accepting_ = true;
    std::atomic<bool> ready_{false}, broken_{false};
    std::string error_;
};

}  // namespace x86
