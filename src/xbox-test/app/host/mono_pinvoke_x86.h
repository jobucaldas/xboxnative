// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

static_assert(sizeof(void*) == 8, "64-bit host required");

// Mono P/Invoke bridge for guest x86 code. A managed P/Invoke declaration is
// classified into a Signature and bound to a thunk from a process-wide table. Each thunk
// is a plain function pointer that takes up to eight 64-bit register values.
// The pool narrows them into 32-bit guest arguments and forwards the call to
// a Backend.

namespace mono_pinvoke_x86 {

// ECMA-335 MonoTypeEnum values that can appear in a P/Invoke signature.
static constexpr uint8_t kMonoVoid = 0x01;
static constexpr uint8_t kMonoBoolean = 0x02;
static constexpr uint8_t kMonoChar = 0x03;
static constexpr uint8_t kMonoI1 = 0x04;
static constexpr uint8_t kMonoU1 = 0x05;
static constexpr uint8_t kMonoI2 = 0x06;
static constexpr uint8_t kMonoU2 = 0x07;
static constexpr uint8_t kMonoI4 = 0x08;
static constexpr uint8_t kMonoU4 = 0x09;
static constexpr uint8_t kMonoI8 = 0x0A;
static constexpr uint8_t kMonoU8 = 0x0B;
static constexpr uint8_t kMonoString = 0x0E;
static constexpr uint8_t kMonoPtr = 0x0F;
static constexpr uint8_t kMonoI = 0x18;
static constexpr uint8_t kMonoU = 0x19;

static constexpr size_t kMaxParams = 8;
static constexpr size_t kMaxSlots = 256;
static constexpr size_t kGlobalThunks = 1024;
static constexpr size_t kMaxAnsiBytes = 65536;  // includes the terminating NUL

enum class CallConv : uint8_t { Stdcall, Cdecl };
enum class ArgKind : uint8_t { I32, Ptr32Opaque, AnsiStr };
// Sub-32-bit returns are narrowed and extended from EAX by the dispatcher.
enum class RetKind : uint8_t { Void, I8, U8, I16, U16, I32, I64 };

struct Signature {
    CallConv conv = CallConv::Stdcall;
    RetKind ret = RetKind::Void;
    uint8_t argc = 0;
    std::array<ArgKind, kMaxParams> args{};
};

struct ClassifyResult {
    bool ok = false;
    Signature sig{};
    std::string reason;
};

namespace detail {

inline std::string ascii_lower(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return text;
}

inline bool same_signature(const Signature& a, const Signature& b) {
    if (a.conv != b.conv || a.ret != b.ret || a.argc != b.argc) return false;
    for (size_t i = 0; i < static_cast<size_t>(a.argc); ++i) {
        if (a.args[i] != b.args[i]) return false;
    }
    return true;
}

inline bool map_param(uint8_t mono, bool string_ok, ArgKind& out) {
    switch (mono) {
    case kMonoBoolean:
    case kMonoChar:
    case kMonoI1:
    case kMonoU1:
    case kMonoI2:
    case kMonoU2:
    case kMonoI4:
    case kMonoU4:
        out = ArgKind::I32;
        return true;
    case kMonoPtr:
    case kMonoI:
    case kMonoU:
        out = ArgKind::Ptr32Opaque;
        return true;
    case kMonoString:
        if (!string_ok) return false;
        out = ArgKind::AnsiStr;
        return true;
    default:
        return false;
    }
}

// Marks the current thread as inside a thunk call for the lifetime of the scope.
struct CallScope {
    bool& flag;
    explicit CallScope(bool& f) : flag(f) { flag = true; }
    ~CallScope() { flag = false; }
    CallScope(const CallScope&) = delete;
    CallScope& operator=(const CallScope&) = delete;
};

// Owner of one process-wide thunk: the id of the pool that bound it and that pool's slot.
struct GlobalEntry {
    std::atomic<uint64_t> owner_pool_id{0};
    size_t local_slot = 0;
};

}  // namespace detail

// Pure classifier for a P/Invoke method. impl_flags is the MethodImpl flags
// word, ret_mono_type and param_mono_types are MonoTypeEnum values, and the
// byref arrays carry the ECMA-335 by-ref bit for each position.
inline ClassifyResult classify_pinvoke(uint16_t impl_flags, uint8_t ret_mono_type, bool ret_byref,
                                       const uint8_t* param_mono_types, const bool* param_byref,
                                       size_t param_count) {
    const auto reject = [](std::string why) {
        ClassifyResult r;
        r.reason = std::move(why);
        return r;
    };

    Signature sig;
    switch (impl_flags & 0x0700u) {
    case 0x0100u:  // Winapi
    case 0x0300u:  // StdCall
        sig.conv = CallConv::Stdcall;
        break;
    case 0x0200u:  // Cdecl
        sig.conv = CallConv::Cdecl;
        break;
    default:
        return reject("unsupported calling convention (only Winapi, StdCall and Cdecl)");
    }

    const unsigned charset = impl_flags & 0x0006u;
    const bool string_ok = charset == 0x0000u || charset == 0x0002u;  // NotSpec or Ansi

    if (param_count > kMaxParams) return reject("more than 8 parameters unsupported");
    if (param_count > 0 && (!param_mono_types || !param_byref)) {
        return reject("parameter descriptors missing");
    }
    sig.argc = static_cast<uint8_t>(param_count);
    for (size_t i = 0; i < param_count; ++i) {
        if (param_byref[i]) return reject("by-ref parameter unsupported");
        if (!detail::map_param(param_mono_types[i], string_ok, sig.args[i])) {
            if (param_mono_types[i] == kMonoString) {
                return reject("string parameter requires ANSI or NotSpec charset");
            }
            return reject("unsupported parameter type " +
                          std::to_string(static_cast<unsigned>(param_mono_types[i])));
        }
    }

    if (ret_byref) return reject("by-ref return unsupported");
    // Pointer returns (PTR, I, U) stay rejected: a guest 32-bit address is not a valid host pointer.
    switch (ret_mono_type) {
    case kMonoVoid:
        sig.ret = RetKind::Void;
        break;
    case kMonoI1:
        sig.ret = RetKind::I8;
        break;
    case kMonoU1:
        sig.ret = RetKind::U8;
        break;
    case kMonoI2:
        sig.ret = RetKind::I16;
        break;
    case kMonoU2:
    case kMonoChar:
        sig.ret = RetKind::U16;
        break;
    // BOOLEAN stays 32-bit: P/Invoke marshals bool as a 4-byte Win32 BOOL.
    case kMonoBoolean:
    case kMonoI4:
    case kMonoU4:
        sig.ret = RetKind::I32;
        break;
    case kMonoI8:
    case kMonoU8:
        sig.ret = RetKind::I64;
        break;
    case kMonoString:
        return reject("string return unsupported");
    default:
        return reject("unsupported return type " + std::to_string(static_cast<unsigned>(ret_mono_type)));
    }

    ClassifyResult out;
    out.ok = true;
    out.sig = sig;
    return out;
}

// Up to kMaxSlots thunks per pool, drawn from the process-wide table. Thunk
// indices are never reused, so a thunk left behind by a destroyed pool is
// refused rather than routed to a later pool. deactivate() and destruction
// wait for thunk calls that are already running on other threads, so the pool is
// never torn down under a call. A call that arrives after deactivate() is refused.
// They must not run from inside a thunk call (that would wait on itself): such a
// deactivate() logs a note and returns without deactivating.
class ThunkPool {
public:
    using ThunkFn = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t,
                                 uint64_t, uint64_t, uint64_t, uint64_t);

    struct Backend {
        std::function<bool(uint32_t fn, CallConv conv, const uint32_t* args, size_t argc,
                           uint32_t& eax, uint32_t& edx, std::string& fault)>
            call;
        std::function<bool(const char* data, size_t bytes, uint32_t& guest_addr)> alloc_scratch;
        std::function<void()> reset_scratch;
        std::function<void(const std::string&)> log;
    };

    explicit ThunkPool(Backend backend)
        : backend_(std::move(backend)), pool_id_(next_pool_id_.fetch_add(1) + 1) {}
    ~ThunkPool() { deactivate(); }
    ThunkPool(const ThunkPool&) = delete;
    ThunkPool& operator=(const ThunkPool&) = delete;

    // Returns false, leaving the current pool active, when another pool holds the slot.
    bool activate() {
        {
            std::lock_guard<std::mutex> lock(active_mutex_);
            ThunkPool* expected = nullptr;
            if (active_.compare_exchange_strong(expected, this, std::memory_order_acq_rel)) return true;
            if (expected == this) return true;
        }
        note("mono pinvoke x86: refusing activation while another pool is active");
        return false;
    }

    // Stops new thunk calls, then waits until every call already inside this pool has returned.
    void deactivate() {
        if (in_dispatch_) {
            note("mono pinvoke x86: refusing to deactivate during a thunk call");
            return;
        }
        std::unique_lock<std::mutex> lock(active_mutex_);
        ThunkPool* self = this;
        active_.compare_exchange_strong(self, nullptr, std::memory_order_acq_rel);
        active_cv_.wait(lock, [this] { return in_flight_ == 0; });
    }

    ThunkFn bind(const std::string& dll, const std::string& symbol, uint32_t guest_fn,
                 const Signature& sig, size_t* out_slot = nullptr) {
        if (in_dispatch_) {
            note("mono pinvoke x86: refusing bind during a thunk call");
            return nullptr;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        if (broken_) {
            note("mono pinvoke x86: refusing bind after a guest fault");
            return nullptr;
        }
        const std::string key = detail::ascii_lower(dll);
        const std::string where = key + "!" + symbol;
        if (guest_fn == 0) {
            note("mono pinvoke x86: refusing " + where + ": null guest address");
            return nullptr;
        }
        if (static_cast<size_t>(sig.argc) > kMaxParams) {
            note("mono pinvoke x86: refusing " + where + ": more than 8 arguments");
            return nullptr;
        }
        for (size_t i = 0; i < slots_.size(); ++i) {
            const Slot& s = slots_[i];
            if (s.dll != key || s.symbol != symbol) continue;
            if (s.guest_fn != guest_fn || !detail::same_signature(s.sig, sig)) {
                note("mono pinvoke x86: refusing " + where + ": conflicting binding");
                return nullptr;
            }
            if (out_slot) *out_slot = i;
            return table()[s.global];
        }
        if (slots_.size() >= kMaxSlots) {
            if (!exhausted_logged_) {
                exhausted_logged_ = true;
                note("mono pinvoke x86: thunk slots exhausted at " + std::to_string(kMaxSlots));
            }
            return nullptr;
        }
        size_t global = kGlobalThunks;
        bool exhausted_now = false;
        {
            std::lock_guard<std::mutex> global_lock(global_mutex_);
            if (next_global_ < kGlobalThunks) {
                global = next_global_++;
            } else {
                exhausted_now = !global_exhausted_logged_;
                global_exhausted_logged_ = true;
            }
        }
        if (global >= kGlobalThunks) {
            if (exhausted_now) {
                note("mono pinvoke x86: global thunk table exhausted at " + std::to_string(kGlobalThunks));
            }
            return nullptr;
        }
        const size_t local = slots_.size();
        slots_.push_back(Slot{key, symbol, guest_fn, sig, global});
        globals_[global].local_slot = local;
        globals_[global].owner_pool_id.store(pool_id_, std::memory_order_release);
        if (out_slot) *out_slot = local;
        return table()[global];
    }

    uint64_t dispatch(size_t slot, const std::array<uint64_t, kMaxParams>& raw) {
        if (in_dispatch_) {
            note("mono pinvoke x86: refusing re-entrant thunk call");
            return 0;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        if (broken_ || slot >= slots_.size() || !backend_.call) return 0;

        const Slot& s = slots_[slot];
        const std::string where = s.dll + "!" + s.symbol;
        detail::CallScope in_call(in_dispatch_);
        ScratchScope scratch(backend_, broken_);
        const size_t argc = static_cast<size_t>(s.sig.argc);
        uint32_t args[kMaxParams] = {};
        for (size_t i = 0; i < argc; ++i) {
            const uint64_t value = raw[i];
            switch (s.sig.args[i]) {
            case ArgKind::I32:
                args[i] = static_cast<uint32_t>(value);
                break;
            case ArgKind::Ptr32Opaque:
                if ((value >> 32) != 0) {
                    note("mono pinvoke x86: refusing " + where + ": pointer argument above 32 bits");
                    return 0;
                }
                args[i] = static_cast<uint32_t>(value);
                break;
            case ArgKind::AnsiStr: {
                if (value == 0) break;
                const char* text = reinterpret_cast<const char*>(static_cast<uintptr_t>(value));
                const size_t len = strnlen(text, kMaxAnsiBytes);
                if (len == kMaxAnsiBytes) {
                    note("mono pinvoke x86: refusing " + where + ": ANSI argument has no NUL within limit");
                    return 0;
                }
                scratch.used = true;
                bool copied = false;
                try {
                    copied = backend_.alloc_scratch && backend_.alloc_scratch(text, len + 1, args[i]);
                } catch (...) {
                    broken_ = true;
                    note("mono pinvoke x86: " + where + " ANSI copy threw");
                    return 0;
                }
                if (!copied) {
                    note("mono pinvoke x86: refusing " + where + ": ANSI argument could not be copied");
                    return 0;
                }
                break;
            }
            }
        }

        uint32_t eax = 0;
        uint32_t edx = 0;
        std::string fault;
        bool returned = false;
        try {
            returned = backend_.call(s.guest_fn, s.sig.conv, args, argc, eax, edx, fault);
        } catch (...) {
            broken_ = true;
            note("mono pinvoke x86: " + where + " backend threw");
            return 0;
        }
        if (!returned) {
            broken_ = true;
            note("mono pinvoke x86: " + where + " fault: " + fault);
            return 0;
        }
        switch (s.sig.ret) {
        case RetKind::Void:
            return 0;
        case RetKind::I8:
            return static_cast<uint64_t>(static_cast<int64_t>(static_cast<int8_t>(eax)));
        case RetKind::U8:
            return static_cast<uint8_t>(eax);
        case RetKind::I16:
            return static_cast<uint64_t>(static_cast<int64_t>(static_cast<int16_t>(eax)));
        case RetKind::U16:
            return static_cast<uint16_t>(eax);
        case RetKind::I32:
            return eax;
        case RetKind::I64:
            return (static_cast<uint64_t>(edx) << 32) | eax;
        }
        return 0;
    }

private:
    struct Slot {
        std::string dll;
        std::string symbol;
        uint32_t guest_fn;
        Signature sig;
        size_t global;
    };

    // Resets the scratch arena when a call that copied strings leaves scope.
    struct ScratchScope {
        const Backend& backend;
        std::atomic<bool>& broken;
        bool used = false;
        ScratchScope(const Backend& b, std::atomic<bool>& latch) : backend(b), broken(latch) {}
        ~ScratchScope() {
            if (!used || !backend.reset_scratch) return;
            try {
                backend.reset_scratch();
            } catch (...) {
                broken = true;
            }
        }
        ScratchScope(const ScratchScope&) = delete;
        ScratchScope& operator=(const ScratchScope&) = delete;
    };

    void note(const std::string& message) const {
        if (backend_.log) backend_.log(message);
    }

    template <size_t I>
    static uint64_t thunk(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7) {
        try {
            return active_dispatch(I, {{a0, a1, a2, a3, a4, a5, a6, a7}});
        } catch (...) {
            contain_thunk_exception();
            return 0;
        }
    }

    template <size_t... I>
    static std::array<ThunkFn, kGlobalThunks> make_table(std::index_sequence<I...>) {
        return {{&thunk<I>...}};
    }

    static const std::array<ThunkFn, kGlobalThunks>& table() {
        static const std::array<ThunkFn, kGlobalThunks> entries =
            make_table(std::make_index_sequence<kGlobalThunks>{});
        return entries;
    }

    // Last-resort containment for a C++ exception that reached a thunk boundary.
    // The lock keeps an active pool alive here: deactivate() needs it to clear active_ before any teardown.
    static void contain_thunk_exception() noexcept {
        try {
            std::lock_guard<std::mutex> lock(active_mutex_);
            ThunkPool* pool = active_.load(std::memory_order_acquire);
            if (!pool) return;
            pool->broken_ = true;
            pool->note("mono pinvoke x86: exception contained at thunk boundary");
        } catch (...) {
        }
    }

    // Counts a call as in flight for as long as it runs inside the pool. deactivate() waits for the count to reach 0.
    struct InFlight {
        ThunkPool* pool;
        explicit InFlight(ThunkPool* p) : pool(p) {}
        ~InFlight() {
            std::lock_guard<std::mutex> lock(active_mutex_);
            if (--pool->in_flight_ == 0) active_cv_.notify_all();
        }
        InFlight(const InFlight&) = delete;
        InFlight& operator=(const InFlight&) = delete;
    };

    static uint64_t active_dispatch(size_t global_index, const std::array<uint64_t, kMaxParams>& raw) {
        ThunkPool* pool = nullptr;
        {
            std::lock_guard<std::mutex> lock(active_mutex_);
            pool = active_.load(std::memory_order_acquire);
            if (!pool) return 0;
            ++pool->in_flight_;
        }
        const InFlight in_flight(pool);
        const detail::GlobalEntry& entry = globals_[global_index];
        if (entry.owner_pool_id.load(std::memory_order_acquire) != pool->pool_id_) {
            pool->note("mono pinvoke x86: stale thunk refused");
            return 0;
        }
        return pool->dispatch(entry.local_slot, raw);
    }

    static inline std::atomic<ThunkPool*> active_{nullptr};
    static inline std::mutex active_mutex_;  // guards active_ changes and every pool's in_flight_
    static inline std::condition_variable active_cv_;
    static inline std::atomic<uint64_t> next_pool_id_{0};
    static inline std::mutex global_mutex_;
    static inline size_t next_global_ = 0;
    static inline bool global_exhausted_logged_ = false;
    static inline std::array<detail::GlobalEntry, kGlobalThunks> globals_{};
    static inline thread_local bool in_dispatch_ = false;

    Backend backend_;
    const uint64_t pool_id_;
    std::mutex mutex_;
    std::vector<Slot> slots_;
    std::atomic<bool> broken_{false};
    uint32_t in_flight_ = 0;  // guarded by active_mutex_
    bool exhausted_logged_ = false;
};

}  // namespace mono_pinvoke_x86
