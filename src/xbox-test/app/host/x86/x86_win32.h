// SPDX-License-Identifier: GPL-3.0-or-later
// Explicit allowlist of Win32/CRT imports the x86 core can serve today, with
// hand-written checked marshallers (every guest pointer goes through Memory, so a
// bad pointer is a Fault, never a host access). Milestone 1 surface only: a
// handful of kernel32 calls and two cdecl msvcrt calls, one of which calls back
// into guest code. Generated thunks for the wider surface come later (see plan).
#pragma once
#include <algorithm>
#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <thread>
#include <utility>
#include <vector>
#include "../../../uwph/user32/raw_input.h"
#include "x86_pe.h"
#include "x86_gl_generated.h"
#include "x86com.h"
namespace x86 {
// Win32 x86 (32-bit) RawInput ABI structures.
struct RawInputDevice32 {
    uint16_t usUsagePage;
    uint16_t usUsage;
    uint32_t dwFlags;
    uint32_t hwndTarget;
};
static_assert(sizeof(RawInputDevice32) == 12, "RAWINPUTDEVICE x86 layout");
static_assert(offsetof(RawInputDevice32, usUsagePage) == 0 &&
              offsetof(RawInputDevice32, usUsage) == 2 &&
              offsetof(RawInputDevice32, dwFlags) == 4 &&
              offsetof(RawInputDevice32, hwndTarget) == 8,
              "RAWINPUTDEVICE x86 offsets");

struct RawInputDeviceList32 {
    uint32_t hDevice;
    uint32_t dwType;
};
static_assert(sizeof(RawInputDeviceList32) == 8, "RAWINPUTDEVICELIST x86 layout");
static_assert(offsetof(RawInputDeviceList32, hDevice) == 0 &&
              offsetof(RawInputDeviceList32, dwType) == 4,
              "RAWINPUTDEVICELIST x86 offsets");

struct RawInputHeader32 {
    uint32_t dwType;
    uint32_t dwSize;
    uint32_t hDevice;
    uint32_t wParam;
};
static_assert(sizeof(RawInputHeader32) == 16, "RAWINPUTHEADER x86 layout");
static_assert(offsetof(RawInputHeader32, dwType) == 0 &&
              offsetof(RawInputHeader32, dwSize) == 4 &&
              offsetof(RawInputHeader32, hDevice) == 8 &&
              offsetof(RawInputHeader32, wParam) == 12,
              "RAWINPUTHEADER x86 offsets");

struct RawHidHeader32 {
    uint32_t dwSizeHid;
    uint32_t dwCount;
};
static_assert(sizeof(RawHidHeader32) == 8, "RAWHID header x86 layout");

struct RidDeviceInfoHid32 {
    uint32_t dwVendorId;
    uint32_t dwProductId;
    uint32_t dwVersionNumber;
    uint16_t usUsagePage;
    uint16_t usUsage;
};
static_assert(sizeof(RidDeviceInfoHid32) == 16, "RID_DEVICE_INFO_HID x86 layout");

struct RidDeviceInfo32 {
    uint32_t cbSize;
    uint32_t dwType;
    union {
        u32c_raw_input::RidDeviceInfoMouse mouse;
        u32c_raw_input::RidDeviceInfoKeyboard keyboard;
        RidDeviceInfoHid32 hid;
    };
};
static_assert(sizeof(RidDeviceInfo32) == 32, "RID_DEVICE_INFO x86 layout");

inline constexpr uint32_t raw_input_struct_size_32 = 40; // sizeof(RAWINPUT) on 32-bit x86 (16 + 24)
inline constexpr uint32_t raw_mouse_packet_size_32 = sizeof(RawInputHeader32) + sizeof(u32c_raw_input::RawMouse);
inline constexpr uint32_t raw_keyboard_packet_size_32 = sizeof(RawInputHeader32) + sizeof(u32c_raw_input::RawKeyboard);
static_assert(raw_mouse_packet_size_32 == 40 && raw_keyboard_packet_size_32 == 32, "RAWINPUT x86 packet sizes");

// Bounds-checked walk of a PE32 resource directory in guest memory. Offsets are relative to the resource
// root; every table, name, data entry and payload is checked against the directory size (IMAGE_DATA_DIRECTORY
// Size), the image size and the guest page permissions in 64-bit arithmetic, so a malformed image fails
// closed: no guest fault, and no 32-bit wrap past 4 GiB.
struct PeResources {
    Memory& mem;
    uint32_t base = 0;
    uint64_t rva = 0, size = 0, image = 0;
    bool ok = false;
    PeResources(Memory& m, uint32_t module) : mem(m), base(module) {
        if (!base || uint64_t(base) + 0x40 > 0x100000000ull || !mem.range_accessible(base, 0x40, PROT_R)) return;
        const uint64_t nt = uint64_t(base) + mem.r32(base + 0x3c);
        if (nt + 24 + 120 > 0x100000000ull || !mem.range_accessible(uint32_t(nt), 24 + 120, PROT_R)) return;
        if (mem.r32(uint32_t(nt)) != 0x00004550u) return;
        const uint32_t opt = uint32_t(nt) + 24;
        if (mem.r32(opt + 92) <= 2) return;  // NumberOfRvaAndSizes: no resource directory entry
        image = mem.r32(opt + 56); rva = mem.r32(opt + 112); size = mem.r32(opt + 116);
        ok = rva && size && image && rva + size <= image;
    }
    bool span(uint64_t rel, uint64_t n) const {
        if (!ok || rel + n > size || uint64_t(base) + rva + rel + n > 0x100000000ull) return false;
        return mem.range_accessible(uint32_t(uint64_t(base) + rva + rel), uint32_t(n), PROT_R);
    }
    bool get16(uint64_t rel, uint32_t& v) { if (!span(rel, 2)) return false; v = mem.r(uint32_t(uint64_t(base) + rva + rel), 2); return true; }
    bool get32(uint64_t rel, uint32_t& v) { if (!span(rel, 4)) return false; v = mem.r32(uint32_t(uint64_t(base) + rva + rel)); return true; }
    // A directory: its 16-byte header and the whole entry table (named entries first, then ID entries).
    bool table(uint64_t dir, uint32_t& named, uint32_t& ids) {
        if (!get16(dir + 12, named) || !get16(dir + 14, ids)) return false;
        return span(dir, 16 + (uint64_t(named) + ids) * 8);
    }
    // Offset of the entry for `id` (or the named entry equal to `wanted` when `by_name`); 0 when absent or malformed.
    uint64_t find(uint64_t dir, bool by_name, uint32_t id, const std::string& wanted) {
        uint32_t named = 0, ids = 0;
        if (!table(dir, named, ids)) return 0;
        for (uint32_t i = 0; i < named + ids; ++i) {
            const uint64_t e = dir + 16 + uint64_t(i) * 8; uint32_t key = 0;
            if (!get32(e, key)) return 0;
            if (by_name) {
                if (!(key & 0x80000000u)) continue;
                const uint64_t at = key & 0x7fffffffu; uint32_t len = 0;
                if (!get16(at, len) || !span(at, 2 + uint64_t(len) * 2)) return 0;
                std::string found; for (uint32_t j = 0; j < len; ++j) { uint32_t ch = 0; get16(at + 2 + uint64_t(j) * 2, ch); found.push_back(char(ch)); }
                if (found == wanted) return e;
            } else if (!(key & 0x80000000u) && key == id) return e;
        }
        return 0;
    }
    bool subdir(uint64_t entry, uint64_t& dir) {
        uint32_t v = 0; if (!get32(entry + 4, v) || !(v & 0x80000000u)) return false;
        dir = v & 0x7fffffffu; return true;
    }
    // The data entry a leaf entry points at, with its payload range checked against the image and guest memory.
    bool leaf(uint64_t entry, uint32_t& data, uint32_t& n) {
        uint32_t v = 0, data_rva = 0;
        if (!get32(entry + 4, v) || (v & 0x80000000u) || !get32(v, data_rva) || !get32(uint64_t(v) + 4, n)) return false;
        if (uint64_t(data_rva) + n > image || uint64_t(base) + data_rva + n > 0x100000000ull) return false;
        if (!mem.range_accessible(base + data_rva, n, PROT_R)) return false;
        data = base + data_rva; return true;
    }
};

// Host-side D3D11 creation request: the bridge fills the inputs, the host
// factory fills the out pointers (host COM references the bridge then wraps).
struct D3D11CreateArgs {
    uint32_t driver = 0, flags = 0, sdk = 0;
    std::vector<uint32_t> levels;
    const void* swapchain_desc = nullptr;   // host DXGI_SWAP_CHAIN_DESC, or null for CreateDevice
    void* adapter = nullptr;                // host IDXGIAdapter the guest passed (a bridged proxy's object), or null for the default
    void* swapchain = nullptr; void* device = nullptr; void* context = nullptr;
    uint32_t feature_level = 0;
};
// Maps each OpenGL 4.6 buffer binding target to its glGetIntegerv binding query enum (0 if unknown).
inline uint32_t gl_buffer_binding_pname(uint32_t target) {
    switch (target) {
        case 0x8892u: return 0x8894u; // GL_ARRAY_BUFFER -> GL_ARRAY_BUFFER_BINDING
        case 0x8893u: return 0x8895u; // GL_ELEMENT_ARRAY_BUFFER -> GL_ELEMENT_ARRAY_BUFFER_BINDING
        case 0x88EBu: return 0x88EDu; // GL_PIXEL_PACK_BUFFER -> GL_PIXEL_PACK_BUFFER_BINDING
        case 0x88ECu: return 0x88EFu; // GL_PIXEL_UNPACK_BUFFER -> GL_PIXEL_UNPACK_BUFFER_BINDING
        case 0x8A11u: return 0x8A28u; // GL_UNIFORM_BUFFER -> GL_UNIFORM_BUFFER_BINDING
        case 0x8C8Eu: return 0x8C8Fu; // GL_TRANSFORM_FEEDBACK_BUFFER -> GL_TRANSFORM_FEEDBACK_BUFFER_BINDING
        case 0x8F36u: return 0x8F36u; // GL_COPY_READ_BUFFER -> GL_COPY_READ_BUFFER_BINDING
        case 0x8F37u: return 0x8F37u; // GL_COPY_WRITE_BUFFER -> GL_COPY_WRITE_BUFFER_BINDING
        case 0x8C2Au: return 0x8C2Au; // GL_TEXTURE_BUFFER -> GL_TEXTURE_BUFFER_BINDING
        case 0x8F3Fu: return 0x8F43u; // GL_DRAW_INDIRECT_BUFFER -> GL_DRAW_INDIRECT_BUFFER_BINDING
        case 0x92C0u: return 0x92C1u; // GL_ATOMIC_COUNTER_BUFFER -> GL_ATOMIC_COUNTER_BUFFER_BINDING
        case 0x90D2u: return 0x90D3u; // GL_SHADER_STORAGE_BUFFER -> GL_SHADER_STORAGE_BUFFER_BINDING
        case 0x90EEu: return 0x90EFu; // GL_DISPATCH_INDIRECT_BUFFER -> GL_DISPATCH_INDIRECT_BUFFER_BINDING
        case 0x9192u: return 0x9193u; // GL_QUERY_BUFFER -> GL_QUERY_BUFFER_BINDING
        case 0x80EEu: return 0x80EFu; // GL_PARAMETER_BUFFER -> GL_PARAMETER_BUFFER_BINDING
        default: return 0u;
    }
}
inline bool gl_is_indexed_buffer_target(uint32_t target) {
    return target == 0x8A11u || target == 0x8C8Eu || target == 0x90D2u || target == 0x92C0u;
}
template <class GetIntegerv>
inline bool gl_verify_host_binding(GetIntegerv&& get_integerv, uint32_t pname, uint32_t expected) {
    if (!pname) return false;
    int bound = expected ? 0 : 1;
    get_integerv(pname, &bound);
    return uint32_t(bound) == expected;
}
// Preserves pending host GL errors across internal error-checked calls (such as glBufferSubData
// during writable unmap) so guest glGetError() sees every prior error in FIFO order per context.
struct GlErrorQueue {
    std::map<uintptr_t, std::vector<uint32_t>> pending;
    template <class GetErr>
    void stash(uintptr_t ctx, GetErr&& get_error) {
        auto& q = pending[ctx];
        for (unsigned i = 0; i < 16; ++i) {
            const uint32_t err = get_error();
            if (!err) break;
            if (q.size() < 64) q.push_back(err);
        }
    }
    template <class GetErr>
    uint32_t pop(uintptr_t ctx, GetErr&& get_error) {
        auto it = pending.find(ctx);
        if (it != pending.end() && !it->second.empty()) {
            const uint32_t err = it->second.front();
            it->second.erase(it->second.begin());
            return err;
        }
        return get_error();
    }
    void erase(uintptr_t ctx) { pending.erase(ctx); }
};
struct Host {
    enum class NlsOperation { IsValidCodePage, GetCPInfo, MultiByteToWideChar, WideCharToMultiByte,
        GetStringTypeA, GetStringTypeW, GetStringTypeExW, GetLocaleInfoA, GetLocaleInfoW, GetLocaleInfoEx, GetUserDefaultLocaleName,
        LCMapStringW, LCMapStringEx, CompareStringW, CompareStringEx, FoldStringW, GetUserGeoID,
        LocaleNameToLCID, LCIDToLocaleName, IsValidLocaleName, LCMapStringA, CompareStringA };
    struct NlsRequest {
        NlsOperation operation;
        uint32_t code_page = 0, flags = 0, output_capacity = 0, locale = 0, type = 0;
        int32_t input_length = 0, input2_length = 0;
        bool input_null = false, input2_null = false, locale_name_null = false, output_null = true, wants_used_default = false;
        std::u16string locale_name;
        std::vector<uint8_t> input, input2, default_char;
    };
    struct NlsResponse {
        uint32_t result = 0, last_error = 0;
        bool used_default = false;
        std::vector<uint8_t> output;
    };
    struct SocketCall {
        enum class Kind {
            Startup, Cleanup, LastError,
            Socket, CloseSocket, Bind, Connect, Listen, Accept, Shutdown,
            Send, Recv, SendTo, RecvFrom,
            SetSockOpt, GetSockOpt, IoctlSocket,
            GetSockName, GetPeerName, GetHostName, Select,
            InetNtoa, GetHostByName, GetHostByAddr
        } kind;
        uint16_t version = 0;
        uintptr_t socket = ~uintptr_t(0);
        uint32_t args[4]{};
        bool has_addr = false, has_timeout = false, supported = false;
        int32_t timeout_sec = 0, timeout_usec = 0;
        std::string name;
        std::vector<uint8_t> addr, data;
        std::vector<uintptr_t> read_fds, write_fds, except_fds;
        int16_t host_addrtype = 0, host_length = 0;
        std::vector<std::string> host_aliases;
        std::vector<std::vector<uint8_t>> host_addrs;
        int result = 0;
        uint32_t last_error = 0;  // host Winsock error on failure; written to the guest TEB like other host routes
    };
    struct FileCall {
        enum class Kind { CreateA, CreateW, Close, Read, Write, Size, Time, AttributesA, Seek, SeekEx, End, TimeConvert, TimeLocal, CreateDirectoryW, RemoveDirectoryA, RemoveDirectoryW, GetCurrentDirectoryA, GetCurrentDirectoryW, SetCurrentDirectoryA, SetCurrentDirectoryW, FindFirstA, FindFirstW, FindFirstExA, FindFirstExW, FindNextA, FindNextW, FindClose, SetTime, SetAttributesW, Copy, Move, Lock, Unlock, TempPathW, TempFileNameW, DiskFreeW, DiskFreeExA, DiskFreeExW, DriveTypeW } kind;
        enum class Operation { None, CreateDirectoryA, DeleteA, DeleteW, SystemToFileTime, SystemToTzLocal, CopyFileA, CopyFileW, MoveFileA, MoveFileExA, MoveFileExW } operation = Operation::None;
        std::string path_a, path2_a; std::u16string path_w, path2_w;
        uint64_t handle = 0, template_handle = 0, value = 0; int64_t distance = 0, position = 0; uint32_t method = 0, args[5]{}, error = 0; bool succeeded = false;
        std::vector<uint8_t> data;
        explicit FileCall(Kind k) : kind(k) {}
    };
    struct LocaleCall {
        bool date = false, has_system_time = false, has_format = false, has_output_buffer = false;
        uint32_t locale = 0, flags = 0;
        uint16_t system_time[8]{};
        std::u16string format;
        int32_t buffer_chars = 0, result = 0;
        uint32_t error = 0;
        std::vector<uint8_t> data;
        bool succeeded = false;
    };
    struct GlCall {
        struct PointerBuffer { uint32_t guest_address = 0; unsigned arg_slot = 0; bool output = false; std::vector<uint8_t> bytes; };
        std::string name;
        std::vector<uintptr_t> args;
        std::vector<GlArgKind> arg_kinds;
        std::vector<unsigned> arg_slots;
        unsigned short signature = 65535;
        GlReturnKind return_kind = GlReturnKind::Void;
        std::vector<PointerBuffer> pointers;
        std::vector<std::vector<uint8_t>> shader_sources;
        std::vector<int32_t> shader_lengths;
        std::vector<uint8_t> input, output;
        uintptr_t result = 0;
        uint32_t last_error = 0;
        uint32_t buffer = 0; // guest buffer id the call expects bound to its target (map/unmap)
        bool gap = false;
        bool rejected = false; // host GL raised an error for a bind call; shadow state must not change
    };
    struct WindowCreate {
        std::u16string class_name, title;
        uint32_t ex_style = 0, style = 0, x = 0, y = 0, width = 0, height = 0;
        uintptr_t parent = 0, menu = 0, instance = 0;
    };
    struct WindowCall {
        std::string name;
        uintptr_t args[8]{};
        std::vector<uint8_t> input, output;
        uintptr_t result = 0;
        bool supported = false;
        uint32_t last_error = 0;   // host GetLastError() after a RawInput call; written to the guest TEB on failure
        uintptr_t raw_lparam = 0;  // full-width lParam of a WM_INPUT message (an HRAWINPUT is a native pointer-sized handle)
    };
    struct XInputCall {
        enum class Kind { GetState, GetStateEx, SetState, GetCapabilities, GetCapabilitiesEx, Enable, GetBatteryInformation, GetKeystroke } kind;
        uint32_t index = 0, flags = 0, device_type = 0, reserved = 0;
        std::vector<uint8_t> input, output;
        uint32_t result = 1167; // ERROR_DEVICE_NOT_CONNECTED until a host explicitly supplies the slot
    };
    struct WindowRect { int32_t left = 0, top = 0, right = 0, bottom = 0; };
    struct Timer { uint32_t hwnd = 0, id = 0, interval = 1, proc = 0; uint64_t due = 0; bool pending = false; };
    struct RegistryCall {
        enum class Kind { Open, Create, Query, Set, DeleteValue, DeleteKey, EnumKey, EnumValue, Close } kind;
        uintptr_t handle = 0, result_handle = 0;
        uint32_t root = 0, index = 0, options = 0, access = 0, type = 0, disposition = 0;
        bool ansi = false;
        std::u16string subkey, name, class_name;
        std::vector<uint8_t> data;
        uint32_t status = 120;
    };
    struct GlMap { uint32_t address = 0, size = 0, buffer = 0; uintptr_t offset = 0; bool writable = false; };
    std::string out, err;                         // captured stdout/stderr bytes
    std::function<void(const std::string&)> tee;  // optional live sink
    std::function<void(const std::string&)> diag; // optional PE32 lifecycle lines (milestones, heartbeats); not guest output
    std::string app_root;  // the app's directory in UTF-8, no trailing separator (configure() sets it from the host exe directory); empty = unknown
    std::function<NlsResponse(const NlsRequest&)> nls_call;
    std::function<void(FileCall&)> file_call;     // Play's native kernel32 file layer
    std::function<void(RegistryCall&)> registry_call; // Play's persistent guest registry
    // Groups the registry writes between Begin and Commit or Rollback into one transaction (nests by depth). Each call
    // returns false when the batch could not open or did not commit, and every Begin is matched by a Commit or Rollback
    // even when it returned false. Unset: writes are applied one at a time.
    enum class RegistryBatch { Begin, Commit, Rollback };
    std::function<bool(RegistryBatch)> registry_batch;
    std::function<bool()> host_exiting;
    std::function<bool(uint8_t*, uint32_t)> random_bytes;
    std::function<bool(const char*, const std::u16string&)> destructive_file_guard;
    std::function<void(SocketCall&)> socket_call;
    std::function<uint64_t()> tick_count;          // same monotonic millisecond source for the guest tick APIs
    std::function<void(LocaleCall&)> locale_call; // Play's native kernel32 locale formatter
    std::function<void(GlCall&)> gl_call;
    std::function<bool(const std::u16string&)> register_window_class;
    std::function<bool(const std::u16string&)> unregister_window_class;
    std::function<bool(int, int&)> system_metrics;
    std::function<uintptr_t(const WindowCreate&)> create_window;
    std::function<bool(WindowRect&, uint32_t, bool, uint32_t)> adjust_window_rect;
    std::function<bool(uintptr_t, WindowRect&)> get_client_rect;
    std::function<bool(uintptr_t, int32_t&, int32_t&, bool)> map_window_point;
    std::function<bool(uintptr_t)> destroy_window;
    std::function<bool(uint32_t)> menu_exists;
    std::function<void(uint32_t)> menu_destroy;
    std::function<intptr_t(uintptr_t, int, bool)> get_window_long;
    std::function<intptr_t(uintptr_t, int, intptr_t, bool)> set_window_long;
    std::function<uintptr_t(uintptr_t)> get_dc;
    std::function<bool(uintptr_t, uintptr_t)> release_dc;
    std::function<void(WindowCall&)> window_call;
    std::function<void(XInputCall&)> xinput_call;
    std::function<void(const std::string&)> route_trace;
    std::map<uint32_t, uintptr_t> window_handles, dc_handles, gl_contexts, user_handles;
    std::map<uint32_t, uint32_t> window_threads;  // guest window token -> guest thread id that created it
    struct WindowMeta { std::u16string class_name, title; bool child = false; uint32_t owner = 0, menu = 0; };
    std::map<uint32_t, WindowMeta> window_meta;
    // Headless modal dialogs (x86_dialog_headless.h): a dialog and its controls are tokens from 0xDB000000, never native windows.
    struct HeadlessCtl {
        uint32_t dlg = 0; int32_t id = 0; std::u16string cls, text; uint32_t style = 0, check = 0; int32_t pos = 0;
        std::vector<std::pair<std::u16string, uint32_t>> items; int32_t cursel = -1;  // list and combo strings with their item data
    };
    struct HeadlessDlg { uint32_t proc = 0, param = 0; bool ended = false; int32_t result = 0; std::u16string title; std::vector<uint32_t> ctls; };
    std::map<uint32_t, HeadlessDlg> headless_dlgs;
    std::map<uint32_t, HeadlessCtl> headless_ctls;
    uint32_t next_headless_token = 0xDB000000u;
    struct ThreadMessage { uint32_t thread = 0, message = 0, wp = 0, lp = 0, time = 0; bool seen = false; };  // seen: reported by PeekMessage(PM_NOREMOVE)
    std::map<uint32_t, std::deque<ThreadMessage>> thread_messages;
    static constexpr size_t thread_message_quota = 10000;  // posted messages per thread queue (Windows: 10000)
    std::set<uint32_t> known_thread_ids;                    // guest thread ids a thread message may be posted to
    std::function<bool(uint32_t)> thread_exists;            // the guest's own thread table, when it keeps one
    // Thread-local WH_GETMESSAGE hooks (SetWindowsHookEx idHook 3), the only hook kind the guest can run: GetMessage and
    // PeekMessage call the newest hook, and CallNextHookEx walks the older ones. A thread runs one chain at a time, so a
    // message fetched from inside a hook is not hooked again, and a hook removed mid-chain is skipped.
    struct MsgHook { uint32_t handle = 0, proc = 0, thread = 0; };
    struct MsgHookFrame { uint32_t wp = 0, lp = 0; std::vector<uint32_t> chain; size_t pos = 0; };  // chain: handles, newest first
    static constexpr size_t msg_hook_cap = 64;
    std::vector<MsgHook> msg_hooks;                         // install order, oldest first
    std::map<uint32_t, MsgHookFrame> msg_hook_frames;       // calling thread -> chain being run
    uint32_t next_msg_hook = 0;
    static uint32_t hook_thread(Cpu& c) { const uint32_t id = c.fs_base ? c.mem.r32(c.fs_base + 0x24) : 0u; return id ? id : 1u; }
    const MsgHook* find_msg_hook(uint32_t handle) const {
        for (const auto& hook : msg_hooks) if (hook.handle == handle) return &hook;
        return nullptr;
    }
    // Installs a hook for the calling thread and returns its HHOOK, or 0 with `error` set. `unsupported` is the code for a
    // request that is not a hook on this thread (a global hook, another thread), so each route keeps its own fail-closed code.
    uint32_t set_msg_hook(Cpu& c, uint32_t proc, uint32_t thread, uint32_t unsupported, uint32_t& error) {
        if (!proc || !c.mem.range_accessible(proc, 1, PROT_X)) { error = 1427; return 0; }  // ERROR_INVALID_FILTER_PROC
        if (thread != hook_thread(c)) { error = unsupported; return 0; }
        if (msg_hooks.size() >= msg_hook_cap) { error = 8; return 0; }  // ERROR_NOT_ENOUGH_MEMORY
        uint32_t handle;
        do { handle = 0x000A0000u | (++next_msg_hook & 0xffffu); } while (find_msg_hook(handle));
        msg_hooks.push_back({handle, proc, thread});
        return handle;
    }
    bool remove_msg_hook(uint32_t handle) {
        for (auto it = msg_hooks.begin(); it != msg_hooks.end(); ++it) if (it->handle == handle) { msg_hooks.erase(it); return true; }
        return false;
    }
    // Hands a message GetMessage/PeekMessage just wrote at `msg` (a guest MSG) to the calling thread's newest hook.
    void run_msg_hooks(Cpu& c, uint32_t msg, bool remove) {
        const uint32_t tid = hook_thread(c);
        if (msg_hooks.empty() || msg_hook_frames.count(tid)) return;
        MsgHookFrame frame; frame.wp = remove ? 1u : 0u; frame.lp = msg;
        for (auto it = msg_hooks.rbegin(); it != msg_hooks.rend(); ++it) if (it->thread == tid) frame.chain.push_back(it->handle);
        if (frame.chain.empty()) return;
        const uint32_t proc = find_msg_hook(frame.chain[0])->proc;
        msg_hook_frames[tid] = std::move(frame);
        struct Done { std::map<uint32_t, MsgHookFrame>& frames; uint32_t tid; ~Done() { frames.erase(tid); } } done{msg_hook_frames, tid};
        c.call(proc, {0u /* HC_ACTION */, remove ? 1u : 0u, msg});
    }
    // CallNextHookEx: the next older hook that is still installed, or 0 at the end of the chain or outside a hook.
    uint32_t call_next_msg_hook(Cpu& c, uint32_t code, uint32_t wp, uint32_t lp) {
        auto frame = msg_hook_frames.find(hook_thread(c));
        if (frame == msg_hook_frames.end()) return 0;
        const size_t current = frame->second.pos;
        for (size_t i = current + 1; i < frame->second.chain.size(); ++i) {
            const MsgHook* hook = find_msg_hook(frame->second.chain[i]);
            if (!hook) continue;
            const uint32_t proc = hook->proc;
            frame->second.pos = i;
            const uint32_t result = c.call(proc, {code, wp, lp});
            frame->second.pos = current;
            return result;
        }
        return 0;
    }
    // Native 64-bit RawInput handles (hDevice, HRAWINPUT) reach the guest as stable 32-bit tokens. The tables are
    // bounded: the oldest token is retired once `cap` are live.
    struct RawHandleMap {
        uint32_t base = 0, next = 0; size_t cap = 0;
        std::map<uint32_t, uintptr_t> to_native; std::map<uintptr_t, uint32_t> to_guest; std::deque<uint32_t> order;
        RawHandleMap(uint32_t b, size_t c) : base(b), cap(c) {}
        uint32_t guest(uintptr_t native) {
            if (!native) return 0;
            auto it = to_guest.find(native); if (it != to_guest.end()) return it->second;
            while (to_native.size() >= cap && !order.empty()) forget(order.front());
            uint32_t token; do { next = (next + 1) & 0x00ffffffu; token = base | (next ? next : 1u); } while (to_native.count(token));
            to_native[token] = native; to_guest[native] = token; order.push_back(token); return token;
        }
        uintptr_t native(uint32_t token) const { auto it = to_native.find(token); return it == to_native.end() ? 0 : it->second; }
        void forget(uint32_t token) {
            auto it = to_native.find(token); if (it == to_native.end()) return;
            to_guest.erase(it->second); to_native.erase(it); order.erase(std::remove(order.begin(), order.end(), token), order.end());
        }
    };
    RawHandleMap raw_device_handles{0xC4000000u, 256}, raw_input_handles{0xC5000000u, 1024};
    struct RawInputState {
        static constexpr size_t ring_capacity = u32c_raw_input::State::ring_capacity;
        struct VirtualDevice {
            uint32_t handle = 0;
            uint32_t type = 0;
            std::u16string name;
            RidDeviceInfo32 info{};
            std::vector<uint8_t> preparsed_data;
        };
        struct Packet {
            uint32_t handle = 0;
            uint32_t hwnd = 0;
            uint32_t thread = 0;
            bool inBuffer = false;
            RawInputHeader32 header{};
            std::vector<uint8_t> bytes;
        };
        struct TargetResolution {
            bool deliver = false;
            bool noLegacy = false;
            uint32_t target = 0;
            uint32_t rimCode = uint32_t(u32c_raw_input::rim_input);
        };
        std::vector<VirtualDevice> virtual_devices;
        std::vector<RawInputDevice32> devices;
        std::deque<Packet> ring;
        uint32_t nextHandle = 1;
        std::function<void(uint32_t)> on_remove;  // a packet left the ring without being read: drop its queued WM_INPUT

        void add_virtual_keyboard(uint32_t handle = 1) {
            RidDeviceInfo32 info{};
            info.cbSize = sizeof(RidDeviceInfo32);
            info.dwType = u32c_raw_input::rim_type_keyboard;
            info.keyboard = {4, 0, 1, 12, 3, 101};
            virtual_devices.push_back({handle, u32c_raw_input::rim_type_keyboard, u32c_raw_input::keyboard_device_name, info, {}});
        }
        void add_virtual_mouse(uint32_t handle = 2) {
            RidDeviceInfo32 info{};
            info.cbSize = sizeof(RidDeviceInfo32);
            info.dwType = u32c_raw_input::rim_type_mouse;
            info.mouse = {256, 5, 100, 1};
            virtual_devices.push_back({handle, u32c_raw_input::rim_type_mouse, u32c_raw_input::mouse_device_name, info, {}});
        }
        void add_virtual_hid(uint32_t handle, std::u16string name, RidDeviceInfoHid32 hid, std::vector<uint8_t> preparsed = {}) {
            RidDeviceInfo32 info{};
            info.cbSize = sizeof(RidDeviceInfo32);
            info.dwType = u32c_raw_input::rim_type_hid;
            info.hid = hid;
            virtual_devices.push_back({handle, u32c_raw_input::rim_type_hid, std::move(name), info, std::move(preparsed)});
        }

        template <class IsWindowFn>
        bool register_devices(const RawInputDevice32* devs, uint32_t count, uint32_t size,
                              IsWindowFn isWindow, uint32_t& outError) {
            if (!devs || size != sizeof(RawInputDevice32)) {
                outError = u32c_raw_input::err_invalid_parameter;
                return false;
            }
            for (uint32_t i = 0; i < count; ++i) {
                const auto& d = devs[i];
                if (d.dwFlags & u32c_raw_input::ridev_remove) {
                    if (d.hwndTarget != 0) {
                        outError = u32c_raw_input::err_invalid_parameter;
                        return false;
                    }
                    continue;
                }
                if ((d.dwFlags & u32c_raw_input::ridev_exmodemask) == u32c_raw_input::ridev_pageonly && d.usUsage != 0) {
                    outError = u32c_raw_input::err_invalid_parameter;
                    return false;
                }
                if ((d.dwFlags & u32c_raw_input::ridev_nolegacy) == u32c_raw_input::ridev_nolegacy &&
                    (d.usUsagePage != u32c_raw_input::usage_page_generic ||
                     (d.usUsage != u32c_raw_input::usage_mouse && d.usUsage != u32c_raw_input::usage_keyboard))) {
                    outError = u32c_raw_input::err_invalid_parameter;
                    return false;
                }
                if ((d.dwFlags & u32c_raw_input::ridev_inputsink) && d.hwndTarget == 0) {
                    outError = u32c_raw_input::err_invalid_parameter;
                    return false;
                }
                if (d.hwndTarget != 0 && !isWindow(d.hwndTarget)) {
                    outError = u32c_raw_input::err_invalid_window_handle;
                    return false;
                }
            }
            for (uint32_t i = 0; i < count; ++i) {
                const auto& d = devs[i];
                devices.erase(std::remove_if(devices.begin(), devices.end(),
                    [&](const RawInputDevice32& reg) {
                        return reg.usUsagePage == d.usUsagePage && reg.usUsage == d.usUsage;
                    }),
                    devices.end());
                if (!(d.dwFlags & u32c_raw_input::ridev_remove)) {
                    devices.push_back(d);
                }
            }
            return true;
        }

        uint32_t get_registered_devices(RawInputDevice32* outDevices, uint32_t* count,
                                        uint32_t size, uint32_t& outError) const {
            if (size != sizeof(RawInputDevice32) || !count || (outDevices && !*count)) {
                outError = u32c_raw_input::err_invalid_parameter;
                return ~0u;
            }
            const size_t capacity = size_t(*count) * size;
            *count = uint32_t(devices.size());
            const size_t needed = size_t(size) * devices.size();
            if (!outDevices) return 0;
            if (capacity < needed) {
                outError = u32c_raw_input::err_insufficient_buffer;
                return ~0u;
            }
            if (needed) std::memcpy(outDevices, devices.data(), needed);
            return *count;
        }

        template <class IsWindowFn, class GetRootFn>
        TargetResolution resolve_target(uint16_t usage, uint32_t fallback, uint32_t focus, uint32_t fg,
                                        IsWindowFn isWindow, GetRootFn getRoot) const {
            TargetResolution res;
            const RawInputDevice32* matched = nullptr;
            for (const auto& d : devices) {
                if (d.usUsagePage == u32c_raw_input::usage_page_generic && d.usUsage == usage) {
                    matched = &d;
                    break;
                }
            }
            if (matched) {
                if ((matched->dwFlags & u32c_raw_input::ridev_exmodemask) == u32c_raw_input::ridev_exclude) {
                    return res;
                }
            } else {
                for (const auto& d : devices) {
                    if (d.usUsagePage == u32c_raw_input::usage_page_generic && d.usUsage == 0 &&
                        (d.dwFlags & u32c_raw_input::ridev_exmodemask) == u32c_raw_input::ridev_pageonly) {
                        matched = &d;
                        break;
                    }
                }
                if (!matched) return res;
            }
            const bool wantNoLegacy = (matched->dwFlags & u32c_raw_input::ridev_nolegacy) == u32c_raw_input::ridev_nolegacy;
            const bool wantInputSink = (matched->dwFlags & u32c_raw_input::ridev_inputsink) != 0;
            if (matched->hwndTarget != 0) {
                if (!isWindow(matched->hwndTarget)) return res;
                res.target = matched->hwndTarget;
                const bool isFg = (fg != 0 && (res.target == fg || getRoot(res.target) == fg)) ||
                                  (fg == 0 && res.target == fallback);
                if (isFg) {
                    res.rimCode = uint32_t(u32c_raw_input::rim_input);
                    res.deliver = true;
                } else if (wantInputSink) {
                    res.rimCode = uint32_t(u32c_raw_input::rim_inputsink);
                    res.deliver = true;
                }
            } else {
                uint32_t target = 0;
                if (focus && isWindow(focus)) target = focus;
                else if (fg && isWindow(fg)) target = fg;
                else if (fallback && isWindow(fallback)) target = fallback;
                if (target) {
                    res.target = target;
                    res.rimCode = uint32_t(u32c_raw_input::rim_input);
                    res.deliver = true;
                }
            }
            res.noLegacy = wantNoLegacy && (res.deliver || matched->hwndTarget == 0);
            return res;
        }

        uint32_t push_packet(uint32_t thread, uint32_t hwnd, RawInputHeader32 header, const void* payload, size_t payload_size) {
            if (nextHandle == 0) nextHandle = 1;
            const uint32_t h = nextHandle++;
            header.dwSize = uint32_t(sizeof(RawInputHeader32) + payload_size);
            std::vector<uint8_t> bytes(header.dwSize);
            std::memcpy(bytes.data(), &header, sizeof(RawInputHeader32));
            if (payload && payload_size) std::memcpy(bytes.data() + sizeof(RawInputHeader32), payload, payload_size);
            if (ring.size() >= ring_capacity) { const uint32_t evicted = ring.front().handle; ring.pop_front(); if (on_remove) on_remove(evicted); }
            ring.push_back(Packet{h, hwnd, thread, true, header, std::move(bytes)});
            return h;
        }
        uint32_t push_mouse(uint32_t thread, uint32_t hwnd, uint32_t device_handle, uint32_t wparam, const u32c_raw_input::RawMouse& mouse) {
            return push_packet(thread, hwnd, {u32c_raw_input::rim_type_mouse, raw_mouse_packet_size_32, device_handle, wparam}, &mouse, sizeof(mouse));
        }
        uint32_t push_keyboard(uint32_t thread, uint32_t hwnd, uint32_t device_handle, uint32_t wparam, const u32c_raw_input::RawKeyboard& kbd) {
            return push_packet(thread, hwnd, {u32c_raw_input::rim_type_keyboard, raw_keyboard_packet_size_32, device_handle, wparam}, &kbd, sizeof(kbd));
        }
        uint32_t push_hid(uint32_t thread, uint32_t hwnd, uint32_t device_handle, uint32_t wparam,
                          uint32_t size_hid, uint32_t hid_count, const void* raw_data, size_t raw_bytes) {
            RawHidHeader32 hh{size_hid, hid_count};
            std::vector<uint8_t> payload(sizeof(RawHidHeader32) + raw_bytes);
            std::memcpy(payload.data(), &hh, sizeof(hh));
            if (raw_data && raw_bytes) std::memcpy(payload.data() + sizeof(hh), raw_data, raw_bytes);
            return push_packet(thread, hwnd, {u32c_raw_input::rim_type_hid, uint32_t(sizeof(RawInputHeader32) + payload.size()), device_handle, wparam},
                               payload.data(), payload.size());
        }

        // A destroyed window takes its packets, and their queued WM_INPUT, with it.
        void on_destroy_window(uint32_t hwnd) {
            if (!hwnd) return;
            for (auto it = ring.begin(); it != ring.end();) {
                if (it->hwnd != hwnd) { ++it; continue; }
                const uint32_t handle = it->handle;
                it = ring.erase(it);
                if (on_remove) on_remove(handle);
            }
        }
        // The WM_INPUT message left the queue: GetRawInputBuffer no longer returns the packet, GetRawInputData still reads it.
        void retire(uint32_t handle) {
            for (auto& p : ring) {
                if (p.handle == handle) {
                    p.inBuffer = false;
                    return;
                }
            }
        }
        // DefWindowProc(WM_INPUT) frees the packet: its handle is invalid from here on.
        void forget(uint32_t handle) {
            ring.erase(std::remove_if(ring.begin(), ring.end(), [handle](const Packet& p) { return p.handle == handle; }), ring.end());
        }

        uint32_t get_data(uint32_t handle, uint32_t command, void* data,
                          uint32_t* size, uint32_t headerSize, uint32_t& outError) {
            if (!size || headerSize != sizeof(RawInputHeader32)) {
                outError = u32c_raw_input::err_invalid_parameter;
                return ~0u;
            }
            if (command != u32c_raw_input::rid_input && command != u32c_raw_input::rid_header) {
                outError = u32c_raw_input::err_invalid_parameter;
                return ~0u;
            }
            Packet* found = nullptr;
            for (auto& p : ring) {
                if (p.handle == handle) { found = &p; break; }
            }
            if (!found) {
                outError = u32c_raw_input::err_invalid_handle;
                return ~0u;
            }
            const uint32_t needed = (command == u32c_raw_input::rid_header) ? uint32_t(sizeof(RawInputHeader32)) : found->header.dwSize;
            if (!data) {
                *size = needed;
                return 0;
            }
            if (*size < needed) {
                *size = needed;
                outError = u32c_raw_input::err_insufficient_buffer;
                return ~0u;
            }
            std::memcpy(data, found->bytes.data(), needed);
            *size = needed;
            if (command == u32c_raw_input::rid_input) found->inBuffer = false;
            return needed;
        }

        uint32_t get_buffer(uint32_t thread, void* data, uint32_t* size,
                            uint32_t headerSize, uint32_t& outError,
                            std::vector<uint32_t>& consumed,
                            uint32_t* outWritten = nullptr) {
            if (!size || headerSize != sizeof(RawInputHeader32)) {
                outError = u32c_raw_input::err_invalid_parameter;
                return ~0u;
            }
            const Packet* first = nullptr;
            for (const auto& p : ring) {
                if (p.inBuffer && p.thread == thread) { first = &p; break; }
            }
            if (!data) {
                *size = first ? first->header.dwSize : 0;  // nothing pending: no size to report
                return 0;
            }
            if (!first) { if (outWritten) *outWritten = 0; return 0; }
            const uint32_t capacity = *size;
            if (capacity < first->header.dwSize) {
                *size = first->header.dwSize;
                outError = u32c_raw_input::err_insufficient_buffer;
                return ~0u;
            }
            uint32_t offset = 0;
            uint32_t touched = 0;
            uint32_t count = 0;
            auto* outBytes = static_cast<uint8_t*>(data);
            for (auto& p : ring) {
                if (!p.inBuffer || p.thread != thread) continue;
                const uint32_t pktSize = p.header.dwSize;
                const uint32_t aligned = (pktSize + 3u) & ~3u; // 32-bit RAWINPUT_ALIGN
                if (offset + pktSize > capacity) break;
                std::memcpy(outBytes + offset, p.bytes.data(), pktSize);
                if (offset + aligned <= capacity) {
                    for (uint32_t z = pktSize; z < aligned; ++z) outBytes[offset + z] = 0;
                    touched = offset + aligned;
                } else {
                    touched = offset + pktSize;
                }
                p.inBuffer = false;
                consumed.push_back(p.handle);
                offset += aligned;
                ++count;
            }
            if (outWritten) *outWritten = touched;
            return count;
        }

        uint32_t device_list(RawInputDeviceList32* outList, uint32_t* count, uint32_t size, uint32_t& outError) const {
            if (!count || size != sizeof(RawInputDeviceList32)) {
                outError = u32c_raw_input::err_invalid_parameter;
                return ~0u;
            }
            const uint32_t n = uint32_t(virtual_devices.size());
            if (!outList) {
                *count = n;
                return 0;
            }
            if (*count < n) {
                *count = n;
                outError = u32c_raw_input::err_insufficient_buffer;
                return ~0u;
            }
            for (uint32_t i = 0; i < n; ++i) {
                outList[i] = {virtual_devices[i].handle, virtual_devices[i].type};
            }
            return n;  // a list that fits leaves the caller's capacity as it was
        }

        // `info_cbsize` is the caller's RID_DEVICE_INFO.cbSize, checked when RIDI_DEVICEINFO has a buffer.
        // RIDI_DEVICENAME sizes are characters, as Win32 reports them (UTF-16 units for W, ANSI bytes for A).
        uint32_t device_info(uint32_t handle, uint32_t command, bool wide, void* data,
                             uint32_t* size, uint32_t& outError, uint32_t info_cbsize = sizeof(RidDeviceInfo32)) const {
            if (!size) {
                outError = u32c_raw_input::err_invalid_parameter;
                return ~0u;
            }
            const VirtualDevice* dev = nullptr;
            if (handle) {
                for (const auto& d : virtual_devices) {
                    if (d.handle == handle) { dev = &d; break; }
                }
            }
            if (!dev) {
                outError = u32c_raw_input::err_invalid_handle;
                return ~0u;
            }
            if (command == u32c_raw_input::ridi_device_info) {
                const uint32_t needed = sizeof(RidDeviceInfo32);
                if (!data) { *size = needed; return 0; }
                if (*size < needed) { *size = needed; outError = u32c_raw_input::err_insufficient_buffer; return ~0u; }
                if (info_cbsize != sizeof(RidDeviceInfo32)) { outError = u32c_raw_input::err_invalid_parameter; return ~0u; }
                RidDeviceInfo32 info = dev->info;
                info.cbSize = sizeof(RidDeviceInfo32);
                info.dwType = dev->type;
                std::memcpy(data, &info, needed);
                *size = needed;
                return needed;
            }
            if (command == u32c_raw_input::ridi_device_name) {
                const uint32_t chars = uint32_t(dev->name.size() + 1);
                const uint32_t needed = chars;
                if (!data) { *size = needed; return 0; }
                if (*size < needed) { *size = needed; outError = u32c_raw_input::err_insufficient_buffer; return ~0u; }
                if (wide) {
                    std::memcpy(data, dev->name.c_str(), size_t(chars) * 2);
                } else {
                    auto* out = static_cast<uint8_t*>(data);
                    for (size_t i = 0; i < dev->name.size(); ++i) out[i] = dev->name[i] <= 0x7fu ? uint8_t(dev->name[i]) : '?';
                    out[dev->name.size()] = 0;
                }
                *size = needed;
                return needed;
            }
            if (command == u32c_raw_input::ridi_preparsed_data) {
                const uint32_t needed = uint32_t(dev->preparsed_data.size());
                if (!needed) { *size = 0; return 0; }
                if (!data) { *size = needed; return 0; }
                if (*size < needed) { *size = needed; outError = u32c_raw_input::err_insufficient_buffer; return ~0u; }
                std::memcpy(data, dev->preparsed_data.data(), needed);
                *size = needed;
                return needed;
            }
            outError = u32c_raw_input::err_invalid_parameter;
            return ~0u;
        }
    };
    RawInputState raw_input;
    uint32_t image_base = 0;
    std::map<std::u16string, uint32_t> window_class_procs;
    std::map<uint32_t, uint32_t> window_procs;
    std::map<uint32_t, std::map<int32_t, uint32_t>> window_longs;
    std::map<uint32_t, std::u16string> window_class_atoms;
    std::map<std::pair<uint32_t, std::u16string>, uint32_t> window_properties;
    struct GlContextState {
        std::map<uint32_t, uint32_t> bound_buffers;
        std::map<uint32_t, uint32_t> vao_element_buffers;
        uint32_t bound_vao = 0;
        uint32_t array_buffer = 0, element_array_buffer = 0;
        std::map<uint32_t, GlMap> maps;
    };
    std::map<uint32_t, GlContextState> gl_context_states;
    uint32_t gl_current_context = 0;
    GlContextState& gl_ctx() { return gl_context_states[gl_current_context]; }
    std::map<std::string, uint32_t> gl_strings;
    std::vector<Timer> timers;
    uint32_t next_timer_id = 1;
    uint32_t window_class_serial = 0xC000u, gl_handle_serial = 0xE0000000u, window_handle_serial = 0xD0000000u, user_handle_serial = 0xC0000000u, gl_map_next = 0x70000000u;
    static constexpr uint32_t process_id = 0x1000;     // GetCurrentProcessId; OpenProcess accepts only this id
    // Hands the guest a stable token for a native window and remembers the guest thread that owns it.
    uint32_t map_native_window(uintptr_t native, uint32_t thread) {
        if (!native) return 0;
        if (++window_handle_serial < 0xD0000000u) window_handle_serial = 0xD0000000u;
        window_handles[window_handle_serial] = native; window_threads[window_handle_serial] = thread;
        return window_handle_serial;
    }
    uint32_t gl_string_cursor = 0, gl_string_end = 0, gl_string_next = 0x76000000u;
    uint32_t vertex_array = 0;
    std::function<uintptr_t(bool, uint32_t, uintptr_t*)> d3d9_factory;
    std::function<uintptr_t(const void*, uintptr_t*)> dsound_factory;
    std::function<uintptr_t(const char*)> dsound_export;
    std::function<uintptr_t(uint32_t)> dsound_event;
    static constexpr uint32_t DSOUND_WAIT_UNHANDLED = 0xfffffffeu;
    std::function<uint32_t(Cpu&, uint32_t, uint32_t)> dsound_wait;
    std::function<uintptr_t(uint32_t)> dsound_aux_event;
    std::function<void(Cpu&, uint32_t)> dsound_aux_process;
    struct NativeEventBackend {
        std::function<uintptr_t(bool manual, bool initial)> create;
        std::function<void(uintptr_t)> close;
        std::function<void(uintptr_t)> set;
        std::function<void(uintptr_t)> reset;
        std::function<void(uintptr_t)> pulse;
        std::function<uint32_t(const uintptr_t* handles, uint32_t count, bool wait_all, uint32_t timeout)> wait_multiple;
    };
    NativeEventBackend native_events;
    std::function<uintptr_t(uint32_t)> d3d9_window;
    std::function<uint32_t(D3D11CreateArgs&)> d3d11_create;   // empty: the bridge reports a D3D11 gap
    // CreateDXGIFactory (factory1 false) / CreateDXGIFactory1: hands back one host reference to the factory interface `iid`
    // names (IDXGIFactory or IDXGIFactory1). Empty: the bridge reports a D3D11 gap.
    std::function<uint32_t(const void* iid, void** out, bool factory1)> dxgi_create_factory;
    ComSpace com;
    uint32_t d3d9_guest_top = 0x7D000000u;
    // An open Lock: Unlock copies `write_size` bytes (0 for a read-only lock) from `guest` back to `host`, then
    // recycles the `alloc_size` bytes at `guest`.
    struct D3d9Lock { void* host = nullptr; uint32_t write_size = 0; uint32_t guest = 0; uint32_t alloc_size = 0; };
    std::map<std::pair<uint32_t, uint32_t>, D3d9Lock> d3d9_locks;   // {resource proxy, subresource}
    std::vector<std::pair<uint32_t, uint32_t>> d3d9_guest_free;     // {address, bytes}: sorted, adjacent ranges merged
    int32_t vertex_size = 0, vertex_stride = 0;
    uint32_t vertex_type = 0;
    uint32_t unpack_alignment = 4, unpack_row_length = 0, unpack_skip_rows = 0, unpack_skip_pixels = 0;
    bool vertex_buffer_backed = false;
    std::map<std::string, unsigned> calls;        // import -> call count
    std::map<uint32_t, uintptr_t> socket_handles;
    std::map<uintptr_t, uint32_t> native_sockets;
    uint32_t socket_serial = 0x41000000u, wsa_startup_count = 0;
    std::map<uint32_t, uint32_t> ws_scratch_pages;  // guest thread id -> Winsock result scratch page
    std::function<uint32_t(Cpu&, uint32_t, uint32_t, bool, uint32_t, bool)> sync_wait_multiple_fn;
    // Parks a worker body whose INFINITE wait cannot be satisfied (no-op outside a body; set by Guest::register_all).
    std::function<void(const char*)> park_worker_fn;
    // Runs the calling thread's queued APCs for an alertable wait; true when any ran (set by Guest::register_all).
    std::function<bool(Cpu&)> drain_apcs_fn;
    // Bounded slice a worker's INFINITE wait gets for host producers (native events, dsound completions,
    // window messages) before it may park.
    static constexpr uint32_t WORKER_PARK_SLICE_MS = 25;
    // Checks a wait handle array (known, no duplicates for wait-all) without waiting, acquiring or running guest threads.
    std::function<uint32_t(Cpu&, uint32_t, uint32_t, bool)> sync_validate_handles_fn;
    uint32_t map_native_socket(uintptr_t native) {
        if (native == ~uintptr_t(0)) return 0xFFFFFFFFu;
        auto it = native_sockets.find(native);
        if (it != native_sockets.end()) return it->second;
        uint32_t token = 0;
        do {
            if (++socket_serial < 0x41000001u || socket_serial >= 0x4FFFFFFFu) socket_serial = 0x41000001u;
            token = socket_serial;
        } while (socket_handles.count(token));
        socket_handles[token] = native;
        native_sockets[native] = token;
        return token;
    }
    bool lookup_socket(uint32_t token, uintptr_t& native) const {
        if (!token || token == 0xFFFFFFFFu) return false;
        auto it = socket_handles.find(token);
        if (it == socket_handles.end()) return false;
        native = it->second;
        return true;
    }
    void forget_socket(uint32_t token) {
        auto it = socket_handles.find(token);
        if (it == socket_handles.end()) return;
        native_sockets.erase(it->second);
        socket_handles.erase(it);
    }
    void close_open_sockets() {
        auto handles = std::move(socket_handles);
        socket_handles.clear();
        native_sockets.clear();
        if (!socket_call) return;
        for (const auto& kv : handles) {
            SocketCall q{};
            q.kind = SocketCall::Kind::CloseSocket;
            q.socket = kv.second;
            socket_call(q);
        }
    }
    static constexpr uint32_t H_STDIN = 3, H_STDOUT = 7, H_STDERR = 11;
};
inline void register_win32(Registry& r, Host& h) {
    auto count = [&h](const char* n) { ++h.calls[n]; };
    // A packet that leaves the ring unread (ring overflow, its window destroyed) takes its queued WM_INPUT with it.
    h.raw_input.on_remove = [&h](uint32_t handle) {
        for (auto& kv : h.thread_messages) {
            auto& dq = kv.second;
            dq.erase(std::remove_if(dq.begin(), dq.end(), [handle](const Host::ThreadMessage& m) { return m.message == 0x00ffu && m.lp == handle; }), dq.end());
        }
    };
    r.add("kernel32.dll", "GetStdHandle", Conv::Stdcall, 1, [&h, count](Cpu& c) -> uint32_t {
        count("GetStdHandle"); switch (int32_t(c.arg(0))) { case -10: return Host::H_STDIN; case -11: return Host::H_STDOUT; case -12: return Host::H_STDERR; }
        return 0xFFFFFFFFu; });
    r.add("kernel32.dll", "WriteFile", Conv::Stdcall, 5, [&h, count](Cpu& c) -> uint32_t {
        count("WriteFile"); uint32_t handle = c.arg(0), buf = c.arg(1), n = c.arg(2), written = c.arg(3), ovl = c.arg(4);
        if (ovl || (handle != Host::H_STDOUT && handle != Host::H_STDERR) || n > (1u << 24)) { c.mem.w32(c.fs_base + 0x34, 87); return 0; }  // ERROR_INVALID_PARAMETER
        auto bytes = c.mem.read_bytes(buf, n); std::string s(bytes.begin(), bytes.end());
        (handle == Host::H_STDOUT ? h.out : h.err) += s; if (h.tee) h.tee(s);
        if (written) c.mem.w32(written, n);
        return 1; });
    r.add("kernel32.dll", "SetLastError", Conv::Stdcall, 1, [count](Cpu& c) -> uint32_t { count("SetLastError"); c.mem.w32(c.fs_base + 0x34, c.arg(0)); return 0; });
    r.add("kernel32.dll", "GetLastError", Conv::Stdcall, 0, [count](Cpu& c) -> uint32_t { count("GetLastError"); return c.mem.r32(c.fs_base + 0x34); });
    r.add("kernel32.dll", "ExitProcess", Conv::Stdcall, 1, [count](Cpu& c) -> uint32_t { count("ExitProcess"); c.exited = true; c.exit_code = c.arg(0); return 0; });
    r.add("user32.dll", "EnumDisplayMonitors", Conv::Stdcall, 4, [&h, count](Cpu& c) -> uint32_t {
        count("EnumDisplayMonitors");
        constexpr uint32_t monitor = 0xCE000001u;
        int width = 1280, height = 720;
        if (h.system_metrics) { h.system_metrics(0, width); h.system_metrics(1, height); }
#if defined(_WIN32)
        else {
            using Fn = int (WINAPI*)(int);
            static HMODULE user = LoadLibraryExW(L"user32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            auto fn = user ? reinterpret_cast<Fn>(reinterpret_cast<uintptr_t>(GetProcAddress(user, "GetSystemMetrics"))) : nullptr;
            if (fn) { width = fn(0); height = fn(1); }
        }
#endif
        uint32_t clip = c.arg(1), callback = c.arg(2), data = c.arg(3);
        if (clip && (int32_t(c.mem.r32(clip + 8)) <= 0 || int32_t(c.mem.r32(clip + 12)) <= 0)) return 1;
        c.reg[ESP] -= 64; const uint32_t rect = c.reg[ESP];  // the RECT stays above the callback frame, as in Win32
        c.mem.w32(rect, 0); c.mem.w32(rect + 4, 0);
        c.mem.w32(rect + 8, uint32_t(width)); c.mem.w32(rect + 12, uint32_t(height));
        const bool ok = !callback || c.call(callback, {monitor, 0, rect, data});
        c.reg[ESP] += 64;
        return ok ? 1 : 0;
    });
    auto enum_display_settings = [&h](Cpu& c) -> uint32_t {
        if (c.arg(0)) {
            const char16_t name[] = u"\\\\.\\DISPLAY1";
            for (size_t i = 0; i < sizeof(name) / sizeof(name[0]); ++i)
                if (c.mem.r(c.arg(0) + uint32_t(i * 2), 2) != name[i]) return 0;
        }
        if (c.arg(1) != 0xFFFFFFFFu || !c.arg(2) || c.mem.r(c.arg(2) + 68, 2) < 220) return 0;
        int width = 1280, height = 720;
        if (h.system_metrics) { h.system_metrics(0, width); h.system_metrics(1, height); }
#if defined(_WIN32)
        else {
            using Fn = int (WINAPI*)(int);
            static HMODULE user = LoadLibraryExW(L"user32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            auto fn = user ? reinterpret_cast<Fn>(reinterpret_cast<uintptr_t>(GetProcAddress(user, "GetSystemMetrics"))) : nullptr;
            if (fn) { width = fn(0); height = fn(1); }
        }
#endif
        uint8_t mode[220]{};
        c.mem.write_bytes(c.arg(2), mode, sizeof(mode));
        c.mem.w(c.arg(2) + 68, 220, 2); c.mem.w32(c.arg(2) + 72, 0x005c0000u);
        c.mem.w32(c.arg(2) + 168, 32); c.mem.w32(c.arg(2) + 172, uint32_t(width));
        c.mem.w32(c.arg(2) + 176, uint32_t(height)); c.mem.w32(c.arg(2) + 184, 60); return 1;
    };
    r.add("user32.dll", "EnumDisplaySettingsW", Conv::Stdcall, 3, [count, enum_display_settings](Cpu& c) -> uint32_t {
        count("EnumDisplaySettingsW"); return enum_display_settings(c);
    });
    r.add("user32.dll", "EnumDisplaySettingsExW", Conv::Stdcall, 4, [count, enum_display_settings](Cpu& c) -> uint32_t {
        count("EnumDisplaySettingsExW"); return enum_display_settings(c);
    });
    r.add("gdi32.dll", "CreateDCW", Conv::Stdcall, 4, [count](Cpu& c) -> uint32_t {
        count("CreateDCW"); c.mem.w32(c.fs_base + 0x34, 120); return 0;
    });
    r.add("user32.dll", "EnumDisplayDevicesW", Conv::Stdcall, 4, [count](Cpu& c) -> uint32_t {
        count("EnumDisplayDevicesW");
        const char16_t device[] = u"\\\\.\\DISPLAY1";
        if (c.arg(0)) for (size_t i = 0; i < sizeof(device) / sizeof(device[0]); ++i)
            if (c.mem.r(c.arg(0) + uint32_t(i * 2), 2) != device[i]) return 0;
        uint32_t out = c.arg(2);
        if (c.arg(1) || !out || c.mem.r32(out) < 840) return 0;
        const char16_t name[] = u"\\\\.\\DISPLAY1", description[] = u"xboxnative virtual display";
        for (size_t i = 0; i < sizeof(name) / sizeof(name[0]); ++i) c.mem.w(out + 4 + uint32_t(i * 2), name[i], 2);
        for (size_t i = 0; i < sizeof(description) / sizeof(description[0]); ++i) c.mem.w(out + 68 + uint32_t(i * 2), description[i], 2);
        c.mem.w32(out + 324, 1); return 1;
    });
    // MONITORINFO is 40 bytes; MONITORINFOEXA adds CHAR[32] (72) and MONITORINFOEXW WCHAR[32] (104).
    auto monitor_info = [&h, count](Cpu& c, bool wide) -> uint32_t {
        count(wide ? "GetMonitorInfoW" : "GetMonitorInfoA");
        uint32_t monitor = c.arg(0), info = c.arg(1);
        if (!info) { c.mem.w32(c.fs_base + 0x34, 87); return 0; }
        uint32_t info_size = c.mem.r32(info);
        if (info_size != 40 && info_size != (wide ? 104u : 72u)) { c.mem.w32(c.fs_base + 0x34, 87); return 0; }
        if (monitor != 0xCE000001u) { c.mem.w32(c.fs_base + 0x34, 1461); return 0; }  // ERROR_INVALID_MONITOR_HANDLE
        int width = 1280, height = 720;
        if (h.system_metrics) { h.system_metrics(0, width); h.system_metrics(1, height); }
#if defined(_WIN32)
        else {
            using Fn = int (WINAPI*)(int);
            static HMODULE user = LoadLibraryExW(L"user32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            auto fn = user ? reinterpret_cast<Fn>(reinterpret_cast<uintptr_t>(GetProcAddress(user, "GetSystemMetrics"))) : nullptr;
            if (fn) { width = fn(0); height = fn(1); }
        }
#endif
        c.mem.w32(info + 4, 0); c.mem.w32(info + 8, 0);
        c.mem.w32(info + 12, uint32_t(width)); c.mem.w32(info + 16, uint32_t(height));
        c.mem.w32(info + 20, 0); c.mem.w32(info + 24, 0);
        c.mem.w32(info + 28, uint32_t(width)); c.mem.w32(info + 32, uint32_t(height));
        c.mem.w32(info + 36, 1);
        if (info_size > 40) {
            const char16_t name[] = u"\\\\.\\DISPLAY1";
            for (size_t i = 0; i < sizeof(name) / sizeof(name[0]); ++i) c.mem.w(info + 40 + uint32_t(i * (wide ? 2 : 1)), name[i], wide ? 2 : 1);
        }
        return 1;
    };
    r.add("user32.dll", "GetMonitorInfoW", Conv::Stdcall, 2, [monitor_info](Cpu& c) -> uint32_t { return monitor_info(c, true); });
    r.add("user32.dll", "GetMonitorInfoA", Conv::Stdcall, 2, [monitor_info](Cpu& c) -> uint32_t { return monitor_info(c, false); });
    r.add("user32.dll", "MonitorFromWindow", Conv::Stdcall, 2, [count](Cpu&) -> uint32_t {
        count("MonitorFromWindow"); return 0xCE000001u;
    });
    r.add("user32.dll", "MonitorFromPoint", Conv::Stdcall, 3, [count](Cpu&) -> uint32_t {
        count("MonitorFromPoint"); return 0xCE000001u;
    });
    r.add("user32.dll", "MonitorFromRect", Conv::Stdcall, 2, [count](Cpu& c) -> uint32_t {
        count("MonitorFromRect"); if (!c.arg(0)) return 0;  // a NULL RECT names no monitor
        return 0xCE000001u;
    });
    r.add("user32.dll", "MapVirtualKeyW", Conv::Stdcall, 2, [count](Cpu& c) -> uint32_t {
        count("MapVirtualKeyW"); uint32_t code = c.arg(0), type = c.arg(1);
#if defined(_WIN32)
        using Fn = UINT (WINAPI*)(UINT, UINT);
        static HMODULE user = LoadLibraryExW(L"user32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto fn = user ? reinterpret_cast<Fn>(GetProcAddress(user, "MapVirtualKeyW")) : nullptr;
        if (fn) return fn(code, type);
#endif
        if (type == 0 || type == 4) {
            static const uint8_t letters[] = {0x1e,0x30,0x2e,0x20,0x12,0x21,0x22,0x23,0x17,0x24,0x25,0x26,0x32,0x31,0x18,0x19,0x10,0x13,0x1f,0x14,0x16,0x2f,0x11,0x2d,0x15,0x2c};
            if (code >= 'A' && code <= 'Z') return letters[code - 'A'];
            if (code >= '1' && code <= '9') return code - '1' + 2;
            if (code == '0') return 0x0b;
            switch (code) { case 0x08: return 0x0e; case 0x09: return 0x0f; case 0x0d: return 0x1c; case 0x1b: return 0x01; case 0x20: return 0x39; default: return 0; }
        }
        if (type == 2) {
            if (code >= 'A' && code <= 'Z') return code;
            if (code >= '0' && code <= '9') return code;
            if (code == 0x20) return code;
        }
        return 0;
    });
    r.add("user32.dll", "GetKeyState", Conv::Stdcall, 1, [count](Cpu& c) -> uint32_t {
        count("GetKeyState"); (void)c;
#if defined(_WIN32)
        using Fn = SHORT (WINAPI*)(int);
        static HMODULE user = LoadLibraryExW(L"user32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto fn = user ? reinterpret_cast<Fn>(GetProcAddress(user, "GetKeyState")) : nullptr;
        if (fn) return uint32_t(int32_t(fn(int(c.arg(0)))));
#endif
        return 0;
    });
    r.add("user32.dll", "GetSystemMetrics", Conv::Stdcall, 1, [&h, count](Cpu& c) -> uint32_t {
        count("GetSystemMetrics");
        int value = 0;
        if (h.system_metrics && h.system_metrics(int32_t(c.arg(0)), value)) return uint32_t(value);
#if defined(_WIN32)
        using Fn = int (WINAPI*)(int);
        static HMODULE user = LoadLibraryExW(L"user32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto fn = user ? reinterpret_cast<Fn>(GetProcAddress(user, "GetSystemMetrics")) : nullptr;
        if (fn) return uint32_t(fn(int(c.arg(0))));
#endif
        c.mem.w32(c.fs_base + 0x34, 120);  // ERROR_CALL_NOT_IMPLEMENTED on this partition
        return 0;
    });
    // Routes registered earlier with a real implementation (display, keyboard and
    // monitor routes) win over this batch's fail-closed stubs.
    auto registered = [&r](const char* name) {
        std::string key(name); for (auto& ch : key) ch = char(tolower((unsigned char)ch));
        return r.map.count({"user32.dll", key}) != 0;
    };
    auto unavailable = [&r, &h, count, registered](const char* name, unsigned argc, uint32_t result = 0) {
        if (registered(name)) return;
        r.add("user32.dll", name, Conv::Stdcall, argc, [&h, count, name, result](Cpu& c) -> uint32_t {
            count(name);
            c.mem.w32(c.fs_base + 0x34, 120);  // ERROR_CALL_NOT_IMPLEMENTED: no host record operation
            auto& logged=h.calls[std::string("unsupported:")+name];if(!logged++){const std::string line=std::string("x86 user32 unsupported: ")+name+"\n";h.err+=line;if(h.tee)h.tee(line);}
            return result;
        });
    };
    auto native_window = [&h](uint32_t token) -> uintptr_t {
        if (!token) return 0;
        auto it = h.window_handles.find(token); return it == h.window_handles.end() ? 0 : it->second;
    };
    auto guest_window = [&h](uintptr_t native) -> uint32_t { if(!native)return 0;for(const auto& item:h.window_handles)if(item.second==native)return item.first;return 0; };
    auto user_handle = [&h](uintptr_t native) -> uint32_t { if(!native)return 0;for(const auto& item:h.user_handles)if(item.second==native)return item.first;if(++h.user_handle_serial<0xC0000000u)h.user_handle_serial=0xC0000000u;h.user_handles[h.user_handle_serial]=native;return h.user_handle_serial; };
    auto call_window = [&h](Cpu& c, const char* name, std::initializer_list<uintptr_t> args,
                                   const std::vector<uint8_t>& input = {}, size_t output_size = 0) {
        Host::WindowCall q{}; q.name = name; size_t i = 0; for (auto a : args) q.args[i++] = a;
        q.input = input; q.output.resize(output_size); if (h.window_call) h.window_call(q);
        if (!q.supported) {
            c.mem.w32(c.fs_base + 0x34, 120);
            auto& logged = h.calls[std::string("unsupported:") + name];
            if (!logged++) { const std::string line = std::string("x86 user32 unsupported: ") + name + "\n"; h.err += line; if (h.tee) h.tee(line); }
        }
        return q;
    };
    auto timer_now = [&h]() -> uint64_t {
        if (h.tick_count) return h.tick_count();
        return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    };
    auto post_window_message = [&h, native_window](uint32_t guest_hwnd, uint32_t message, uint32_t wp, uint32_t lp) {
        Host::WindowCall q{}; q.name = "PostMessageW"; q.args[0] = native_window(guest_hwnd);
        q.args[1] = message; q.args[2] = wp; q.args[3] = lp;
        if (h.window_call) h.window_call(q);
        return q.supported && q.result;
    };
    auto pump_timers = [&h, timer_now, native_window, post_window_message]() {
        const uint64_t now = timer_now();
        for (auto& timer : h.timers) {
            if (timer.hwnd && !native_window(timer.hwnd)) { timer.pending = false; continue; }
            // A NULL-hwnd (thread) timer has no window to post to: it is pending until
            // GetMessage/PeekMessage hands it out (thread_timer_message).
            if (!timer.pending && now >= timer.due && (!timer.hwnd || post_window_message(timer.hwnd, 0x0113u, timer.id, timer.proc))) {
                timer.pending = true;
                timer.due = now + timer.interval;
            }
        }
    };
    // Due thread timers reach the calling thread's queue as WM_TIMER with hwnd NULL, wParam the
    // timer id and lParam the TimerProc. GetMessage/PeekMessage use it only when the native queue
    // is empty, so posted messages keep their order. Filters follow GetMessage: a NULL or (HWND)-1
    // hwnd admits thread messages, any window excludes them, and a range admits WM_TIMER only if
    // it contains 0x113 (both bounds 0 means no range).
    auto thread_msg_admitted = [](uint32_t filter, uint32_t min_msg, uint32_t max_msg, uint32_t msg) {
        return (!filter || filter == 0xFFFFFFFFu) && (!(min_msg || max_msg) || (min_msg <= msg && msg <= max_msg));
    };
    auto thread_timer_admitted = [](uint32_t filter, uint32_t min_msg, uint32_t max_msg) {
        return (!filter || filter == 0xFFFFFFFFu) && (!(min_msg || max_msg) || (min_msg <= 0x0113u && 0x0113u <= max_msg));
    };
    // PeekMessage's PM_QS_* flags (the QS_* mask in the high word) restrict which queue the call looks at:
    // a posted thread message needs QS_POSTMESSAGE, WM_INPUT needs QS_RAWINPUT (QS_INPUT includes it), and
    // the thread timer needs QS_TIMER. Zero means no restriction.
    auto qs_admits = [](uint32_t qs, uint32_t msg) {
        if (!qs) return true;
        if (msg == 0x00ffu) return (qs & 0x0400u) != 0;
        if (msg == 0x0113u) return (qs & 0x0010u) != 0;
        return (qs & 0x0008u) != 0;
    };
    auto take_thread_message = [&h, thread_msg_admitted, qs_admits](Host::WindowCall& q, uint32_t tid, uint32_t filter, uint32_t min_msg, uint32_t max_msg, bool remove, uint32_t qs = 0) {
        if (!tid) return false;
        auto qit = h.thread_messages.find(tid);
        if (qit == h.thread_messages.end() || qit->second.empty()) return false;
        auto& dq = qit->second;
        for (auto it = dq.begin(); it != dq.end(); ++it) {
            if (!thread_msg_admitted(filter, min_msg, max_msg, it->message) || !qs_admits(qs, it->message)) continue;
            q.output.assign(32, 0);
            const uint32_t fields[6] = {it->message, it->wp, it->lp, it->time, 0, 0};
            memcpy(q.output.data() + 8, fields, sizeof(fields));
            q.supported = true; q.result = 1;
            if (remove) {
                if (it->message == 0x00ffu) h.raw_input.retire(it->lp);
                dq.erase(it);
            } else it->seen = true;
            return true;
        }
        return false;
    };
    auto thread_timer_message = [&h, timer_now, thread_timer_admitted, qs_admits](Host::WindowCall& q, uint32_t filter, uint32_t min_msg, uint32_t max_msg, uint32_t qs = 0) {
        if (!thread_timer_admitted(filter, min_msg, max_msg) || !qs_admits(qs, 0x0113u)) return false;
        for (const auto& timer : h.timers) {
            if (timer.hwnd || !timer.pending) continue;
            q.output.assign(32, 0);
            const uint32_t fields[6] = {0x0113u, timer.id, timer.proc, uint32_t(timer_now()), 0, 0};
            memcpy(q.output.data() + 8, fields, sizeof(fields));
            q.supported = true; q.result = 1;
            return true;
        }
        return false;
    };
    auto set_timer = [&h, native_window, timer_now](Cpu& c) -> uint32_t {
        const uint32_t hwnd = c.arg(0); uint32_t id = c.arg(1);
        if (hwnd && !native_window(hwnd)) { c.mem.w32(c.fs_base + 0x34, 6); return 0; }
        if (!hwnd || !id) {
            do { id = h.next_timer_id++; if (!h.next_timer_id) h.next_timer_id = 1; }
            while (!id || std::any_of(h.timers.begin(), h.timers.end(), [hwnd, id](const auto& timer) { return timer.hwnd == hwnd && timer.id == id; }));
        }
        const uint32_t interval = std::max(1u, c.arg(2));
        auto it = std::find_if(h.timers.begin(), h.timers.end(), [hwnd, id](const auto& timer) { return timer.hwnd == hwnd && timer.id == id; });
        if (it == h.timers.end()) h.timers.push_back({hwnd, id, interval, c.arg(3), timer_now() + interval, false});
        else { it->interval = interval; it->proc = c.arg(3); it->due = timer_now() + interval; it->pending = false; }
        return id;
    };
    auto kill_timer = [&h, native_window](Cpu& c) -> uint32_t {
        const uint32_t hwnd = c.arg(0); const uint32_t id = c.arg(1);
        if (hwnd && !native_window(hwnd)) { c.mem.w32(c.fs_base + 0x34, 6); return 0; }
        const auto old = h.timers.size();
        h.timers.erase(std::remove_if(h.timers.begin(), h.timers.end(), [hwnd, id](const auto& timer) { return timer.hwnd == hwnd && timer.id == id; }), h.timers.end());
        return h.timers.size() != old;
    };
    auto guest_rect = [](Cpu& c, uint32_t address) { return c.mem.read_bytes(address, 16); };
    auto guest_point = [](Cpu& c, uint32_t address) { return c.mem.read_bytes(address, 8); };
    auto read_window_wstr = [](Cpu& c, uint32_t address) { std::u16string s; for(uint32_t i=0;i<32768;++i){uint16_t ch=uint16_t(c.mem.r(address+i*2,2));if(!ch)return s;s.push_back(char16_t(ch));}throw Fault(FaultKind::AccessViolation,c.eip,address,"unterminated guest UTF-16 string"); };
    auto call_wndproc = [&h](Cpu& c, uint32_t token, uint32_t message, uint32_t wp, uint32_t lp) -> uint32_t {
        auto p = h.window_procs.find(token); return p == h.window_procs.end() || !p->second ? 0 : c.call(p->second, {token, message, wp, lp});
    };
    auto window_route = [&](const char* name, unsigned argc, const char* native_name = nullptr) {
        if (registered(name)) return;
        r.add("user32.dll", name, Conv::Stdcall, argc, [&h, count, native_window, guest_window, user_handle, call_window, guest_rect, guest_point, call_wndproc, read_window_wstr, pump_timers, take_thread_message, thread_timer_message, thread_timer_admitted, timer_now, name, native_name, argc](Cpu& c) -> uint32_t {
            count(name);
            const bool first_hwnd = !strcmp(name,"ShowWindow")||!strcmp(name,"UpdateWindow")||!strcmp(name,"SetWindowPos")||!strcmp(name,"MoveWindow")||!strcmp(name,"GetClientRect")||!strcmp(name,"GetWindowRect")||!strcmp(name,"ClientToScreen")||!strcmp(name,"ScreenToClient")||!strcmp(name,"SetWindowTextA")||!strcmp(name,"SetWindowTextW")||!strcmp(name,"GetWindowLongA")||!strcmp(name,"GetWindowLongW")||!strcmp(name,"SetWindowLongA")||!strcmp(name,"SetWindowLongW")||!strcmp(name,"IsWindowVisible")||!strcmp(name,"IsIconic")||!strcmp(name,"GetParent")||!strcmp(name,"SetFocus")||!strcmp(name,"SetForegroundWindow")||!strcmp(name,"PostMessageA")||!strcmp(name,"PostMessageW")||!strcmp(name,"SendMessageA")||!strcmp(name,"SendMessageW")||!strcmp(name,"DefWindowProcA")||!strcmp(name,"DefWindowProcW");
            const uint32_t token = argc&&first_hwnd ? c.arg(0) : 0; uintptr_t hwnd = native_window(token);
            auto bad_window = [&]() { c.mem.w32(c.fs_base + 0x34, 6); return uint32_t(0); };
            if (token && !hwnd) return bad_window();
            if (!strcmp(name,"GetWindowLongA") || !strcmp(name,"GetWindowLongW")) {
                int32_t index=int32_t(c.arg(1));auto& values=h.window_longs[token];if(index==-4||index==-21){auto it=values.find(index);return it==values.end()?0u:it->second;}
                auto q=call_window(c,name,{hwnd,uintptr_t(index)});return uint32_t(q.result);
            }
            if (!strcmp(name,"GetParent")) {
                auto q=call_window(c,name,{hwnd});return q.supported?guest_window(q.result):0;
            }
            if (!strcmp(name,"SetWindowLongA") || !strcmp(name,"SetWindowLongW")) {
                int32_t index=int32_t(c.arg(1));auto& values=h.window_longs[token];if(index==-4||index==-21){uint32_t old=values[index];values[index]=c.arg(2);if(index==-4)h.window_procs[token]=c.arg(2);return old;}
                auto q=call_window(c,name,{hwnd,uintptr_t(index),c.arg(2)});values[index]=c.arg(2);return uint32_t(q.result);
            }
            if (!strcmp(name,"GetForegroundWindow") || !strcmp(name,"GetFocus") || !strcmp(name,"GetActiveWindow")) {
                auto q=call_window(c,name,{});return q.supported?guest_window(q.result):0;
            }
            if (!strcmp(name,"SetFocus")) { auto q=call_window(c,name,{hwnd});return guest_window(q.result); }
            if (!strcmp(name,"SetForegroundWindow")) { auto q=call_window(c,name,{hwnd});return uint32_t(q.result); }
            if (!strcmp(name,"LoadCursorA") || !strcmp(name,"LoadCursorW") || !strcmp(name,"LoadIconA") || !strcmp(name,"LoadIconW")) {
                const bool wide=name[strlen(name)-1]=='W';uint32_t resource=c.arg(1);std::vector<uint8_t> input;
                if(resource>0xffffu){if(wide){auto s=read_window_wstr(c,resource);input.resize((s.size()+1)*2);memcpy(input.data(),s.data(),s.size()*2);}else{auto s=c.mem.read_cstr(resource,32768);input.assign(s.begin(),s.end());input.push_back(0);}}
                const char* op=native_name?native_name:name;auto q=call_window(c,op,{c.arg(0),resource>0xffffu?0u:resource},input);return q.supported?user_handle(q.result):0;
            }
            if (!strcmp(name,"SetCursor")) { uint32_t t=c.arg(0);uintptr_t native=0;if(t){auto it=h.user_handles.find(t);if(it==h.user_handles.end()){c.mem.w32(c.fs_base+0x34,6);return 0;}native=it->second;}auto q=call_window(c,name,{native});return q.supported?user_handle(q.result):0; }
            if (!strcmp(name,"PostQuitMessage")) { auto q = call_window(c,name,{c.arg(0)}); return uint32_t(q.result); }
            if (!strcmp(name,"SendMessageA") || !strcmp(name,"SendMessageW")) return call_wndproc(c,token,c.arg(1),c.arg(2),c.arg(3));
            if (!strcmp(name,"DefWindowProcA") || !strcmp(name,"DefWindowProcW")) {
                if (c.arg(1) == 0x00ffu) {
                    // DefWindowProc frees the RAWINPUT: a host packet is released through the host, a local one is erased.
                    if (const uintptr_t native_input = h.raw_input_handles.native(c.arg(3))) {
                        auto q = call_window(c, name, {hwnd, c.arg(1), c.arg(2), native_input});
                        h.raw_input_handles.forget(c.arg(3));
                        return uint32_t(q.result);
                    }
                    h.raw_input.forget(c.arg(3));
                    return 0;
                }
                // Creation and destruction notices carry a guest CREATESTRUCT pointer or nothing the native
                // window knows: answer their defaults here (NCCREATE continues, the rest return 0).
                if (c.arg(1) == 0x0081u) return 1;
                if (c.arg(1) == 0x0001u || c.arg(1) == 0x0002u || c.arg(1) == 0x0082u) return 0;
                auto q=call_window(c,name,{hwnd,c.arg(1),c.arg(2),c.arg(3)}); return uint32_t(q.result);
            }
            if (!strcmp(name,"PeekMessageA") || !strcmp(name,"PeekMessageW") || !strcmp(name,"GetMessageA") || !strcmp(name,"GetMessageW")) {
                const bool get = name[0]=='G'; const uint32_t out=c.arg(0), filter=c.arg(1); uintptr_t native_filter=filter==0xFFFFFFFFu?static_cast<uintptr_t>(-1):native_window(filter);
                if(filter&&!native_filter)return uint32_t(-1);
                if (!out) { c.mem.w32(c.fs_base + 0x34, 87); return get ? uint32_t(-1) : 0u; }
                const uint32_t tid = c.fs_base ? c.mem.r32(c.fs_base + 0x24) : 0u;
                if (tid) h.known_thread_ids.insert(tid);  // a thread that pumps messages has a queue PostThreadMessage can reach
                const uint32_t qs = get ? 0u : (c.arg(4) >> 16) & 0xffffu;  // PM_QS_*
                const size_t size=32; Host::WindowCall q{};
                // Poll only for timers this call can deliver: a window timer, or a thread timer the
                // caller's filter admits. Otherwise the call is a native GetMessage, as with no timers.
                const bool poll_timers = h.timers.empty() || std::any_of(h.timers.begin(), h.timers.end(),
                    [&](const auto& timer) { return timer.hwnd || thread_timer_admitted(filter, c.arg(2), c.arg(3)); });
                if (get && h.window_call && poll_timers) {
                    const char* peek_name = !strcmp(name,"GetMessageA") ? "PeekMessageA" : "PeekMessageW";
                    for (;;) {
                        pump_timers();
                        q = Host::WindowCall{}; q.name = peek_name; q.args[0] = out; q.args[1] = native_filter;
                        q.args[2] = c.arg(2); q.args[3] = c.arg(3); q.args[4] = 0; q.output.resize(size);
                        h.window_call(q);
                        if (!q.supported) break;
                        // A filtered peek (window or message range) cannot see WM_QUIT: look for it on the whole queue each pass.
                        if (!q.result && (filter || c.arg(2) || c.arg(3))) {
                            Host::WindowCall quit{}; quit.name = peek_name; quit.args[0] = out; quit.args[1] = 0; quit.args[2] = 0x0012u; quit.args[3] = 0x0012u; quit.args[4] = 1u; quit.output.resize(size);
                            h.window_call(quit);
                            if (quit.supported && quit.result) { q = quit; break; }
                        }
                        if (!q.result && take_thread_message(q, tid, filter, c.arg(2), c.arg(3), true)) break;
                        if (!q.result && thread_timer_message(q, filter, c.arg(2), c.arg(3))) break;
                        if (q.result) {
                            q = call_window(c,name,{uintptr_t(out),native_filter,c.arg(2),c.arg(3),1u},{},size);
                            break;
                        }
                        if (h.timers.empty()) { q = call_window(c,name,{uintptr_t(out),native_filter,c.arg(2),c.arg(3),0u},{},size); break; }
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                    if (!q.supported && !take_thread_message(q, tid, filter, c.arg(2), c.arg(3), true))
                        q = call_window(c,name,{uintptr_t(out),native_filter,c.arg(2),c.arg(3),0u},{},size);
                } else if (h.window_call) {
                    pump_timers();
                    if (get) {
                        // A blocking native GetMessage would sit on an empty native queue while a matching thread
                        // message is already queued here: poll the native queue, then ours, and block only if both are empty.
                        const char* peek_name = !strcmp(name,"GetMessageA") ? "PeekMessageA" : "PeekMessageW";
                        q = call_window(c,peek_name,{uintptr_t(out),native_filter,c.arg(2),c.arg(3),1u},{},size);
                        if (q.supported && !q.result) take_thread_message(q, tid, filter, c.arg(2), c.arg(3), true);
                        if (q.supported && !q.result) q = call_window(c,name,{uintptr_t(out),native_filter,c.arg(2),c.arg(3),0u},{},size);
                    } else {
                        q = call_window(c,name,{uintptr_t(out),native_filter,c.arg(2),c.arg(3),c.arg(4)}, {},size);
                        if (q.supported && !q.result) {
                            if (!take_thread_message(q, tid, filter, c.arg(2), c.arg(3), (c.arg(4) & 1) != 0, qs))
                                thread_timer_message(q, filter, c.arg(2), c.arg(3), qs);
                        }
                    }
                } else {
                    pump_timers();
                    if (!take_thread_message(q, tid, filter, c.arg(2), c.arg(3), get || (c.arg(4) & 1), qs))
                        thread_timer_message(q, filter, c.arg(2), c.arg(3), qs);
                }
                const bool quit=get&&q.supported&&!q.result&&q.output.size()>=size&&[&]{uint32_t m=0;memcpy(&m,q.output.data()+8,4);return m==0x0012u;}();
                if(q.supported && (q.result || quit) && q.output.size()>=size) {
                    uintptr_t native_hwnd=0;uint32_t guest_hwnd=0;memcpy(&native_hwnd,q.output.data(),sizeof(native_hwnd));
                    for(const auto& item:h.window_handles)if(item.second==native_hwnd){guest_hwnd=item.first;break;}
                    std::vector<uint8_t> guest(28);memcpy(guest.data(),&guest_hwnd,4);memcpy(guest.data()+4,q.output.data()+8,24);c.mem.write_bytes(out,guest.data(),uint32_t(guest.size()));
                    const uint32_t message=c.mem.r32(out+4), id=c.mem.r32(out+8), proc=c.mem.r32(out+12);
                    if ((get || (c.arg(4)&1)) && message==0x0113u)
                        for(auto& timer:h.timers)if(timer.hwnd==guest_hwnd&&timer.id==id&&timer.proc==proc){timer.pending=false;break;}
                    if (message==0x00ffu && q.raw_lparam) {
                        // The host's HRAWINPUT is a native handle: the guest MSG carries a 32-bit token for it, never a truncation.
                        c.mem.w32(out+12, h.raw_input_handles.guest(q.raw_lparam));
                    } else if ((get || (c.arg(4)&1)) && message==0x00ffu)
                        h.raw_input.retire(proc);
                    h.run_msg_hooks(c, out, get || (c.arg(4)&1));
                    if (get && message==0x0012u) return 0;
                }
                return uint32_t(q.result);
            }
            if (!strcmp(name,"DispatchMessageA") || !strcmp(name,"DispatchMessageW")) {
                const uint32_t address=c.arg(0), w=c.mem.r32(address), msg=c.mem.r32(address+4), wp=c.mem.r32(address+8), lp=c.mem.r32(address+12);
                if(msg==0x0012u)return 0;
                if(msg==0x0113u && lp) { c.call(lp,{w,msg,wp,uint32_t(timer_now())}); return 0; }
                return call_wndproc(c,w,msg,wp,lp);
            }
            if (!strcmp(name,"TranslateMessage")) {
                const uint32_t a=c.arg(0); auto q=call_window(c,name,{native_window(c.mem.r32(a)),c.mem.r32(a+4),c.mem.r32(a+8),c.mem.r32(a+12)}); return uint32_t(q.result);
            }
            uintptr_t a[8]{}; for(unsigned i=0;i<argc;++i) a[i]=c.arg(i);
            if(first_hwnd) a[0]=hwnd;
            if(!strcmp(name,"SetWindowPos")&&a[1]){const uint32_t after_token=uint32_t(a[1]);if(after_token==1u||after_token==0xFFFFFFFFu||after_token==0xFFFFFFFEu)a[1]=uintptr_t(int32_t(after_token));else{uintptr_t after=native_window(after_token);if(!after)return bad_window();a[1]=after;}}
            std::vector<uint8_t> bytes; size_t out_size=0; uint32_t output_address=0;
            bool is_set_title = false; std::u16string set_title;
            if(!strcmp(name,"GetClientRect")||!strcmp(name,"GetWindowRect")){out_size=16;output_address=uint32_t(a[1]);}
            else if(!strcmp(name,"ClientToScreen")||!strcmp(name,"ScreenToClient")){out_size=8;output_address=uint32_t(a[1]);bytes=guest_point(c,output_address);}
            else if(!strcmp(name,"AdjustWindowRect")||!strcmp(name,"AdjustWindowRectEx")){out_size=16;output_address=uint32_t(a[0]);bytes=guest_rect(c,output_address);a[0]=0;}
            else if(!strcmp(name,"GetCursorPos")){out_size=8;output_address=uint32_t(a[0]);a[0]=0;}
            else if(!strcmp(name,"GetClipCursor")){out_size=16;output_address=uint32_t(a[0]);a[0]=0;}
            else if(!strcmp(name,"ClipCursor")){if(a[0])bytes=guest_rect(c,uint32_t(a[0]));a[0]=0;}
            else if(!strcmp(name,"SetWindowTextA")||!strcmp(name,"SetWindowTextW")) {
                is_set_title = true;
                if(a[1]) {
                    if(!strcmp(name,"SetWindowTextW")){set_title=read_window_wstr(c,uint32_t(a[1]));bytes.resize((set_title.size()+1)*2);memcpy(bytes.data(),set_title.data(),set_title.size()*2);}
                    else{auto s=c.mem.read_cstr(uint32_t(a[1]),32768);set_title.assign(s.begin(),s.end());bytes.assign(s.begin(),s.end());bytes.push_back(0);}
                }
                a[1]=0;
            }
            const char* operation=native_name?native_name:name;
            if(!strcmp(name,"GetClientRect")||!strcmp(name,"GetWindowRect")||!strcmp(name,"ClientToScreen")||!strcmp(name,"ScreenToClient")) a[1]=0;
            auto q=call_window(c,operation,{a[0],a[1],a[2],a[3],a[4],a[5],a[6]},bytes,out_size);
            if(q.supported && out_size && q.output.size()>=out_size) c.mem.write_bytes(output_address,q.output.data(),uint32_t(out_size));
            if(is_set_title && q.supported && q.result) h.window_meta[token].title = std::move(set_title);
            return uint32_t(q.result);
        });
    };
    window_route("ShowWindow",2); window_route("UpdateWindow",1); window_route("SetWindowPos",7); window_route("MoveWindow",6);
    window_route("GetClientRect",2); window_route("GetWindowRect",2); window_route("AdjustWindowRect",3); window_route("AdjustWindowRectEx",4);
    window_route("ClientToScreen",2); window_route("ScreenToClient",2); window_route("SetWindowTextA",2); window_route("SetWindowTextW",2);
    window_route("GetWindowLongA",2); window_route("GetWindowLongW",2); window_route("GetWindowLongPtrW",2); window_route("GetParent",1); window_route("SetWindowLongA",3); window_route("SetWindowLongW",3);
    window_route("LoadCursorA",2); window_route("LoadCursorW",2); window_route("SetCursor",1); window_route("ShowCursor",1); window_route("ClipCursor",1); window_route("GetCursorPos",1); window_route("GetClipCursor",1);
    window_route("LoadIconA",2); window_route("LoadIconW",2); window_route("GetForegroundWindow",0); window_route("SetForegroundWindow",1);
    window_route("SetFocus",1); window_route("GetFocus",0); window_route("GetActiveWindow",0); window_route("IsWindowVisible",1); window_route("IsIconic",1);
    r.add("user32.dll", "PtInRect", Conv::Stdcall, 3, [count](Cpu& c) -> uint32_t {
        const uint32_t rect = c.arg(0);
        if (!rect) return 0;
        const int32_t left = int32_t(c.mem.r32(rect)), top = int32_t(c.mem.r32(rect + 4));
        const int32_t right = int32_t(c.mem.r32(rect + 8)), bottom = int32_t(c.mem.r32(rect + 12));
        count("PtInRect");
        const int32_t x = int32_t(c.arg(1)), y = int32_t(c.arg(2));
        return x >= left && x < right && y >= top && y < bottom;
    });
    window_route("PeekMessageA",5); window_route("PeekMessageW",5); window_route("GetMessageA",4); window_route("GetMessageW",4);
    window_route("TranslateMessage",1); window_route("DispatchMessageA",1); window_route("DispatchMessageW",1); window_route("PostQuitMessage",1);
    window_route("PostMessageA",4); window_route("PostMessageW",4); window_route("SendMessageA",4); window_route("SendMessageW",4); window_route("DefWindowProcA",4); window_route("DefWindowProcW",4);
    r.add("user32.dll", "SetTimer", Conv::Stdcall, 4, [count, set_timer](Cpu& c) -> uint32_t { count("SetTimer"); return set_timer(c); });
    r.add("user32.dll", "SetCoalescableTimer", Conv::Stdcall, 5, [count, set_timer](Cpu& c) -> uint32_t { count("SetCoalescableTimer"); return set_timer(c); });
    r.add("user32.dll", "KillTimer", Conv::Stdcall, 2, [count, kill_timer](Cpu& c) -> uint32_t { count("KillTimer"); return kill_timer(c); });
    // Window state, text, coordinate and keyboard routes served by the host's user32 records. A guest
    // window token resolves to its native HWND before the record call; no native handle reaches the guest.
    static constexpr uint32_t window_text_chars = 32768;  // one text read never allocates more than this
    static constexpr uint32_t map_points_max = 0x10000;   // MapWindowPoints marshals at most this many POINTs
    auto guest_thread = [](Cpu& c) { return c.mem.r32(c.fs_base + 0x24); };
    auto invalid_window = [](Cpu& c) -> uint32_t { c.mem.w32(c.fs_base + 0x34, 1400); return 0; };  // ERROR_INVALID_WINDOW_HANDLE
    // A text result of N characters writes N units plus the terminator; the host buffer never exceeds `capacity`.
    auto write_text = [](Cpu& c, uint32_t out, const Host::WindowCall& q, uint32_t capacity, unsigned unit) -> uint32_t {
        const int32_t result = int32_t(q.result);
        const uint32_t length = result > 0 ? std::min(uint32_t(result), capacity - 1) : 0;
        std::vector<uint8_t> text((size_t(length) + 1) * unit, 0);
        memcpy(text.data(), q.output.data(), std::min(size_t(length) * unit, q.output.size()));
        c.mem.write_bytes(out, text.data(), uint32_t(text.size())); return length;
    };
    r.add("user32.dll", "OffsetRect", Conv::Stdcall, 3, [count](Cpu& c) -> uint32_t {
        count("OffsetRect"); const uint32_t rect = c.arg(0); if (!rect) return 0;
        const uint32_t dx = c.arg(1), dy = c.arg(2);  // unsigned adds wrap exactly as the 32-bit result does
        const uint32_t edges[4] = {c.mem.r32(rect) + dx, c.mem.r32(rect + 4) + dy, c.mem.r32(rect + 8) + dx, c.mem.r32(rect + 12) + dy};
        for (uint32_t i = 0; i < 4; ++i) c.mem.w32(rect + i * 4, edges[i]);
        return 1;
    });
    for (const char* name : {"IsWindow", "IsWindowEnabled"})
        r.add("user32.dll", name, Conv::Stdcall, 1, [count, native_window, call_window, name](Cpu& c) -> uint32_t {
            count(name); const uintptr_t hwnd = native_window(c.arg(0));
            if (!hwnd) return 0;  // NULL or unknown: not a window, and not an error
            auto q = call_window(c, name, {hwnd}); return q.supported && q.result ? 1u : 0u;
        });
    r.add("user32.dll", "EnableWindow", Conv::Stdcall, 2, [count, native_window, call_window, invalid_window](Cpu& c) -> uint32_t {
        count("EnableWindow"); const uintptr_t hwnd = native_window(c.arg(0));
        if (!hwnd) return invalid_window(c);
        auto q = call_window(c, "EnableWindow", {hwnd, c.arg(1) ? 1u : 0u}); return q.supported && q.result ? 1u : 0u;
    });
    r.add("user32.dll", "GetDesktopWindow", Conv::Stdcall, 0, [&h, count, guest_window, call_window, guest_thread](Cpu& c) -> uint32_t {
        count("GetDesktopWindow"); auto q = call_window(c, "GetDesktopWindow", {});
        if (!q.supported || !q.result) return 0;
        const uint32_t token = guest_window(q.result); return token ? token : h.map_native_window(q.result, guest_thread(c));
    });
    for (const char* name : {"GetWindowTextW", "GetWindowTextA"})
        r.add("user32.dll", name, Conv::Stdcall, 3, [count, native_window, call_window, invalid_window, write_text, name](Cpu& c) -> uint32_t {
            count(name); const uint32_t out = c.arg(1); const int32_t max = int32_t(c.arg(2));
            if (!out || max <= 0) return 0;
            const uintptr_t hwnd = native_window(c.arg(0)); if (!hwnd) return invalid_window(c);
            const unsigned unit = name[strlen(name) - 1] == 'W' ? 2 : 1; const uint32_t chars = std::min(uint32_t(max), window_text_chars);
            auto q = call_window(c, name, {hwnd, 0, chars}, {}, size_t(chars) * unit);
            return q.supported ? write_text(c, out, q, chars, unit) : 0;
        });
    for (const char* name : {"GetWindowTextLengthW", "GetWindowTextLengthA"})
        r.add("user32.dll", name, Conv::Stdcall, 1, [count, native_window, call_window, invalid_window, name](Cpu& c) -> uint32_t {
            count(name); const uintptr_t hwnd = native_window(c.arg(0)); if (!hwnd) return invalid_window(c);
            auto q = call_window(c, name, {hwnd}); return q.supported ? uint32_t(int32_t(q.result)) : 0;
        });
    // The guest owns one process id and a thread id per guest thread: a window reports the guest thread that
    // created it (the caller's thread for a window the host made, such as the desktop), never a native id.
    r.add("user32.dll", "GetWindowThreadProcessId", Conv::Stdcall, 2, [&h, count, native_window, call_window, invalid_window, guest_thread](Cpu& c) -> uint32_t {
        count("GetWindowThreadProcessId"); const uint32_t token = c.arg(0), process = c.arg(1);
        const uintptr_t hwnd = native_window(token); if (!hwnd) return invalid_window(c);
        auto q = call_window(c, "GetWindowThreadProcessId", {hwnd});
        if (!q.supported) return 0;
        if (!q.result) return invalid_window(c);  // the host no longer knows the window: leave *process alone
        if (process) c.mem.w32(process, Host::process_id);
        auto thread = h.window_threads.find(token); return thread == h.window_threads.end() ? guest_thread(c) : thread->second;
    });
    r.add("user32.dll", "MapWindowPoints", Conv::Stdcall, 4, [count, native_window, call_window, invalid_window](Cpu& c) -> uint32_t {
        count("MapWindowPoints"); const uint32_t from = c.arg(0), to = c.arg(1), points = c.arg(2), n = c.arg(3);
        const uintptr_t native_from = native_window(from), native_to = native_window(to);  // HWND_DESKTOP (0) stays 0
        if ((from && !native_from) || (to && !native_to)) return invalid_window(c);
        if (points && n > map_points_max) { c.mem.w32(c.fs_base + 0x34, 87); return 0; }  // also keeps n * 8 from overflowing
        std::vector<uint8_t> bytes; if (points) bytes = c.mem.read_bytes(points, n * 8);
        auto q = call_window(c, "MapWindowPoints", {native_from, native_to, 0, n}, bytes, bytes.size());
        if (!q.supported) return 0;
        if (!bytes.empty() && q.output.size() == bytes.size()) c.mem.write_bytes(points, q.output.data(), uint32_t(bytes.size()));
        return uint32_t(q.result);
    });
    // The keyboard routes below answer from the host's input records when it has them. GetKeyState,
    // GetKeyboardState and MapVirtualKey keep their earlier neutral/table answers when it does not.
    auto try_window = [&h](const char* name, std::initializer_list<uintptr_t> args, size_t output_size = 0) {
        Host::WindowCall q{}; q.name = name; size_t i = 0; for (auto a : args) q.args[i++] = a;
        q.output.resize(output_size); if (h.window_call) h.window_call(q);
        return q;
    };
    auto neutral_key_state = r.map.at({"user32.dll", "getkeystate"}).fn;
    r.add("user32.dll", "GetKeyState", Conv::Stdcall, 1, [count, try_window, neutral_key_state](Cpu& c) -> uint32_t {
        auto q = try_window("GetKeyState", {c.arg(0)}); if (!q.supported) return neutral_key_state(c);
        count("GetKeyState"); return uint32_t(int32_t(int16_t(q.result)));
    });
    r.add("user32.dll", "GetAsyncKeyState", Conv::Stdcall, 1, [count, call_window](Cpu& c) -> uint32_t {
        count("GetAsyncKeyState"); auto q = call_window(c, "GetAsyncKeyState", {c.arg(0)});
        return q.supported ? uint32_t(int32_t(int16_t(q.result))) : 0;
    });
    r.add("user32.dll", "GetKeyboardState", Conv::Stdcall, 1, [count, try_window](Cpu& c) -> uint32_t {
        count("GetKeyboardState"); const uint32_t out = c.arg(0);
        if (!out) { c.mem.w32(c.fs_base + 0x34, 87); return 0; }
        auto q = try_window("GetKeyboardState", {0}, 256);
        std::vector<uint8_t> state(256, 0);  // without key records every key reads up
        if (q.supported) { if (!q.result || q.output.size() != state.size()) return 0; state = q.output; }
        c.mem.write_bytes(out, state.data(), uint32_t(state.size())); return 1;
    });
    auto table_map_virtual_key = r.map.at({"user32.dll", "mapvirtualkeyw"}).fn;
    for (const char* name : {"MapVirtualKeyW", "MapVirtualKeyA"})  // virtual keys carry no text: A and W agree
        r.add("user32.dll", name, Conv::Stdcall, 2, [count, try_window, table_map_virtual_key, name](Cpu& c) -> uint32_t {
            auto q = try_window(name, {c.arg(0), c.arg(1)}); if (!q.supported) return table_map_virtual_key(c);
            count(name); return uint32_t(q.result);
        });
    for (const char* name : {"GetKeyNameTextW", "GetKeyNameTextA"})
        r.add("user32.dll", name, Conv::Stdcall, 3, [count, call_window, write_text, name](Cpu& c) -> uint32_t {
            count(name); const uint32_t out = c.arg(1); const int32_t size = int32_t(c.arg(2));
            if (!out || size <= 0) return 0;
            const unsigned unit = name[strlen(name) - 1] == 'W' ? 2 : 1; const uint32_t chars = std::min(uint32_t(size), 256u);  // key names are short
            auto q = call_window(c, name, {c.arg(0), 0, chars}, {}, size_t(chars) * unit);
            return q.supported ? write_text(c, out, q, chars, unit) : 0;
        });
    // Cursor, capture, input and window-info routes forward to the host's user32 records with guest window tokens resolved
    // to native HWNDs; without a host record they fail with ERROR_CALL_NOT_IMPLEMENTED. Results that carry a native handle
    // or several values come back in q.args (TrackMouseEvent TME_QUERY: flags, HWND, hover time; GetCursorInfo: flags,
    // HCURSOR, x, y), so no native structure layout reaches the guest.
    r.add("user32.dll", "SetCursorPos", Conv::Stdcall, 2, [count, call_window](Cpu& c) -> uint32_t {
        count("SetCursorPos"); auto q = call_window(c, "SetCursorPos", {c.arg(0), c.arg(1)});
        return q.supported && q.result ? 1u : 0u;
    });
    r.add("user32.dll", "SetCapture", Conv::Stdcall, 1, [count, native_window, guest_window, call_window, invalid_window](Cpu& c) -> uint32_t {
        count("SetCapture"); const uintptr_t hwnd = native_window(c.arg(0)); if (!hwnd) return invalid_window(c);
        auto q = call_window(c, "SetCapture", {hwnd}); return q.supported ? guest_window(q.result) : 0;
    });
    r.add("user32.dll", "ReleaseCapture", Conv::Stdcall, 0, [count, call_window](Cpu& c) -> uint32_t {
        count("ReleaseCapture"); auto q = call_window(c, "ReleaseCapture", {}); return q.supported && q.result ? 1u : 0u;
    });
    // TRACKMOUSEEVENT is {cbSize = 16, dwFlags, hwndTrack, dwHoverTime}.
    r.add("user32.dll", "TrackMouseEvent", Conv::Stdcall, 1, [count, native_window, guest_window, call_window, invalid_window](Cpu& c) -> uint32_t {
        count("TrackMouseEvent"); const uint32_t tme = c.arg(0);
        if (!tme || c.mem.r32(tme) != 16) { c.mem.w32(c.fs_base + 0x34, 87); return 0; }
        const uint32_t flags = c.mem.r32(tme + 4);
        if (flags & 0x40000000u) {  // TME_QUERY: the structure receives the current tracking request
            auto q = call_window(c, "TrackMouseEvent", {flags, 0, 0});
            if (!q.supported || !q.result) return 0;
            c.mem.w32(tme + 4, uint32_t(q.args[0])); c.mem.w32(tme + 8, guest_window(q.args[1])); c.mem.w32(tme + 12, uint32_t(q.args[2])); return 1;
        }
        const uintptr_t hwnd = native_window(c.mem.r32(tme + 8)); if (!hwnd) return invalid_window(c);
        auto q = call_window(c, "TrackMouseEvent", {flags, hwnd, c.mem.r32(tme + 12)}); return q.supported && q.result ? 1u : 0u;
    });
    // CURSORINFO is {cbSize = 20, flags, hCursor, ptScreenPos}; the cursor handle becomes a guest user-handle token.
    r.add("user32.dll", "GetCursorInfo", Conv::Stdcall, 1, [count, call_window, user_handle](Cpu& c) -> uint32_t {
        count("GetCursorInfo"); const uint32_t info = c.arg(0);
        if (!info || c.mem.r32(info) != 20) { c.mem.w32(c.fs_base + 0x34, 87); return 0; }
        auto q = call_window(c, "GetCursorInfo", {});
        if (!q.supported || !q.result) return 0;
        c.mem.w32(info + 4, uint32_t(q.args[0])); c.mem.w32(info + 8, user_handle(q.args[1]));
        c.mem.w32(info + 12, uint32_t(q.args[2])); c.mem.w32(info + 16, uint32_t(q.args[3])); return 1;
    });
    // SendInput takes x86 INPUT records (28 bytes: type plus the largest of MOUSEINPUT/KEYBDINPUT/HARDWAREINPUT). The host
    // receives them unchanged, with their count in args[0], and returns how many it inserted.
    r.add("user32.dll", "SendInput", Conv::Stdcall, 3, [count, call_window](Cpu& c) -> uint32_t {
        count("SendInput"); const uint32_t n = c.arg(0), inputs = c.arg(1);
        if (c.arg(2) != 28 || !inputs || !n || n > 0x10000u) { c.mem.w32(c.fs_base + 0x34, 87); return 0; }
        auto q = call_window(c, "SendInput", {n, 0, 28}, c.mem.read_bytes(inputs, n * 28)); return q.supported ? uint32_t(q.result) : 0;
    });
    // WaitMessage returns at once while a guest thread message or timer is outstanding: those queues live here, where a
    // native wait cannot see them. Otherwise the host waits on the native queue.
    r.add("user32.dll", "WaitMessage", Conv::Stdcall, 0, [&h, count, call_window](Cpu& c) -> uint32_t {
        count("WaitMessage"); const uint32_t tid = c.fs_base ? c.mem.r32(c.fs_base + 0x24) : 0u;
        auto queued = h.thread_messages.find(tid);
        if (!h.timers.empty() || (queued != h.thread_messages.end() && !queued->second.empty())) return 1;
        auto q = call_window(c, "WaitMessage", {}); return q.supported && q.result ? 1u : 0u;
    });
    // WINDOWINFO (60 bytes) from the window's records: window and client rectangles in screen coordinates, styles, the
    // active-caption status, the border widths between the rectangles, the class atom this guest registered and WINVER 4.0.
    r.add("user32.dll", "GetWindowInfo", Conv::Stdcall, 2, [&h, count, native_window, call_window, invalid_window](Cpu& c) -> uint32_t {
        count("GetWindowInfo"); const uint32_t token = c.arg(0), info = c.arg(1);
        const uintptr_t hwnd = native_window(token); if (!hwnd) return invalid_window(c);
        if (!info) { c.mem.w32(c.fs_base + 0x34, 87); return 0; }
        auto window = call_window(c, "GetWindowRect", {hwnd, 0}, {}, 16), client = call_window(c, "GetClientRect", {hwnd, 0}, {}, 16);
        auto corner = call_window(c, "ClientToScreen", {hwnd, 0}, std::vector<uint8_t>(8, 0), 8);
        auto style = call_window(c, "GetWindowLongW", {hwnd, uintptr_t(-16)}), ex_style = call_window(c, "GetWindowLongW", {hwnd, uintptr_t(-20)});
        auto active = call_window(c, "GetActiveWindow", {});
        if (!window.supported || !window.result || window.output.size() < 16 || !client.supported || !client.result || client.output.size() < 16 ||
            !corner.supported || !corner.result || corner.output.size() < 8 || !style.supported || !ex_style.supported || !active.supported) return 0;
        int32_t outer[4], inner[4], origin[2];
        memcpy(outer, window.output.data(), 16); memcpy(inner, client.output.data(), 16); memcpy(origin, corner.output.data(), 8);
        const int32_t screen[4] = {origin[0], origin[1], origin[0] + inner[2] - inner[0], origin[1] + inner[3] - inner[1]};
        c.mem.w32(info, 60);
        for (uint32_t i = 0; i < 4; ++i) { c.mem.w32(info + 4 + i * 4, uint32_t(outer[i])); c.mem.w32(info + 20 + i * 4, uint32_t(screen[i])); }
        c.mem.w32(info + 36, uint32_t(style.result)); c.mem.w32(info + 40, uint32_t(ex_style.result)); c.mem.w32(info + 44, active.result == hwnd ? 1u : 0u);
        c.mem.w32(info + 48, uint32_t(std::max<int32_t>(0, screen[0] - outer[0])));
        c.mem.w32(info + 52, uint32_t(std::max<int32_t>(0, outer[3] - screen[3])));
        uint32_t atom = 0; auto meta = h.window_meta.find(token);
        if (meta != h.window_meta.end()) for (const auto& kv : h.window_class_atoms) if (kv.second == meta->second.class_name) { atom = kv.first; break; }
        c.mem.w(info + 56, atom, 2); c.mem.w(info + 58, 0x0400, 2); return 1;
    });
    // ChangeDisplaySettingsA cannot switch the display: only the mode EnumDisplaySettings reports exists. A NULL mode, or one
    // whose every set field matches it, succeeds without changing anything; dmDisplayFrequency 0 or 1 is the default rate.
    // Any other request is DISP_CHANGE_BADMODE. DEVMODEA: dmSize @36, dmFields @40, dmBitsPerPel @104, dmPelsWidth @108,
    // dmPelsHeight @112, dmDisplayFrequency @120.
    r.add("user32.dll", "ChangeDisplaySettingsA", Conv::Stdcall, 2, [&h, count](Cpu& c) -> uint32_t {
        count("ChangeDisplaySettingsA"); const uint32_t mode = c.arg(0);
        if (!mode) return 0;  // DISP_CHANGE_SUCCESSFUL: the registry mode is the current one
        if (c.mem.r(mode + 36, 2) < 124) return uint32_t(-5);  // DISP_CHANGE_BADPARAM: too short to hold the fields read here
        int width = 1280, height = 720;
        if (h.system_metrics) { h.system_metrics(0, width); h.system_metrics(1, height); }
#if defined(_WIN32)
        else {
            using Fn = int (WINAPI*)(int);
            static HMODULE user = LoadLibraryExW(L"user32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            auto fn = user ? reinterpret_cast<Fn>(reinterpret_cast<uintptr_t>(GetProcAddress(user, "GetSystemMetrics"))) : nullptr;
            if (fn) { width = fn(0); height = fn(1); }
        }
#endif
        const uint32_t fields = c.mem.r32(mode + 40), rate = c.mem.r32(mode + 120);
        const bool current = (!(fields & 0x40000u) || c.mem.r32(mode + 104) == 32) && (!(fields & 0x80000u) || c.mem.r32(mode + 108) == uint32_t(width)) &&
            (!(fields & 0x100000u) || c.mem.r32(mode + 112) == uint32_t(height)) && (!(fields & 0x400000u) || rate == 60 || rate <= 1);
        return current ? 0u : uint32_t(-2);
    });
    // CharUpperBuffA/CharLowerBuffA convert in place in the ANSI code page this surface reports (1252): ASCII, the Latin-1
    // letters and 1252's caron, ligature and y-diaeresis pairs (0x8A/0x9A, 0x8C/0x9C, 0x8E/0x9E, 0x9F/0xFF). They return the
    // number of bytes processed.
    for (bool upper : {true, false})
        r.add("user32.dll", upper ? "CharUpperBuffA" : "CharLowerBuffA", Conv::Stdcall, 2, [count, upper](Cpu& c) -> uint32_t {
            count(upper ? "CharUpperBuffA" : "CharLowerBuffA"); const uint32_t text = c.arg(0), length = c.arg(1);
            if (!text) return 0;
            for (uint32_t i = 0; i < length; ++i) {
                const uint8_t ch = c.mem.r8(text + i); uint8_t to = ch;
                if (upper) {
                    if ((ch >= 'a' && ch <= 'z') || (ch >= 0xE0 && ch <= 0xFE && ch != 0xF7)) to = uint8_t(ch - 32);
                    else if (ch == 0x9A || ch == 0x9C || ch == 0x9E) to = uint8_t(ch - 16);
                    else if (ch == 0xFF) to = 0x9F;
                } else {
                    if ((ch >= 'A' && ch <= 'Z') || (ch >= 0xC0 && ch <= 0xDE && ch != 0xD7)) to = uint8_t(ch + 32);
                    else if (ch == 0x8A || ch == 0x8C || ch == 0x8E) to = uint8_t(ch + 16);
                    else if (ch == 0x9F) to = 0xFF;
                }
                if (to != ch) c.mem.w8(text + i, to);
            }
            return length;
        });
    // Other frequent user32 imports in the ranked gap reports. These remain
    // explicit unsupported results until their input/output contracts can be
    // backed by the UWP record layer.
    r.add("user32.dll", "GetKeyboardType", Conv::Stdcall, 1, [count](Cpu& c) -> uint32_t {
        count("GetKeyboardType");
        switch (int32_t(c.arg(0))) {
            case 0: return 4;
            case 1: return 0;
            case 2: return 12;
            default: return 0;
        }
    });
    unavailable("GetDlgItem", 2);
    r.add("user32.dll", "AllowSetForegroundWindow", Conv::Stdcall, 1, [&h, count](Cpu& c) -> uint32_t {
        count("AllowSetForegroundWindow"); Host::WindowCall q{}; q.name="AllowSetForegroundWindow"; q.args[0]=c.arg(0);
        if (h.window_call) h.window_call(q);
        if (!q.supported) c.mem.w32(c.fs_base + 0x34, 120);
        return q.supported ? uint32_t(q.result) : 0;
    });
    r.add("user32.dll", "CallNextHookEx", Conv::Stdcall, 4, [&h, count](Cpu& c) -> uint32_t {
        count("CallNextHookEx");
        return h.call_next_msg_hook(c, c.arg(1), c.arg(2), c.arg(3));
    });
    unavailable("DialogBoxParamW", 5, uint32_t(-1));
    unavailable("EndDialog", 2);
    // RawInput. The host's user32 records own the live input feed (CoreWindow keyboard and mouse, XInput pads
    // as HID devices), so each call goes to host.window_call first in the host's Win64 layouts. The guest's
    // 32-bit layouts are translated here, and native hDevice / HRAWINPUT handles reach the guest as 32-bit
    // tokens (Host::RawHandleMap), so a handle above 4 GiB round-trips whole. A host without the records
    // (supported == false) falls back to the local virtual devices and packet ring.
    // The window_call contract follows uwph-u32c.dll: the in/out count or size of a call travels in args[]
    // (the host writes it back), failures report through q.last_error, and RIDI_DEVICENAME sizes are bytes
    // for the W form too; the guest-facing W size is converted to characters here.
    auto raw_call = [&h](const char* name, std::initializer_list<uintptr_t> args, const std::vector<uint8_t>& input = {}, size_t output_size = 0) {
        Host::WindowCall q{}; q.name = name; size_t i = 0; for (auto a : args) q.args[i++] = a;
        q.input = input; q.output.resize(output_size); if (h.window_call) h.window_call(q);
        return q;
    };
    auto raw_fail = [](Cpu& c, uint32_t error) -> uint32_t { c.mem.w32(c.fs_base + 0x34, error); return ~0u; };
    auto raw_err = [](const Host::WindowCall& q) { return q.last_error ? q.last_error : u32c_raw_input::err_invalid_parameter; };
    // A Win64 RAWINPUT (or RAWINPUTHEADER) as the 32-bit guest sees it: the header's pointer-sized fields
    // shrink, so the packet is 8 bytes shorter. The payload (RAWMOUSE, RAWKEYBOARD, RAWHID) is identical.
    auto raw_packet_to_guest = [&h](const uint8_t* src, size_t size) {
        if (size < sizeof(u32c_raw_input::RawInputHeader)) return std::vector<uint8_t>();  // callers check this; never underflow below
        u32c_raw_input::RawInputHeader native{}; std::memcpy(&native, src, sizeof native);
        const RawInputHeader32 header{native.dwType, native.dwSize >= 8 ? native.dwSize - 8 : 0,
            h.raw_device_handles.guest(native.hDevice), uint32_t(native.wParam)};
        std::vector<uint8_t> out(size - 8);
        std::memcpy(out.data(), &header, sizeof header);
        std::memcpy(out.data() + sizeof header, src + sizeof native, size - sizeof native);
        return out;
    };
    r.add("user32.dll", "GetRawInputDeviceList", Conv::Stdcall, 3, [&h, count, raw_call, raw_fail, raw_err](Cpu& c) -> uint32_t {
        count("GetRawInputDeviceList");
        const uint32_t list_ptr = c.arg(0), num_ptr = c.arg(1), size = c.arg(2);
        if (!num_ptr || size != sizeof(RawInputDeviceList32)) return raw_fail(c, u32c_raw_input::err_invalid_parameter);
        constexpr uint32_t native_size = sizeof(u32c_raw_input::RawInputDeviceList);
        const uint32_t guest_count = c.mem.r32(num_ptr);
        auto probe = raw_call("GetRawInputDeviceList", {0, 0, native_size});
        if (probe.supported) {
            if (uint32_t(probe.result) == ~0u) return raw_fail(c, raw_err(probe));
            const uint32_t n = uint32_t(probe.args[1]);
            if (!list_ptr) { c.mem.w32(num_ptr, n); return 0; }
            if (guest_count < n) { c.mem.w32(num_ptr, n); return raw_fail(c, u32c_raw_input::err_insufficient_buffer); }
            if (!n) return 0;
            auto q = raw_call("GetRawInputDeviceList", {1, n, native_size}, {}, size_t(n) * native_size);
            if (!q.supported || uint32_t(q.result) == ~0u || q.output.size() < size_t(n) * native_size) return raw_fail(c, raw_err(q));
            std::vector<RawInputDeviceList32> out(n);
            for (uint32_t i = 0; i < n; ++i) {
                u32c_raw_input::RawInputDeviceList d{}; std::memcpy(&d, q.output.data() + size_t(i) * native_size, native_size);
                out[i] = {h.raw_device_handles.guest(d.hDevice), d.dwType};
            }
            c.mem.write_bytes(list_ptr, out.data(), uint32_t(n * sizeof(RawInputDeviceList32)));
            return n;
        }
        uint32_t num = guest_count, err = 0;
        std::vector<RawInputDeviceList32> out(std::max<size_t>(1, h.raw_input.virtual_devices.size()));
        const uint32_t res = h.raw_input.device_list(list_ptr ? out.data() : nullptr, &num, size, err);
        c.mem.w32(num_ptr, num);
        if (res == ~0u) return raw_fail(c, err);
        if (list_ptr && res > 0) c.mem.write_bytes(list_ptr, out.data(), uint32_t(res * sizeof(RawInputDeviceList32)));
        return res;
    });
    r.add("user32.dll", "RegisterRawInputDevices", Conv::Stdcall, 3, [&h, count, native_window, raw_call, raw_err](Cpu& c) -> uint32_t {
        count("RegisterRawInputDevices");
        const uint32_t devs_ptr = c.arg(0), num = c.arg(1), size = c.arg(2);
        if (!devs_ptr || !num || size != sizeof(RawInputDevice32) || num > 4096u ||
            uint64_t(devs_ptr) + uint64_t(num) * size > 0x100000000ull ||
            !c.mem.range_accessible(devs_ptr, num * size, PROT_R)) {
            c.mem.w32(c.fs_base + 0x34, u32c_raw_input::err_invalid_parameter);
            return 0;
        }
        std::vector<RawInputDevice32> devs(num);
        const auto bytes = c.mem.read_bytes(devs_ptr, num * size);
        std::memcpy(devs.data(), bytes.data(), bytes.size());
        // A window token the guest invented maps to an invalid native handle, so the host reports it as it would
        // (ERROR_INVALID_WINDOW_HANDLE, or ERROR_INVALID_PARAMETER for a RIDEV_REMOVE that names a window).
        std::vector<uint8_t> packed(size_t(num) * sizeof(u32c_raw_input::RawInputDevice));
        for (uint32_t i = 0; i < num; ++i) {
            const uintptr_t target = devs[i].hwndTarget ? (native_window(devs[i].hwndTarget) ? native_window(devs[i].hwndTarget) : ~uintptr_t(0)) : 0;
            const u32c_raw_input::RawInputDevice d{devs[i].usUsagePage, devs[i].usUsage, devs[i].dwFlags, target};
            std::memcpy(packed.data() + size_t(i) * sizeof d, &d, sizeof d);
        }
        auto q = raw_call("RegisterRawInputDevices", {num, sizeof(u32c_raw_input::RawInputDevice)}, packed);
        if (q.supported) {
            if (!q.result) c.mem.w32(c.fs_base + 0x34, raw_err(q));
            return q.result ? 1u : 0u;
        }
        uint32_t err = 0;
        if (!h.raw_input.register_devices(devs.data(), num, size,
                [&native_window](uint32_t hwnd) { return native_window(hwnd) != 0; }, err)) {
            c.mem.w32(c.fs_base + 0x34, err);
            return 0;
        }
        return 1;
    });
    r.add("user32.dll", "GetRegisteredRawInputDevices", Conv::Stdcall, 3, [&h, count, raw_call, raw_fail, raw_err, guest_window](Cpu& c) -> uint32_t {
        count("GetRegisteredRawInputDevices");
        const uint32_t devs_ptr = c.arg(0), num_ptr = c.arg(1), size = c.arg(2);
        if (!num_ptr || size != sizeof(RawInputDevice32)) return raw_fail(c, u32c_raw_input::err_invalid_parameter);
        constexpr uint32_t native_size = sizeof(u32c_raw_input::RawInputDevice);
        uint32_t num = c.mem.r32(num_ptr), err = 0;
        const uint32_t host_num = std::min(num, 4096u);
        auto q = raw_call("GetRegisteredRawInputDevices", {host_num, devs_ptr ? 1u : 0u, native_size}, {}, devs_ptr ? size_t(host_num) * native_size : 0);
        if (q.supported) {
            c.mem.w32(num_ptr, uint32_t(q.args[0]));
            if (uint32_t(q.result) == ~0u) return raw_fail(c, raw_err(q));
            const uint32_t n = uint32_t(q.result);
            if (devs_ptr && n && q.output.size() >= size_t(n) * native_size) {
                std::vector<RawInputDevice32> out(n);
                for (uint32_t i = 0; i < n; ++i) {
                    u32c_raw_input::RawInputDevice d{}; std::memcpy(&d, q.output.data() + size_t(i) * native_size, native_size);
                    out[i] = {d.usUsagePage, d.usUsage, d.dwFlags, guest_window(d.hwndTarget)};
                }
                c.mem.write_bytes(devs_ptr, out.data(), uint32_t(n * sizeof(RawInputDevice32)));
            }
            return n;
        }
        std::vector<RawInputDevice32> out(std::max<size_t>(1, h.raw_input.devices.size()));
        const uint32_t res = h.raw_input.get_registered_devices(devs_ptr ? out.data() : nullptr, &num, size, err);
        c.mem.w32(num_ptr, num);
        if (res == ~0u) return raw_fail(c, err);
        if (devs_ptr && res > 0) c.mem.write_bytes(devs_ptr, out.data(), uint32_t(res * sizeof(RawInputDevice32)));
        return res;
    });
    r.add("user32.dll", "GetRawInputData", Conv::Stdcall, 5, [&h, count, raw_call, raw_fail, raw_err, raw_packet_to_guest](Cpu& c) -> uint32_t {
        count("GetRawInputData");
        const uint32_t handle = c.arg(0), cmd = c.arg(1), data_ptr = c.arg(2), size_ptr = c.arg(3), header_size = c.arg(4);
        if (!size_ptr || header_size != sizeof(RawInputHeader32)) return raw_fail(c, u32c_raw_input::err_invalid_parameter);
        const uint32_t guest_size = c.mem.r32(size_ptr);
        constexpr uint32_t native_header = sizeof(u32c_raw_input::RawInputHeader);
        if (const uintptr_t native = h.raw_input_handles.native(handle)) {
            auto q = raw_call("GetRawInputData", {native, cmd, 0, 0, native_header});
            if (!q.supported) return raw_fail(c, 120);  // the host lost its records since it issued this handle
            if (uint32_t(q.result) == ~0u) return raw_fail(c, raw_err(q));
            const uint32_t native_size = uint32_t(q.args[3]), needed = native_size >= 8 ? native_size - 8 : 0;
            if (!data_ptr) { c.mem.w32(size_ptr, needed); return 0; }
            if (guest_size < needed) { c.mem.w32(size_ptr, needed); return raw_fail(c, u32c_raw_input::err_insufficient_buffer); }
            auto got = raw_call("GetRawInputData", {native, cmd, 1, native_size, native_header}, {}, native_size);
            if (!got.supported || uint32_t(got.result) == ~0u || native_size < native_header || got.output.size() < native_size) return raw_fail(c, raw_err(got));
            const auto packet = raw_packet_to_guest(got.output.data(), native_size);
            c.mem.write_bytes(data_ptr, packet.data(), uint32_t(packet.size()));
            c.mem.w32(size_ptr, uint32_t(packet.size()));
            return uint32_t(packet.size());
        }
        uint32_t size = guest_size, err = 0;
        size_t buf_size = sizeof(RawInputHeader32);
        for (const auto& p : h.raw_input.ring) {
            if (p.handle == handle) { buf_size = std::max(buf_size, p.bytes.size()); break; }
        }
        std::vector<uint8_t> buf(buf_size);
        const uint32_t res = h.raw_input.get_data(handle, cmd, data_ptr ? buf.data() : nullptr, &size, header_size, err);
        if (res == ~0u) {
            if (err == u32c_raw_input::err_insufficient_buffer) c.mem.w32(size_ptr, size);
            return raw_fail(c, err);
        }
        c.mem.w32(size_ptr, size);
        if (data_ptr && res > 0) c.mem.write_bytes(data_ptr, buf.data(), res);
        return res;
    });
    r.add("user32.dll", "GetRawInputBuffer", Conv::Stdcall, 3, [&h, count, raw_call, raw_fail, raw_err, raw_packet_to_guest](Cpu& c) -> uint32_t {
        count("GetRawInputBuffer");
        const uint32_t data_ptr = c.arg(0), size_ptr = c.arg(1), header_size = c.arg(2);
        if (!size_ptr || header_size != sizeof(RawInputHeader32)) return raw_fail(c, u32c_raw_input::err_invalid_parameter);
        const uint32_t capacity = c.mem.r32(size_ptr);
        constexpr uint32_t native_header = sizeof(u32c_raw_input::RawInputHeader);
        // A host probe (capacity 0) never consumes: it reports ERROR_INSUFFICIENT_BUFFER with the next packet's
        // size, or succeeds with nothing when the queue is empty. Packets are then taken one at a time, so the
        // guest's 4-byte-aligned buffer, not the host's 8-byte stride, decides how many are consumed.
        auto probe = [&]() { return raw_call("GetRawInputBuffer", {1, 0, native_header}); };
        auto first = probe();
        if (first.supported) {
            const bool pending = int32_t(first.result) < 0 && first.last_error == u32c_raw_input::err_insufficient_buffer;
            if (int32_t(first.result) < 0 && !pending) return raw_fail(c, raw_err(first));
            if (!data_ptr) {
                const uint32_t native_size = pending ? uint32_t(first.args[1]) : 0;
                c.mem.w32(size_ptr, native_size >= 8 ? native_size - 8 : 0);
                return 0;
            }
            // The destination must be writable before any packet is consumed.
            if (uint64_t(data_ptr) + capacity > 0x100000000ull || !c.mem.range_accessible(data_ptr, capacity, PROT_W))
                return raw_fail(c, 998);  // ERROR_NOACCESS
            std::vector<uint8_t> staged; uint32_t packets = 0;
            for (auto p = first; int32_t(p.result) < 0; p = probe()) {
                if (p.last_error != u32c_raw_input::err_insufficient_buffer) { if (!packets) return raw_fail(c, raw_err(p)); break; }
                const uint32_t native_size = uint32_t(p.args[1]), guest_packet = native_size >= native_header ? native_size - 8 : 0;
                if (!guest_packet) break;
                if (guest_packet > capacity || staged.size() > capacity - guest_packet) {
                    if (!packets) { c.mem.w32(size_ptr, guest_packet); return raw_fail(c, u32c_raw_input::err_insufficient_buffer); }
                    break;
                }
                auto got = raw_call("GetRawInputBuffer", {1, native_size, native_header}, {}, native_size);
                if (!got.supported || int32_t(got.result) != 1 || got.output.size() < native_size) break;
                const auto packet = raw_packet_to_guest(got.output.data(), native_size);
                staged.insert(staged.end(), packet.begin(), packet.end());
                const size_t aligned = (staged.size() + 3u) & ~size_t(3);  // 32-bit RAWINPUT_ALIGN
                if (aligned <= capacity) staged.resize(aligned, 0);
                ++packets;
            }
            if (!staged.empty()) c.mem.write_bytes(data_ptr, staged.data(), uint32_t(staged.size()));
            return packets;
        }
        uint32_t size = capacity, err = 0, written = 0;
        const uint32_t tid = c.fs_base ? c.mem.r32(c.fs_base + 0x24) : 0u;
        // The destination must be writable before any packet leaves the ring.
        if (data_ptr && (uint64_t(data_ptr) + capacity > 0x100000000ull || !c.mem.range_accessible(data_ptr, capacity, PROT_W)))
            return raw_fail(c, 998);  // ERROR_NOACCESS
        size_t max_bytes = 1;
        for (const auto& p : h.raw_input.ring) {
            if (p.inBuffer && p.thread == tid) max_bytes += (p.header.dwSize + 3u) & ~3u;
        }
        std::vector<uint8_t> buf(data_ptr ? std::max<size_t>(1, std::min<size_t>(size, max_bytes)) : 1);
        std::vector<uint32_t> consumed;
        const uint32_t res = h.raw_input.get_buffer(tid, data_ptr ? buf.data() : nullptr, &size, header_size, err, consumed, &written);
        if (res == ~0u) {
            if (err == u32c_raw_input::err_insufficient_buffer) c.mem.w32(size_ptr, size);
            return raw_fail(c, err);
        }
        if (!data_ptr) c.mem.w32(size_ptr, size);
        if (data_ptr && written > 0) c.mem.write_bytes(data_ptr, buf.data(), written);
        if (!consumed.empty()) {
            auto qit = h.thread_messages.find(tid);
            if (qit != h.thread_messages.end()) {
                auto& dq = qit->second;
                dq.erase(std::remove_if(dq.begin(), dq.end(), [&](const Host::ThreadMessage& m) {
                    return m.message == 0x00ffu && std::find(consumed.begin(), consumed.end(), m.lp) != consumed.end();
                }), dq.end());
            }
        }
        return res;
    });
    for (bool wide : {false, true}) {
        const char* name = wide ? "GetRawInputDeviceInfoW" : "GetRawInputDeviceInfoA";
        r.add("user32.dll", name, Conv::Stdcall, 4, [&h, count, name, wide, raw_call, raw_fail, raw_err](Cpu& c) -> uint32_t {
            count(name);
            const uint32_t handle = c.arg(0), cmd = c.arg(1), data_ptr = c.arg(2), size_ptr = c.arg(3);
            if (!size_ptr) return raw_fail(c, u32c_raw_input::err_invalid_parameter);
            const uint32_t guest_size = c.mem.r32(size_ptr);
            // RIDI_DEVICENAME sizes count characters (UTF-16 units for W, ANSI bytes for A) and include the NUL;
            // every other command counts bytes.
            const bool name_command = cmd == u32c_raw_input::ridi_device_name;
            const uint32_t unit = wide && name_command ? 2u : 1u;
            if (const uintptr_t native = h.raw_device_handles.native(handle)) {
                auto q = raw_call(name, {native, cmd, 0, 0});
                if (!q.supported) return raw_fail(c, 120);  // the host lost its records since it issued this handle
                if (uint32_t(q.result) == ~0u) return raw_fail(c, raw_err(q));
                const uint32_t native_bytes = uint32_t(q.args[3]), units = native_bytes / unit;
                if (!data_ptr) { c.mem.w32(size_ptr, units); return 0; }
                if (guest_size < units) { c.mem.w32(size_ptr, units); return raw_fail(c, u32c_raw_input::err_insufficient_buffer); }
                if (!units) { c.mem.w32(size_ptr, 0); return 0; }
                if (cmd == u32c_raw_input::ridi_device_info && c.mem.r32(data_ptr) != sizeof(RidDeviceInfo32))
                    return raw_fail(c, u32c_raw_input::err_invalid_parameter);
                auto got = raw_call(name, {native, cmd, 1, native_bytes}, {}, native_bytes);
                if (!got.supported || uint32_t(got.result) == ~0u || got.output.size() < native_bytes) return raw_fail(c, raw_err(got));
                if (cmd == u32c_raw_input::ridi_device_info && native_bytes >= 4) { const uint32_t cb = sizeof(RidDeviceInfo32); std::memcpy(got.output.data(), &cb, 4); }
                c.mem.write_bytes(data_ptr, got.output.data(), native_bytes);
                c.mem.w32(size_ptr, units);
                return units;
            }
            uint32_t size = guest_size, err = 0;
            // The caller's RID_DEVICE_INFO.cbSize is read only once the buffer is known to be large enough to hold it.
            uint32_t info_cbsize = sizeof(RidDeviceInfo32);
            if (data_ptr && cmd == u32c_raw_input::ridi_device_info && size >= sizeof(RidDeviceInfo32)) info_cbsize = c.mem.r32(data_ptr);
            size_t max_bytes = sizeof(RidDeviceInfo32);
            for (const auto& d : h.raw_input.virtual_devices) {
                if (d.handle == handle) {
                    max_bytes = std::max<size_t>(max_bytes, (d.name.size() + 1) * (wide ? 2u : 1u));
                    max_bytes = std::max<size_t>(max_bytes, d.preparsed_data.size());
                    break;
                }
            }
            std::vector<uint8_t> buf(max_bytes);
            const uint32_t res = h.raw_input.device_info(handle, cmd, wide, data_ptr ? buf.data() : nullptr, &size, err, info_cbsize);
            c.mem.w32(size_ptr, size);
            if (res == ~0u) return raw_fail(c, err);
            if (data_ptr && res > 0) c.mem.write_bytes(data_ptr, buf.data(), size_t(res) * unit);
            return res;
        });
    }
    r.add("user32.dll", "LoadStringW", Conv::Stdcall, 4, [&h, count](Cpu& c) -> uint32_t {
        count("LoadStringW");
        const uint32_t base = c.arg(0) ? c.arg(0) : h.image_base;
        const uint32_t id = c.arg(1), buffer = c.arg(2), capacity = c.arg(3);
        if (!buffer || int32_t(capacity) < 0 || id > 0xffffu) {
            c.mem.w32(c.fs_base + 0x34, 87);
            return 0;
        }
        auto fail_empty = [&](uint32_t err) -> uint32_t {
            if (int32_t(capacity) > 0 && c.mem.range_accessible(buffer, 2, PROT_W)) c.mem.w(buffer, 0, 2);
            c.mem.w32(c.fs_base + 0x34, err);
            return 0;
        };
        PeResources pe(c.mem, base);
        if (!pe.ok) return fail_empty(1813);
        const uint64_t te = pe.find(0, false, 6, {});
        uint64_t types = 0;
        if (!te || !pe.subdir(te, types)) return fail_empty(1813);
        const uint64_t ne = pe.find(types, false, id / 16u + 1u, {});
        uint64_t langs = 0;
        if (!ne || !pe.subdir(ne, langs)) return fail_empty(1814);
        uint32_t named = 0, ids = 0;
        if (!pe.table(langs, named, ids)) return fail_empty(1814);
        uint64_t chosen = 0, neutral = 0, english = 0, first = 0;
        for (uint32_t i = 0; i < named + ids; ++i) {
            const uint64_t e = langs + 16 + uint64_t(i) * 8; uint32_t lid = 0;
            if (!pe.get32(e, lid) || (lid & 0x80000000u)) continue;
            const uint16_t lang = uint16_t(lid);
            if (!first) first = e;
            if (lang == 0) neutral = e;
            if (lang == 0x0409u) english = e;
        }
        chosen = neutral ? neutral : (english ? english : first);
        uint32_t data = 0, size = 0;
        if (!chosen || !pe.leaf(chosen, data, size)) return fail_empty(1814);
        uint32_t offset = 0;
        for (uint32_t i = 0; i < 16; ++i) {
            if (uint64_t(offset) + 2 > size) return fail_empty(1814);
            const uint32_t length = uint32_t(c.mem.r(data + offset, 2));
            offset += 2;
            if (uint64_t(offset) + uint64_t(length) * 2 > size) return fail_empty(1814);
            if (i == (id % 16u)) {
                if (!capacity) {
                    c.mem.w32(buffer, data + offset);
                    c.mem.w32(c.fs_base + 0x34, 0);
                    return length;
                }
                const uint32_t copied = std::min<uint32_t>(length, capacity - 1);
                for (uint32_t j = 0; j < copied; ++j)
                    c.mem.w(buffer + j * 2, c.mem.r(data + offset + j * 2, 2), 2);
                c.mem.w(buffer + copied * 2, 0, 2);
                c.mem.w32(c.fs_base + 0x34, 0);
                return copied;
            }
            offset += length * 2;
        }
        return fail_empty(1814);
    });
    auto msg_wait = [&h, count, pump_timers](Cpu& c, uint32_t n_count, uint32_t handles, bool wait_all, uint32_t timeout, uint32_t wake_mask, uint32_t flags) -> uint32_t {
        if (n_count > 63u || (n_count && !handles) || (flags & ~7u)) {
            c.mem.w32(c.fs_base + 0x34, 87);
            return 0xFFFFFFFFu;
        }
        auto wake_ready = [&]() -> bool {
            if (!wake_mask) return false;
            pump_timers();
            const uint32_t tid = c.fs_base ? c.mem.r32(c.fs_base + 0x24) : 0u;
            if (tid) {
                auto qit = h.thread_messages.find(tid);
                if (qit != h.thread_messages.end()) {
                    for (const auto& m : qit->second) {
                        // A message PeekMessage(PM_NOREMOVE) already reported is old input: only MWMO_INPUTAVAILABLE wakes for it.
                        if (m.seen && !(flags & 4u)) continue;
                        if (m.message == 0x00ffu && (wake_mask & 0x0400u)) return true;
                        if (m.message == 0x0113u && (wake_mask & 0x0010u)) return true;
                        if (m.message != 0x00ffu && m.message != 0x0113u && (wake_mask & 0x0108u)) return true;
                    }
                }
            }
            if (wake_mask & 0x0010u) {
                for (const auto& timer : h.timers)
                    if (timer.pending) return true;  // thread and window timers both raise QS_TIMER
            }
            if (h.window_call) {
                Host::WindowCall q{};
                q.name = "PeekMessageW";
                q.args[0] = 0; q.args[1] = 0; q.args[2] = 0; q.args[3] = 0;
                q.args[4] = (wake_mask & 0xffffu) << 16;
                q.output.resize(32);
                h.window_call(q);
                if (q.supported && q.result) return true;
            }
            return false;
        };
        c.wait_heartbeat(timeout);  // the caller's real interval, before the 0-timeout polls below
        // A worker's INFINITE wait may park only after this slice: window messages from host threads can still arrive.
        const auto worker_park_at = std::chrono::steady_clock::now() + std::chrono::milliseconds(Host::WORKER_PARK_SLICE_MS);
        if (n_count && !h.sync_wait_multiple_fn) {
            c.mem.w32(c.fs_base + 0x34, 120);
            return 0xFFFFFFFFu;
        }
        if (wait_all && n_count && !wake_mask)
            return h.sync_wait_multiple_fn(c, n_count, handles, true, timeout, true);
        if (!wait_all && n_count && !wake_mask)
            return h.sync_wait_multiple_fn(c, n_count, handles, false, timeout, true);
        if (n_count == 0) {
            if (h.sync_wait_multiple_fn) {
                if (!wake_mask) return h.sync_wait_multiple_fn(c, 0, 0, wait_all, timeout, true);
                h.sync_wait_multiple_fn(c, 0, 0, false, 0, true);
            } else if (!wake_mask) {
                if (timeout == 0xFFFFFFFFu) { c.mem.w32(c.fs_base + 0x34, 120); return 0xFFFFFFFFu; }
                if (timeout) std::this_thread::sleep_for(std::chrono::milliseconds(timeout));
                return 258u;
            }
            if (wake_ready()) return 0u;
            if (!timeout) return 258u;
            const auto deadline = timeout == 0xFFFFFFFFu ? std::chrono::steady_clock::time_point{} :
                std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout);
            for (;;) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                if (h.sync_wait_multiple_fn) h.sync_wait_multiple_fn(c, 0, 0, false, 0, true);
                if (wake_ready()) return 0u;
                if (timeout == 0xFFFFFFFFu && h.park_worker_fn && std::chrono::steady_clock::now() >= worker_park_at) h.park_worker_fn("MsgWaitForMultipleObjects");
                if (timeout != 0xFFFFFFFFu && std::chrono::steady_clock::now() >= deadline) return 258u;
            }
        }
        const auto deadline = timeout == 0xFFFFFFFFu ? std::chrono::steady_clock::time_point{} :
            std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout);
        if (wait_all) {
            // Reject bad or duplicated handles without touching any object: a probing wait would consume
            // auto-reset events, semaphore counts and mutexes. The mutating wait runs only once the wake
            // condition already holds, so each object is acquired at most once, and only when all are signaled.
            if (h.sync_validate_handles_fn && h.sync_validate_handles_fn(c, n_count, handles, true) == 0xFFFFFFFFu) return 0xFFFFFFFFu;
            for (;;) {
                h.sync_wait_multiple_fn(c, 0, 0, false, 0, true);  // let pending guest threads run (they may post the message)
                if (wake_ready()) {
                    const uint32_t res = h.sync_wait_multiple_fn(c, n_count, handles, true, 0, true);
                    if (res != 258u) return res;
                }
                if (!timeout || (timeout != 0xFFFFFFFFu && std::chrono::steady_clock::now() >= deadline)) return 258u;
                if (timeout == 0xFFFFFFFFu && h.park_worker_fn && std::chrono::steady_clock::now() >= worker_park_at) h.park_worker_fn("MsgWaitForMultipleObjects");
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        const uint32_t initial = h.sync_wait_multiple_fn(c, n_count, handles, false, 0, true);
        if (initial != 258u) return initial;
        if (wake_ready()) return n_count;
        if (!timeout) return 258u;
        for (;;) {
            uint32_t slice = 1;
            if (timeout != 0xFFFFFFFFu) {
                const auto now = std::chrono::steady_clock::now();
                if (now >= deadline) return 258u;
                const int64_t rem = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
                slice = uint32_t(std::clamp<int64_t>(rem, 1, 1));
            }
            const uint32_t res = h.sync_wait_multiple_fn(c, n_count, handles, false, slice, true);
            if (res != 258u) return res;
            if (wake_ready()) return n_count;
            if (timeout == 0xFFFFFFFFu && h.park_worker_fn && std::chrono::steady_clock::now() >= worker_park_at) h.park_worker_fn("MsgWaitForMultipleObjects");
            if (timeout != 0xFFFFFFFFu && std::chrono::steady_clock::now() >= deadline) return 258u;
        }
    };
    r.add("user32.dll", "MsgWaitForMultipleObjects", Conv::Stdcall, 5, [count, msg_wait](Cpu& c) -> uint32_t {
        count("MsgWaitForMultipleObjects");
        return msg_wait(c, c.arg(0), c.arg(1), c.arg(2) != 0, c.arg(3), c.arg(4), 0);
    });
    r.add("user32.dll", "MsgWaitForMultipleObjectsEx", Conv::Stdcall, 5, [&h, count, msg_wait](Cpu& c) -> uint32_t {
        count("MsgWaitForMultipleObjectsEx");
        const uint32_t flags = c.arg(4);
        if ((flags & 2u) && h.drain_apcs_fn && h.drain_apcs_fn(c)) return 0xC0u;  // MWMO_ALERTABLE: WAIT_IO_COMPLETION
        return msg_wait(c, c.arg(0), c.arg(1), (flags & 1u) != 0, c.arg(2), c.arg(3), flags);
    });
    r.add("user32.dll", "BeginPaint", Conv::Stdcall, 2, [&h, count, native_window](Cpu& c) -> uint32_t {
        count("BeginPaint");
        const uint32_t hwnd_tok = c.arg(0), ps = c.arg(1);
        const uintptr_t native = native_window(hwnd_tok);
        if (!native) { c.mem.w32(c.fs_base + 0x34, 1400); return 0; }
        if (!ps || uint64_t(ps) + 64 > 0x100000000ull || !c.mem.range_accessible(ps, 64, PROT_W)) {
            c.mem.w32(c.fs_base + 0x34, 87); return 0;
        }
        Host::WindowCall q{}; q.name = "GetClientRect"; q.args[0] = native; q.output.resize(16);
        if (h.window_call) h.window_call(q);
        if (!q.supported || !q.result || q.output.size() < 16) {
            c.mem.w32(c.fs_base + 0x34, !q.supported ? 120 : 1400);
            return 0;
        }
        if (!h.get_dc) { c.mem.w32(c.fs_base + 0x34, 120); return 0; }
        const uintptr_t ndc = h.get_dc(native);
        if (!ndc) { c.mem.w32(c.fs_base + 0x34, 6); return 0; }
        do {
            if (++h.gl_handle_serial < 0xE0000000u) h.gl_handle_serial = 0xE0000000u;
        } while (h.dc_handles.count(h.gl_handle_serial) || h.gl_contexts.count(h.gl_handle_serial));
        const uint32_t dc = h.gl_handle_serial;
        h.dc_handles[dc] = ndc;
        int32_t rect[4]{};
        std::memcpy(rect, q.output.data(), 16);
        const uint8_t zero[64]{};
        c.mem.write_bytes(ps, zero, 64);
        c.mem.w32(ps, dc);
        c.mem.w32(ps + 4, 1);
        c.mem.w32(ps + 16, uint32_t(rect[2] - rect[0]));
        c.mem.w32(ps + 20, uint32_t(rect[3] - rect[1]));
        return dc;
    });
    unavailable("CheckDlgButton", 3);
    unavailable("CheckRadioButton", 4);
    unavailable("CreateDialogParamA", 5);
    unavailable("DialogBoxParamA", 5, uint32_t(-1));
    r.add("user32.dll", "EndPaint", Conv::Stdcall, 2, [&h, count, native_window](Cpu& c) -> uint32_t {
        count("EndPaint");
        const uint32_t hwnd_tok = c.arg(0), ps = c.arg(1);
        const uintptr_t native = native_window(hwnd_tok);
        if (!native) { c.mem.w32(c.fs_base + 0x34, 1400); return 0; }
        if (!ps || uint64_t(ps) + 4 > 0x100000000ull || !c.mem.range_accessible(ps, 4, PROT_R)) {
            c.mem.w32(c.fs_base + 0x34, 87); return 0;
        }
        const uint32_t dc = c.mem.r32(ps);
        auto it = h.dc_handles.find(dc);
        if (it == h.dc_handles.end() || !h.release_dc || !h.release_dc(native, it->second)) {
            c.mem.w32(c.fs_base + 0x34, 6); return 0;
        }
        h.dc_handles.erase(it);
        return 1;
    });
    r.add("user32.dll", "FindWindowA", Conv::Stdcall, 2, [&h, count](Cpu& c) -> uint32_t {
        count("FindWindowA");
        const uint32_t class_arg = c.arg(0), title_arg = c.arg(1);
        bool have_class = false;
        std::u16string wanted_class;
        if (class_arg) {
            have_class = true;
            if (class_arg <= 0xffffu) {
                auto it = h.window_class_atoms.find(class_arg);
                if (it == h.window_class_atoms.end()) return 0;
                wanted_class = it->second;
            } else {
                const std::string cls = c.mem.read_cstr(class_arg, 32768);
                wanted_class.assign(cls.begin(), cls.end());
            }
        }
        bool have_title = false;
        std::u16string wanted_title;
        if (title_arg) {
            have_title = true;
            const std::string ttl = c.mem.read_cstr(title_arg, 32768);
            wanted_title.assign(ttl.begin(), ttl.end());
        }
        auto ieq = [](const std::u16string& a, const std::u16string& b) {
            if (a.size() != b.size()) return false;
            for (size_t i = 0; i < a.size(); ++i) {
                char16_t ca = a[i], cb = b[i];
                if (ca >= u'A' && ca <= u'Z') ca = char16_t(ca + 32);
                if (cb >= u'A' && cb <= u'Z') cb = char16_t(cb + 32);
                if (ca != cb) return false;
            }
            return true;
        };
        static const std::u16string empty_u16;
        for (const auto& kv : h.window_handles) {
            if (!kv.second) continue;
            auto mit = h.window_meta.find(kv.first);
            const std::u16string& wcls = (mit != h.window_meta.end()) ? mit->second.class_name : empty_u16;
            const std::u16string& wttl = (mit != h.window_meta.end()) ? mit->second.title : empty_u16;
            if (mit != h.window_meta.end() && mit->second.child) continue;  // FindWindow searches top-level windows only
            if (have_class && !ieq(wcls, wanted_class)) continue;
            if (have_title && !ieq(wttl, wanted_title)) continue;
            return kv.first;
        }
        return 0;
    });
    unavailable("GetDlgCtrlID", 1);
    unavailable("GetDlgItemTextA", 4);
    // The host's records answer when they have the call; otherwise the last active popup is the newest live popup
    // the window owns (a window token grows with creation order), and the window itself when it owns none.
    r.add("user32.dll", "GetLastActivePopup", Conv::Stdcall, 1, [&h, count, native_window, guest_window](Cpu& c) -> uint32_t {
        count("GetLastActivePopup");
        const uint32_t token = c.arg(0);
        const uintptr_t native = native_window(token);
        if (!native) {
            c.mem.w32(c.fs_base + 0x34, 1400);
            return 0;
        }
        Host::WindowCall q{}; q.name = "GetLastActivePopup"; q.args[0] = native;
        if (h.window_call) h.window_call(q);
        if (q.supported) { const uint32_t popup = guest_window(q.result); return popup ? popup : token; }
        uint32_t last = 0;
        for (const auto& kv : h.window_meta)
            if (kv.second.owner == token && !kv.second.child && h.window_handles.count(kv.first) && kv.first > last) last = kv.first;
        return last ? last : token;
    });
    unavailable("IsDlgButtonChecked", 2);
    r.add("user32.dll", "PostThreadMessageA", Conv::Stdcall, 4, [&h, count, timer_now](Cpu& c) -> uint32_t {
        count("PostThreadMessageA");
        const uint32_t target_tid = c.arg(0);
        const uint32_t current_tid = c.fs_base ? c.mem.r32(c.fs_base + 0x24) : 0u;
        // A known guest thread: the caller, one that already pumps messages, one that owns a window, or one the guest created.
        bool known = target_tid && (target_tid == current_tid || h.known_thread_ids.count(target_tid) || (h.thread_exists && h.thread_exists(target_tid)));
        for (const auto& kv : h.window_threads) if (kv.second == target_tid) known = true;
        if (!known) {
            c.mem.w32(c.fs_base + 0x34, 1444); // ERROR_INVALID_THREAD_ID
            return 0;
        }
        auto& queue = h.thread_messages[target_tid];
        if (queue.size() >= Host::thread_message_quota) {
            c.mem.w32(c.fs_base + 0x34, 1816); // ERROR_NOT_ENOUGH_QUOTA
            return 0;
        }
        queue.push_back({target_tid, c.arg(1), c.arg(2), c.arg(3), uint32_t(timer_now())});
        return 1;
    });
    unavailable("SendDlgItemMessageA", 5);
    unavailable("SetDlgItemTextA", 3);
    r.add("user32.dll", "SetRect", Conv::Stdcall, 5, [count](Cpu& c) -> uint32_t {
        count("SetRect"); const uint32_t rect = c.arg(0); if (!rect) return 0;
        c.mem.w32(rect, c.arg(1)); c.mem.w32(rect + 4, c.arg(2));
        c.mem.w32(rect + 8, c.arg(3)); c.mem.w32(rect + 12, c.arg(4)); return 1;
    });
    // wvsprintfA formats the same way, reading its arguments from the guest va_list (consecutive 32-bit slots).
    auto format_wsprintf_a = [&h, count](Cpu& c, const char* name, bool from_list) -> uint32_t {
        count(name);
        const uint32_t dst = c.arg(0), fmt_ptr = c.arg(1);
        if (!dst || !fmt_ptr || !c.mem.range_accessible(fmt_ptr, 1, PROT_R)) {
            c.mem.w32(c.fs_base + 0x34, 87);
            return 0;
        }
        constexpr size_t limit = 1023;
        const std::string fmt = c.mem.read_cstr(fmt_ptr, 65536);
        unsigned arg_idx = 2;
        auto next = [&]() -> uint32_t { const unsigned i = arg_idx++; return from_list ? c.mem.r32(c.arg(2) + (i - 2) * 4) : c.arg(i); };
        auto parse_num = [&](size_t& pos) -> unsigned {
            unsigned n = 0;
            while (pos < fmt.size() && fmt[pos] >= '0' && fmt[pos] <= '9')
                n = std::min(2048u, n * 10u + unsigned(fmt[pos++] - '0'));
            return n;
        };
        auto emit_field = [&](std::string& out, const std::string& text, unsigned width, bool left) {
            size_t pad = width > text.size() ? width - text.size() : 0;
            if (!left) while (pad-- && out.size() < limit) out.push_back(' ');
            if (out.size() < limit) out.append(text.data(), std::min(text.size(), limit - out.size()));
            if (left) while (width-- > text.size() && out.size() < limit) out.push_back(' ');
        };
        auto wide_to_ansi = [&h](const std::vector<uint8_t>& utf16) -> std::string {
            if (utf16.empty()) return {};
            if (h.nls_call) {
                Host::NlsRequest req{};
                req.operation = Host::NlsOperation::WideCharToMultiByte;
                req.code_page = 0;
                req.input = utf16;
                req.input_length = int32_t(utf16.size() / 2);
                req.input_null = false;
                req.output_null = true;
                req.output_capacity = 0;
                auto probe = h.nls_call(req);
                if (probe.result) {
                    req.output_null = false;
                    req.output_capacity = probe.result;
                    auto res = h.nls_call(req);
                    if (res.result && !res.output.empty())
                        return std::string(reinterpret_cast<const char*>(res.output.data()), res.output.size());
                }
            }
            std::string s;
            s.reserve(utf16.size() / 2);
            for (size_t i = 0; i + 1 < utf16.size(); i += 2) {
                const uint16_t u = uint16_t(utf16[i]) | (uint16_t(utf16[i + 1]) << 8);
                s.push_back(u < 0x100u ? char(u) : '?');
            }
            return s;
        };
        std::string out;
        size_t pos = 0;
        while (pos < fmt.size() && out.size() < limit) {
            if (fmt[pos] != '%') { out.push_back(fmt[pos++]); continue; }
            ++pos;
            if (pos < fmt.size() && fmt[pos] == '%') { out.push_back(fmt[pos++]); continue; }
            bool left = false, alternate = false, zero = false;
            while (pos < fmt.size() && (fmt[pos] == '-' || fmt[pos] == '#' || fmt[pos] == '0')) {
                if (fmt[pos] == '-') left = true;
                else if (fmt[pos] == '#') alternate = true;
                else if (fmt[pos] == '0') zero = true;
                ++pos;
            }
            const unsigned width = parse_num(pos);
            int precision = -1;
            if (pos < fmt.size() && fmt[pos] == '.') { ++pos; precision = int(parse_num(pos)); }
            char length = 0;
            bool is64 = false;
            if (pos < fmt.size() && (fmt[pos] == 'h' || fmt[pos] == 'l' || fmt[pos] == 'I')) {
                length = fmt[pos++];
                if (length == 'l' && pos < fmt.size() && fmt[pos] == 'l') { ++pos; is64 = true; }
                else if (length == 'I') {
                    if (pos + 1 < fmt.size() && fmt[pos] == '6' && fmt[pos + 1] == '4') { pos += 2; is64 = true; }
                    else if (pos + 1 < fmt.size() && fmt[pos] == '3' && fmt[pos + 1] == '2') { pos += 2; }
                }
            }
            const char type = pos < fmt.size() ? fmt[pos++] : '\0';
            if (!type) break;
            if ((length == 'h' && !std::strchr("cCdiouxXsS", type)) ||
                (length == 'l' && !std::strchr("cCdiouxXsS", type)) ||
                (length == 'I' && !std::strchr("diuoxX", type))) continue;
            if (type == 'c' || type == 'C') {
                const uint32_t ch = next();
                if ((length == 'h' || length == 'l') && ch == 0) continue;
                const bool input_wide = length == 'l' || (length != 'h' && type == 'C');
                std::string value;
                if (input_wide) {
                    const uint16_t u = uint16_t(ch);
                    value = wide_to_ansi({uint8_t(u & 0xffu), uint8_t(u >> 8)});
                } else {
                    value.push_back(char(ch));
                }
                emit_field(out, value, width, left);
                continue;
            }
            if (type == 's' || type == 'S') {
                const uint32_t ptr = next();
                const bool is_wide = length == 'l' || (length != 'h' && type == 'S');
                std::string value;
                if (ptr) {
                    if (is_wide) {
                        std::vector<uint8_t> utf16;
                        // Stop at the requested precision, and never read a character that crosses the 4 GiB guest limit.
                        for (uint32_t n = 0; n < 2048 && (precision < 0 || n < uint32_t(precision)) && uint64_t(ptr) + uint64_t(n) * 2 + 2 <= 0x100000000ull; ++n) {
                            const uint16_t u = uint16_t(c.mem.r(ptr + n * 2, 2));
                            if (!u) break;
                            utf16.push_back(uint8_t(u & 0xffu));
                            utf16.push_back(uint8_t(u >> 8));
                        }
                        value = wide_to_ansi(utf16);
                    } else {
                        for (uint32_t n = 0; n < 2048 && (precision < 0 || n < uint32_t(precision)); ++n) {
                            const char ch = char(c.mem.r8(ptr + n));
                            if (!ch) break;
                            value.push_back(ch);
                        }
                    }
                }
                if (precision >= 0 && value.size() > size_t(precision)) value.resize(size_t(precision));
                emit_field(out, value, width, left);
                continue;
            }
            const bool signed_type = type == 'd' || type == 'i';
            const bool hex = type == 'x' || type == 'X' || type == 'p';
            if (signed_type || type == 'u' || type == 'o' || hex) {
                uint64_t value = 0;
                bool negative = false;
                const unsigned base = hex ? 16u : (type == 'o' ? 8u : 10u);
                if (type == 'p') value = next();
                else if (signed_type) {
                    int64_t sv = 0;
                    if (is64) { const uint32_t lo = next(), hi = next(); sv = int64_t((uint64_t(hi) << 32) | lo); }
                    else if (length == 'h') sv = int16_t(uint16_t(next()));
                    else sv = int32_t(next());
                    negative = sv < 0;
                    value = negative ? uint64_t(-(sv + 1)) + 1u : uint64_t(sv);
                } else {
                    if (is64) { const uint32_t lo = next(), hi = next(); value = (uint64_t(hi) << 32) | lo; }
                    else if (length == 'h') value = uint16_t(next());
                    else value = next();
                }
                // Win32 x86 %p is eight zero-padded uppercase hex digits with no 0x prefix.
                const int digits = precision < 0 ? (type == 'p' ? 8 : 1) : precision;
                const char* hex_digits = (type == 'X' || type == 'p') ? "0123456789ABCDEF" : "0123456789abcdef";
                std::string rev; rev.reserve(65);
                do { rev.push_back(hex_digits[value % base]); value /= base; } while (value);
                while (rev.size() < size_t(std::max(digits, 1))) rev.push_back('0');
                std::string prefix;
                if (negative) prefix.push_back('-');
                if (alternate && base == 16 && type != 'p') prefix.append(type == 'X' ? "0X" : "0x");
                std::string body;
                body.reserve(rev.size());
                while (!rev.empty()) { body.push_back(rev.back()); rev.pop_back(); }
                size_t pad = width > prefix.size() + body.size() ? width - prefix.size() - body.size() : 0;
                std::string field;
                const bool zpad = zero && precision < 0;
                if (!left && !zpad) field.append(pad, ' ');
                field.append(prefix);
                if (!left && zpad) field.append(pad, '0');
                field.append(body);
                if (left) field.append(pad, ' ');
                if (out.size() < limit) out.append(field.data(), std::min(field.size(), limit - out.size()));
            }
        }
        if (uint64_t(dst) + out.size() + 1 > 0x100000000ull || !c.mem.range_accessible(dst, uint32_t(out.size() + 1), PROT_W)) {
            c.mem.w32(c.fs_base + 0x34, 87);
            return 0;
        }
        if (!out.empty()) c.mem.write_bytes(dst, out.data(), uint32_t(out.size()));
        c.mem.w8(dst + uint32_t(out.size()), 0);
        return uint32_t(out.size());
    };
    r.add("user32.dll", "wsprintfA", Conv::Cdecl, 2, [format_wsprintf_a](Cpu& c) -> uint32_t { return format_wsprintf_a(c, "wsprintfA", false); });
    r.add("user32.dll", "wvsprintfA", Conv::Stdcall, 3, [format_wsprintf_a](Cpu& c) -> uint32_t { return format_wsprintf_a(c, "wvsprintfA", true); });
    // The button a MessageBox with this uType reports when nobody presses one:
    // uType & 0xF picks the button set (IDs in dialog order), uType & 0xF00
    // (MB_DEFBUTTON2/3/4) picks the default within it, and an index past the set
    // falls back to its first button.
    auto default_button = [](uint32_t style) -> uint32_t {
        static const std::vector<std::vector<uint32_t>> sets = {
            {1}, {1, 2}, {3, 4, 5}, {6, 7, 2}, {6, 7}, {4, 2}, {2, 10, 11}};
        const uint32_t kind = style & 0xF;
        if (kind >= sets.size()) return 1;
        const auto& ids = sets[kind];
        const uint32_t index = (style & 0xF00) >> 8;
        return index < ids.size() ? ids[index] : ids[0];
    };
    auto message_box = [&r, &h, count, default_button](const char* name, bool wide) {
        r.add("user32.dll", name, Conv::Stdcall, 4, [&h, count, name, wide, default_button](Cpu& c) -> uint32_t {
            count(name);
            auto read_wide = [&c](uint32_t address) {
                std::u16string text;
                if (!address) return text;
                for (uint32_t i = 0; i < 32768; ++i) {
                    uint16_t ch = uint16_t(c.mem.r(address + i * 2, 2));
                    if (!ch) return text;
                    text.push_back(char16_t(ch));
                }
                throw Fault(FaultKind::AccessViolation, c.eip, address, "unterminated guest UTF-16 string");
            };
            const uint32_t text_address = c.arg(1), title_address = c.arg(2);
            std::u16string text, title;
            if (wide) { text = read_wide(text_address); title = read_wide(title_address); }
            else {
                const std::string a = text_address ? c.mem.read_cstr(text_address, 32768) : std::string();
                const std::string b = title_address ? c.mem.read_cstr(title_address, 32768) : std::string();
                text.assign(a.begin(), a.end()); title.assign(b.begin(), b.end());
            }
            std::string line = "x86 MessageBox" + std::string(wide ? "W: " : "A: ");
            line.append(title.begin(), title.end()); line += ": "; line.append(text.begin(), text.end()); line += "\n";
            h.out += line;
            if (h.tee) h.tee(line);
            return default_button(c.arg(3));  // Play logs rather than opening a dialog; the default button answers.
        });
    };
    message_box("MessageBoxA", false);
    message_box("MessageBoxW", true);
    r.add("user32.dll", "GetDoubleClickTime", Conv::Stdcall, 0, [count](Cpu&) -> uint32_t {
        count("GetDoubleClickTime");
#if defined(_WIN32)
        using Fn = UINT (WINAPI*)();
        static HMODULE user = LoadLibraryExW(L"user32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto fn = user ? reinterpret_cast<Fn>(GetProcAddress(user, "GetDoubleClickTime")) : nullptr;
        if (fn) return fn();
#endif
        return 500;  // Windows default double-click interval.
    });
    r.add("msvcrt.dll", "strlen", Conv::Cdecl, 1, [count](Cpu& c) -> uint32_t { count("strlen"); return uint32_t(c.mem.read_cstr(c.arg(0)).size()); });
    r.add("msvcrt.dll", "qsort", Conv::Cdecl, 4, [count](Cpu& c) -> uint32_t {
        count("qsort"); uint32_t base = c.arg(0), n = c.arg(1), size = c.arg(2), cmp = c.arg(3);
        if (size == 0 || size > 4096 || uint64_t(n) * size > (1u << 26)) throw Fault(FaultKind::AccessViolation, c.eip, base, "qsort: bad size");
        // In-place heapsort so the guest comparator sees guest pointers to the real elements (like the CRT).
        auto less = [&](uint32_t i, uint32_t j) { return int32_t(c.call(cmp, {base + i * size, base + j * size})) < 0; };
        auto swap = [&](uint32_t i, uint32_t j) { auto a = c.mem.read_bytes(base + i * size, size), b = c.mem.read_bytes(base + j * size, size);
            c.mem.write_bytes(base + i * size, b.data(), size); c.mem.write_bytes(base + j * size, a.data(), size); };
        auto sift = [&](uint32_t root, uint32_t end) {
            for (;;) { uint32_t child = 2 * root + 1; if (child >= end) return;
                if (child + 1 < end && less(child, child + 1)) ++child;
                if (!less(root, child)) return;
                swap(root, child); root = child; } };
        if (n > 1) { for (uint32_t i = n / 2; i-- > 0;) sift(i, n); for (uint32_t e = n - 1; e > 0; --e) { swap(0, e); sift(0, e); } }
        return 0; });
    // ImmAssociateContext follows uwph/imm32: this backend creates no input contexts, so every valid guest window has none.
    // Detaching (NULL) succeeds with the previous (absent) context; a non-NULL HIMC can only be foreign.
    r.add("imm32.dll", "ImmAssociateContext", Conv::Stdcall, 2, [&h, count, native_window](Cpu& c) -> uint32_t {
        count("ImmAssociateContext");
        if (!native_window(c.arg(0))) { c.mem.w32(c.fs_base + 0x34, 1400); return 0; }  // ERROR_INVALID_WINDOW_HANDLE
        if (c.arg(1)) c.mem.w32(c.fs_base + 0x34, 6);                                   // ERROR_INVALID_HANDLE
        return 0;
    });
    // shortcut: no host connectivity status is available; report unsupported until a truthful backend is provided.
    r.add("sensapi.dll", "IsNetworkAlive", Conv::Stdcall, 1, [count](Cpu& c) -> uint32_t {
        count("IsNetworkAlive");
        const uint32_t flags = c.arg(0);
        if (!flags || uint64_t(flags) + 4 > 0x100000000ull || !c.mem.range_accessible(flags, 4, PROT_W)) { c.mem.w32(c.fs_base + 0x34, 87); return 0; }
        c.mem.w32(flags, 0);
        c.mem.w32(c.fs_base + 0x34, 120);  // ERROR_CALL_NOT_IMPLEMENTED
        return 0;
    });
}
inline void register_xinput(Registry& r, Host& h) {
    constexpr uint32_t error_bad_arguments = 160;
    const char* dlls[] = {"xinput1_3.dll", "xinput1_4.dll", "xinput9_1_0.dll", "xinputuap.dll"};
    auto call = [&h](Host::XInputCall& request) {
        if (h.xinput_call) h.xinput_call(request);
    };
    for (const char* dll : dlls) {
        auto state = [call](Host::XInputCall::Kind kind) {
            return [kind, call](Cpu& c) -> uint32_t {
                const uint32_t output = c.arg(1);
                if (!output) return 160;
                Host::XInputCall request{}; request.kind = kind; request.index = c.arg(0);
                call(request);
                if (!request.result && request.output.size() == 16) c.mem.write_bytes(output, request.output.data(), 16);
                return request.result;
            };
        };
        r.add(dll, "XInputGetState", Conv::Stdcall, 2, state(Host::XInputCall::Kind::GetState));
        if (strcmp(dll, "xinputuap.dll")) r.add_ordinal(dll, 2, "XInputGetState");
        r.add(dll, "XInputGetStateEx", Conv::Stdcall, 2, state(Host::XInputCall::Kind::GetStateEx));
        if (strcmp(dll, "xinput9_1_0.dll") && strcmp(dll, "xinputuap.dll")) r.add_ordinal(dll, 100, "XInputGetStateEx");
        r.add(dll, "XInputSetState", Conv::Stdcall, 2, [call](Cpu& c) -> uint32_t {
            if (!c.arg(1)) return error_bad_arguments;
            Host::XInputCall request{}; request.kind = Host::XInputCall::Kind::SetState; request.index = c.arg(0);
            request.input = c.mem.read_bytes(c.arg(1), 4); call(request); return request.result;
        });
        r.add(dll, "XInputGetCapabilities", Conv::Stdcall, 3, [call](Cpu& c) -> uint32_t {
            if (!c.arg(2)) return error_bad_arguments;
            Host::XInputCall request{}; request.kind = Host::XInputCall::Kind::GetCapabilities;
            request.index = c.arg(0); request.flags = c.arg(1); call(request);
            if (!request.result && request.output.size() == 20) c.mem.write_bytes(c.arg(2), request.output.data(), 20);
            return request.result;
        });
        r.add(dll, "XInputGetCapabilitiesEx", Conv::Stdcall, 4, [call](Cpu& c) -> uint32_t {
            if (!c.arg(3)) return error_bad_arguments;
            Host::XInputCall request{}; request.kind = Host::XInputCall::Kind::GetCapabilitiesEx;
            request.index = c.arg(1); request.flags = c.arg(2); call(request);
            if (!request.result && request.output.size() == 32) c.mem.write_bytes(c.arg(3), request.output.data(), 32);
            return request.result;
        });
        if (strcmp(dll, "xinput9_1_0.dll") && strcmp(dll, "xinputuap.dll")) r.add_ordinal(dll, 108, "XInputGetCapabilitiesEx");
        r.add(dll, "XInputEnable", Conv::Stdcall, 1, [call](Cpu& c) -> uint32_t {
            Host::XInputCall request{}; request.kind = Host::XInputCall::Kind::Enable; request.flags = c.arg(0);
            call(request); return request.result;
        });
        r.add(dll, "XInputGetBatteryInformation", Conv::Stdcall, 3, [call](Cpu& c) -> uint32_t {
            if (!c.arg(2)) return error_bad_arguments;
            Host::XInputCall request{}; request.kind = Host::XInputCall::Kind::GetBatteryInformation;
            request.index = c.arg(0); request.device_type = c.arg(1); call(request);
            if (!request.result && request.output.size() == 2) c.mem.write_bytes(c.arg(2), request.output.data(), 2);
            return request.result;
        });
        r.add(dll, "XInputGetKeystroke", Conv::Stdcall, 3, [call](Cpu& c) -> uint32_t {
            if (!c.arg(2)) return error_bad_arguments;
            Host::XInputCall request{}; request.kind = Host::XInputCall::Kind::GetKeystroke;
            request.index = c.arg(0); request.flags = c.arg(1); call(request);
            if (!request.result && request.output.size() == 8) c.mem.write_bytes(c.arg(2), request.output.data(), 8);
            return request.result;
        });
        if (strcmp(dll, "xinput9_1_0.dll") && strcmp(dll, "xinputuap.dll")) {
            r.add_ordinal(dll, 3, "XInputSetState"); r.add_ordinal(dll, 4, "XInputGetCapabilities"); r.add_ordinal(dll, 5, "XInputEnable");
            r.add_ordinal(dll, 7, "XInputGetBatteryInformation"); r.add_ordinal(dll, 8, "XInputGetKeystroke");
        }
    }
}
inline void register_gl(Registry& r, Host& h) {
    auto count = [&h](const std::string& name) { ++h.calls[name]; };
    auto alloc_handle = [&h](std::map<uint32_t, uintptr_t>& handles, uintptr_t native) {
        if (!native) return uint32_t(0);
        if (++h.gl_handle_serial < 0xE0000000u) h.gl_handle_serial = 0xE0000000u;
        handles[h.gl_handle_serial] = native;
        return h.gl_handle_serial;
    };
    auto call = [&h](Cpu& c, Host::GlCall& q) {
        bool unsupported = false;
        for (GlArgKind kind : q.arg_kinds) unsupported = unsupported || kind == GlArgKind::Unsupported;
        if (!h.gl_call || unsupported || q.gap) { c.mem.w32(c.fs_base + 0x34, 120); q.gap = true; }
        else {
            h.gl_call(q);
            if (q.last_error) c.mem.w32(c.fs_base + 0x34, q.last_error);
            else if (q.gap) c.mem.w32(c.fs_base + 0x34, 120);
        }
        if (q.gap) {
            const std::string line = "x86 GL gap: " + q.name + " (unsupported host dispatch or marshalling)\n";
            h.err += line;
            if (h.tee) h.tee(line);
        }
        return true;
    };
    auto dc = [&h](uint32_t token) -> uintptr_t {
        auto it = h.dc_handles.find(token); return it == h.dc_handles.end() ? 0 : it->second;
    };
    auto context = [&h](uint32_t token) -> uintptr_t {
        auto it = h.gl_contexts.find(token); return it == h.gl_contexts.end() ? 0 : it->second;
    };
    auto window = [&h](uint32_t token) -> uintptr_t {
        auto it = h.window_handles.find(token); return it == h.window_handles.end() ? 0 : it->second;
    };
    auto read_wstr = [](Cpu& c, uint32_t address) {
        std::u16string value;
        for (uint32_t i = 0; i < 32768; ++i) { uint16_t ch = uint16_t(c.mem.r(address + i * 2, 2)); if (!ch) return value; value.push_back(char16_t(ch)); }
        throw Fault(FaultKind::AccessViolation, c.eip, address, "unterminated guest UTF-16 string");
    };
    auto read_astr = [](Cpu& c, uint32_t address) {
        const std::string bytes = c.mem.read_cstr(address, 32768);
        return std::u16string(bytes.begin(), bytes.end());
    };
    auto dialog_route = [&r, &h, count, read_astr](const char* name, uint32_t result) {
        r.add("user32.dll", name, Conv::Stdcall, 5, [&h, count, read_astr, name, result](Cpu& c) -> uint32_t {
            count(name); c.mem.w32(c.fs_base + 0x34, 120);
            auto& logged = h.calls[std::string("unsupported:") + name];
            if (!logged++) {
                const uint32_t template_arg = c.arg(1);
                std::string template_name;
                if (!template_arg) template_name = "<null>";
                else if (template_arg <= 0xffffu) template_name = "#" + std::to_string(template_arg);
                else { const auto value = read_astr(c, template_arg); template_name.assign(value.begin(), value.end()); }
                const std::string line = std::string("x86 user32 dialog unsupported: ") + name + " template=" + template_name + "\n";
                h.err += line; if (h.tee) h.tee(line);
            }
            return result;
        });
    };
    dialog_route("CreateDialogParamA", 0);
    dialog_route("DialogBoxParamA", uint32_t(-1));
    auto map_window = [&h](uintptr_t native, uint32_t thread) { return h.map_native_window(native, thread); };
    // Guest WndProc delivery for window creation and destruction. The WndProc is the
    // class's (or SetWindowLong's) 32-bit guest function; Cpu::call runs it as a stdcall
    // callback (4 pushed arguments, callee cleans them, EBX/ESI/EDI/EBP/ESP restored).
    auto send_to_wndproc = [&h](Cpu& c, uint32_t token, uint32_t message, uint32_t wp, uint32_t lp) -> uint32_t {
        auto p = h.window_procs.find(token);
        return p == h.window_procs.end() || !p->second ? 0u : c.call(p->second, {token, message, wp, lp});
    };
    auto release_window = [&h](uint32_t token) {
        h.window_handles.erase(token); h.window_procs.erase(token); h.window_longs.erase(token); h.window_threads.erase(token);
        h.window_meta.erase(token); h.raw_input.on_destroy_window(token);
        h.timers.erase(std::remove_if(h.timers.begin(), h.timers.end(), [token](const auto& timer) { return timer.hwnd == token; }), h.timers.end());
    };
    // CreateWindowEx tells the class's WndProc about the new window before it returns: WM_NCCREATE
    // (FALSE vetoes creation: only WM_NCDESTROY follows), then WM_CREATE (-1 vetoes: WM_DESTROY and
    // WM_NCDESTROY follow), both with lParam = a CREATESTRUCT the guest can read. The structure lives
    // just below the guest stack pointer for the duration of the calls. A class with no guest
    // WndProc (a native class) has nobody to tell. Returns false when creation was vetoed.
    auto create_notify = [&h, send_to_wndproc](Cpu& c, uint32_t token, const uint32_t (&a)[12]) -> bool {
        auto proc = h.window_procs.find(token);
        if (proc == h.window_procs.end() || !proc->second) return true;
        struct EspScope { Cpu& cpu; uint32_t saved; ~EspScope() { cpu.reg[ESP] = saved; } } scope{c, c.reg[ESP]};
        const uint32_t cs = c.reg[ESP] - 0x40;
        // CREATESTRUCT: lpCreateParams, hInstance, hMenu, hwndParent, cy, cx, y, x, style, lpszName, lpszClass, dwExStyle
        const uint32_t fields[12] = {a[11], a[10], a[9], a[8], a[7], a[6], a[5], a[4], a[3], a[2], a[1], a[0]};
        for (unsigned i = 0; i < 12; ++i) c.mem.w32(cs + i * 4, fields[i]);
        c.reg[ESP] = cs;
        if (!send_to_wndproc(c, token, 0x0081u, 0, cs)) { send_to_wndproc(c, token, 0x0082u, 0, 0); return false; }
        if (int32_t(send_to_wndproc(c, token, 0x0001u, 0, cs)) == -1) {
            send_to_wndproc(c, token, 0x0002u, 0, 0); send_to_wndproc(c, token, 0x0082u, 0, 0); return false;
        }
        return true;
    };
    auto register_class = [&h](std::u16string name) -> uint32_t {
        if (!h.register_window_class || !h.register_window_class(name)) return 0;
        if (++h.window_class_serial > 0xffffu) h.window_class_serial = 0xc001u;
        h.window_class_atoms[h.window_class_serial] = std::move(name);
        return h.window_class_serial;
    };
    auto read_class_w = [&h, read_wstr](Cpu& c, uint32_t name) {
        if (name > 0xffffu) return read_wstr(c, name);
        auto it = h.window_class_atoms.find(name);
        return it == h.window_class_atoms.end() ? std::u16string{} : it->second;
    };
    auto read_class_a = [&h, read_astr](Cpu& c, uint32_t name) {
        if (name > 0xffffu) { auto value = read_astr(c, name); return std::u16string(value.begin(), value.end()); }
        auto it = h.window_class_atoms.find(name);
        return it == h.window_class_atoms.end() ? std::u16string{} : it->second;
    };
    r.add("user32.dll", "RegisterClassExA", Conv::Stdcall, 1, [&h, count, read_astr, register_class](Cpu& c) -> uint32_t {
        count("RegisterClassExA"); uint32_t wc = c.arg(0);
        if (c.mem.r32(wc) < 48) { c.mem.w32(c.fs_base + 0x34, 87); return 0; }
        const uint32_t name = c.mem.r32(wc + 40);
        if (!name) { c.mem.w32(c.fs_base + 0x34, 87); return 0; }
        auto cls = read_astr(c, name);
        uint32_t atom = register_class(cls);
        if (atom) h.window_class_procs[cls] = c.mem.r32(wc + 8);
        return atom;
    });
    r.add("user32.dll", "CreateWindowExA", Conv::Stdcall, 12, [&h, count, read_class_a, read_astr, map_window, window, create_notify, release_window](Cpu& c) -> uint32_t {
        count("CreateWindowExA");
        if (!h.create_window) { c.mem.w32(c.fs_base + 0x34, 120); return 0; }
        Host::WindowCreate q{};
        q.ex_style = c.arg(0); q.class_name = read_class_a(c, c.arg(1)); if (c.arg(2)) { auto title = read_astr(c, c.arg(2)); q.title.assign(title.begin(), title.end()); }
        q.style = c.arg(3); q.x = c.arg(4); q.y = c.arg(5); q.width = c.arg(6); q.height = c.arg(7);
        q.parent = c.arg(8) == 0xfffffffdu ? uintptr_t(int32_t(c.arg(8))) : c.arg(8) ? window(c.arg(8)) : 0; q.menu = c.arg(9); q.instance = c.arg(10);
        if ((c.arg(8) && c.arg(8) != 0xfffffffdu && !q.parent) || !q.class_name.size()) { c.mem.w32(c.fs_base + 0x34, 6); return 0; }
        if (!(q.style & 0x40000000u) && q.menu && (!h.menu_exists || !h.menu_exists(uint32_t(q.menu)))) { c.mem.w32(c.fs_base + 0x34, 1401); return 0; }
        uint32_t token = map_window(h.create_window(q), c.mem.r32(c.fs_base + 0x24));
        if (token) {
            h.window_procs[token] = h.window_class_procs[q.class_name];
            h.window_longs[token][-4] = h.window_procs[token];
            // WS_CHILD windows are not top-level; a WS_POPUP window's parent argument is its owner.
            h.window_meta[token] = {q.class_name, q.title, (q.style & 0x40000000u) != 0, (q.style & 0x80000000u) && c.arg(8) != 0xfffffffdu ? c.arg(8) : 0u, (q.style & 0x40000000u) ? 0u : uint32_t(q.menu)};
            uint32_t args[12]; for (unsigned i = 0; i < 12; ++i) args[i] = c.arg(i);
            if (!create_notify(c, token, args)) {
                auto nh = h.window_handles.find(token);
                const uintptr_t native = nh != h.window_handles.end() ? nh->second : 0;
                release_window(token);
                if (native && h.destroy_window) h.destroy_window(native);
                return 0;
            }
        }
        return token;
    });
    r.add("user32.dll", "RegisterClassW", Conv::Stdcall, 1, [&h, count, read_wstr, register_class](Cpu& c) -> uint32_t {
        count("RegisterClassW"); uint32_t wc = c.arg(0);
        if (!c.mem.r32(wc + 36)) { c.mem.w32(c.fs_base + 0x34, 87); return 0; }
        auto cls = read_wstr(c, c.mem.r32(wc + 36));
        uint32_t atom = register_class(cls);
        if (atom) h.window_class_procs[cls] = c.mem.r32(wc + 4);
        return atom;
    });
    // WNDCLASSA has WNDCLASSW's layout; the class name is read as ANSI, as RegisterClassExA reads it.
    r.add("user32.dll", "RegisterClassA", Conv::Stdcall, 1, [&h, count, read_astr, register_class](Cpu& c) -> uint32_t {
        count("RegisterClassA"); uint32_t wc = c.arg(0);
        if (!c.mem.r32(wc + 36)) { c.mem.w32(c.fs_base + 0x34, 87); return 0; }
        auto cls = read_astr(c, c.mem.r32(wc + 36));
        uint32_t atom = register_class(cls);
        if (atom) h.window_class_procs[cls] = c.mem.r32(wc + 4);
        return atom;
    });
    r.add("user32.dll", "GetClassInfoExW", Conv::Stdcall, 3, [count, read_wstr](Cpu& c) -> uint32_t {
        count("GetClassInfoExW");
        if (!c.arg(1) || !c.arg(2) || c.mem.r32(c.arg(2)) < 48) { c.mem.w32(c.fs_base + 0x34, 87); return 0; }
        (void)read_wstr(c, c.arg(1));
        c.mem.w32(c.fs_base + 0x34, 1411);
        return 0;
    });
    r.add("user32.dll", "UnregisterClassW", Conv::Stdcall, 2, [&h, count, read_class_w](Cpu& c) -> uint32_t {
        count("UnregisterClassW");
        if (!h.unregister_window_class || !c.arg(0)) { c.mem.w32(c.fs_base + 0x34, 120); return 0; }
        std::u16string name = read_class_w(c, c.arg(0));
        if (name.empty() || !h.unregister_window_class(name)) { c.mem.w32(c.fs_base + 0x34, 1411); return 0; }
        for (auto it = h.window_class_atoms.begin(); it != h.window_class_atoms.end(); )
            if (it->second == name) it = h.window_class_atoms.erase(it); else ++it;
        return 1;
    });
    r.add("user32.dll", "UnregisterClassA", Conv::Stdcall, 2, [&h, count, read_class_a](Cpu& c) -> uint32_t {
        count("UnregisterClassA");
        if (!h.unregister_window_class || !c.arg(0)) { c.mem.w32(c.fs_base + 0x34, 120); return 0; }
        std::u16string name = read_class_a(c, c.arg(0));
        if (name.empty() || !h.unregister_window_class(name)) { c.mem.w32(c.fs_base + 0x34, 1411); return 0; }
        for (auto it = h.window_class_atoms.begin(); it != h.window_class_atoms.end(); )
            if (it->second == name) it = h.window_class_atoms.erase(it); else ++it;
        return 1;
    });
    r.add("user32.dll", "RegisterClassExW", Conv::Stdcall, 1, [&h, count, read_wstr, register_class](Cpu& c) -> uint32_t {
        count("RegisterClassExW"); uint32_t wc = c.arg(0);
        if (c.mem.r32(wc) < 48) { c.mem.w32(c.fs_base + 0x34, 87); return 0; }
        const uint32_t name = c.mem.r32(wc + 40);
        if (!name) { c.mem.w32(c.fs_base + 0x34, 87); return 0; }
        auto cls = read_wstr(c, name);
        uint32_t atom = register_class(cls);
        if (atom) h.window_class_procs[cls] = c.mem.r32(wc + 8);
        return atom;
    });
    r.add("user32.dll", "CreateWindowExW", Conv::Stdcall, 12, [&h, count, read_class_w, read_wstr, map_window, window, create_notify, release_window](Cpu& c) -> uint32_t {
        count("CreateWindowExW");
        if (!h.create_window) { c.mem.w32(c.fs_base + 0x34, 120); return 0; }
        Host::WindowCreate q{};
        q.ex_style = c.arg(0); q.class_name = read_class_w(c, c.arg(1)); if (c.arg(2)) q.title = read_wstr(c, c.arg(2));
        q.style = c.arg(3); q.x = c.arg(4); q.y = c.arg(5); q.width = c.arg(6); q.height = c.arg(7);
        q.parent = c.arg(8) == 0xfffffffdu ? uintptr_t(int32_t(c.arg(8))) : c.arg(8) ? window(c.arg(8)) : 0; q.menu = c.arg(9); q.instance = c.arg(10);
        if ((c.arg(8) && c.arg(8) != 0xfffffffdu && !q.parent) || !q.class_name.size()) { c.mem.w32(c.fs_base + 0x34, 6); return 0; }
        if (!(q.style & 0x40000000u) && q.menu && (!h.menu_exists || !h.menu_exists(uint32_t(q.menu)))) { c.mem.w32(c.fs_base + 0x34, 1401); return 0; }
        uint32_t token = map_window(h.create_window(q), c.mem.r32(c.fs_base + 0x24));
        if (token) {
            h.window_procs[token] = h.window_class_procs[q.class_name];
            h.window_longs[token][-4] = h.window_procs[token];
            // WS_CHILD windows are not top-level; a WS_POPUP window's parent argument is its owner.
            h.window_meta[token] = {q.class_name, q.title, (q.style & 0x40000000u) != 0, (q.style & 0x80000000u) && c.arg(8) != 0xfffffffdu ? c.arg(8) : 0u, (q.style & 0x40000000u) ? 0u : uint32_t(q.menu)};
            uint32_t args[12]; for (unsigned i = 0; i < 12; ++i) args[i] = c.arg(i);
            if (!create_notify(c, token, args)) {
                auto nh = h.window_handles.find(token);
                const uintptr_t native = nh != h.window_handles.end() ? nh->second : 0;
                release_window(token);
                if (native && h.destroy_window) h.destroy_window(native);
                return 0;
            }
        }
        return token;
    });
    // CallWindowProc: runs `proc` (a guest WndProc, usually the one SetWindowLong replaced) as a
    // stdcall callback with (hwnd, message, wParam, lParam) and returns its LRESULT.
    auto call_window_proc = [count](Cpu& c, const char* name) -> uint32_t {
        count(name);
        if (!c.arg(0)) { c.mem.w32(c.fs_base + 0x34, 87); return 0; }  // ERROR_INVALID_PARAMETER: nothing to call
        return c.call(c.arg(0), {c.arg(1), c.arg(2), c.arg(3), c.arg(4)});
    };
    r.add("user32.dll", "CallWindowProcA", Conv::Stdcall, 5, [call_window_proc](Cpu& c) -> uint32_t { return call_window_proc(c, "CallWindowProcA"); });
    r.add("user32.dll", "CallWindowProcW", Conv::Stdcall, 5, [call_window_proc](Cpu& c) -> uint32_t { return call_window_proc(c, "CallWindowProcW"); });
    r.add("user32.dll", "RegisterDeviceNotificationW", Conv::Stdcall, 3, [count](Cpu& c) -> uint32_t {
        count("RegisterDeviceNotificationW");
        return c.arg(0) && c.arg(1) ? 0xD1000001u : 0;
    });
    r.add("user32.dll", "RegisterDeviceNotificationA", Conv::Stdcall, 3, [count](Cpu& c) -> uint32_t {
        count("RegisterDeviceNotificationA");
        return c.arg(0) && c.arg(1) ? 0xD1000001u : 0;
    });
    r.add("user32.dll", "UnregisterDeviceNotification", Conv::Stdcall, 1, [count](Cpu& c) -> uint32_t {
        count("UnregisterDeviceNotification");
        return c.arg(0) == 0xD1000001u;
    });
    r.add("user32.dll", "GetMenu", Conv::Stdcall, 1, [&h, count](Cpu& c) -> uint32_t {
        count("GetMenu"); auto it = h.window_meta.find(c.arg(0));
        if (!h.window_handles.count(c.arg(0))) { c.mem.w32(c.fs_base + 0x34, 1400); return 0; }
        return it == h.window_meta.end() ? 0u : it->second.menu;
    });
    r.add("user32.dll", "SetMenu", Conv::Stdcall, 2, [&h, count](Cpu& c) -> uint32_t {
        count("SetMenu"); auto it = h.window_meta.find(c.arg(0));
        if (!h.window_handles.count(c.arg(0))) { c.mem.w32(c.fs_base + 0x34, 1400); return 0; }
        if (it != h.window_meta.end() && it->second.child) { c.mem.w32(c.fs_base + 0x34, 1436); return 0; }
        if (c.arg(1) && (!h.menu_exists || !h.menu_exists(c.arg(1)))) { c.mem.w32(c.fs_base + 0x34, 1401); return 0; }
        h.window_meta[c.arg(0)].menu = c.arg(1); return 1;
    });
    r.add("user32.dll", "DestroyWindow", Conv::Stdcall, 1, [&h, count, send_to_wndproc, release_window](Cpu& c) -> uint32_t {
        count("DestroyWindow"); uint32_t token = c.arg(0); auto it = h.window_handles.find(token);
        if (it == h.window_handles.end() || !h.destroy_window) { c.mem.w32(c.fs_base + 0x34, 6); return 0; }
        // The WndProc sees WM_DESTROY then WM_NCDESTROY while the window handle is still valid.
        send_to_wndproc(c, token, 0x0002u, 0, 0); send_to_wndproc(c, token, 0x0082u, 0, 0);
        it = h.window_handles.find(token);  // a handler may already have destroyed it
        if (it == h.window_handles.end() || !h.destroy_window(it->second)) { c.mem.w32(c.fs_base + 0x34, 6); return 0; }
        auto meta = h.window_meta.find(token);
        if (meta != h.window_meta.end() && meta->second.menu && h.menu_destroy) h.menu_destroy(meta->second.menu);
        release_window(token);
        return 1;
    });
    auto get_window_long = [&h, count, window](Cpu& c, bool pointer) -> uint32_t {
        count(pointer ? "GetWindowLongPtrW" : "GetWindowLongW"); uint32_t token = c.arg(0); uintptr_t native = window(token);
        if (native && (int32_t(c.arg(1)) == -4 || int32_t(c.arg(1)) == -21)) { auto& values = h.window_longs[token]; auto it = values.find(int32_t(c.arg(1))); return it == values.end() ? 0u : it->second; }
        if (!native || !h.get_window_long) { c.mem.w32(c.fs_base + 0x34, native ? 120 : 6); return 0; }
        return uint32_t(h.get_window_long(native, int32_t(c.arg(1)), pointer));
    };
    auto set_window_long = [&h, count, window](Cpu& c, bool pointer) -> uint32_t {
        count("SetWindowLongPtrW"); uint32_t token = c.arg(0); uintptr_t native = window(token);
        if (native && (int32_t(c.arg(1)) == -4 || int32_t(c.arg(1)) == -21)) { const int32_t index = int32_t(c.arg(1)); auto& values = h.window_longs[token]; uint32_t old = values[index]; values[index] = c.arg(2); if (index == -4) h.window_procs[token] = c.arg(2); return old; }
        if (!native || !h.set_window_long) { c.mem.w32(c.fs_base + 0x34, native ? 120 : 6); return 0; }
        return uint32_t(h.set_window_long(native, int32_t(c.arg(1)), int32_t(c.arg(2)), pointer));
    };
    r.add("user32.dll", "GetWindowLongPtrW", Conv::Stdcall, 2, [get_window_long](Cpu& c) { return get_window_long(c, true); });
    r.add("user32.dll", "SetWindowLongPtrW", Conv::Stdcall, 3, [set_window_long](Cpu& c) { return set_window_long(c, true); });
    r.add("user32.dll", "SetPropW", Conv::Stdcall, 3, [&h, count, read_wstr, window](Cpu& c) -> uint32_t {
        count("SetPropW"); uint32_t token = c.arg(0);
        if (!window(token) || !c.arg(1)) { c.mem.w32(c.fs_base + 0x34, 6); return 0; }
        h.window_properties[{token, read_wstr(c, c.arg(1))}] = c.arg(2); return 1;
    });
    r.add("user32.dll", "GetPropW", Conv::Stdcall, 2, [&h, count, read_wstr, window](Cpu& c) -> uint32_t {
        count("GetPropW"); uint32_t token = c.arg(0);
        if (!window(token) || !c.arg(1)) { c.mem.w32(c.fs_base + 0x34, 6); return 0; }
        auto it = h.window_properties.find({token, read_wstr(c, c.arg(1))});
        return it == h.window_properties.end() ? 0 : it->second;
    });
    r.add("user32.dll", "RemovePropW", Conv::Stdcall, 2, [&h, count, read_wstr, window](Cpu& c) -> uint32_t {
        count("RemovePropW"); uint32_t token = c.arg(0);
        if (!window(token) || !c.arg(1)) { c.mem.w32(c.fs_base + 0x34, 6); return 0; }
        auto it = h.window_properties.find({token, read_wstr(c, c.arg(1))});
        if (it == h.window_properties.end()) return 0;
        uint32_t value = it->second; h.window_properties.erase(it); return value;
    });
    r.add("user32.dll", "GetDC", Conv::Stdcall, 1, [&h, alloc_handle, count, window](Cpu& c) -> uint32_t {
        count("GetDC"); uint32_t token = c.arg(0); uintptr_t native = token ? window(token) : 0;
        if ((token && !native) || !h.get_dc) { c.mem.w32(c.fs_base + 0x34, token ? 6 : 120); return 0; }
        return alloc_handle(h.dc_handles, h.get_dc(native));
    });
    r.add("user32.dll", "ReleaseDC", Conv::Stdcall, 2, [&h, count, window](Cpu& c) -> uint32_t {
        count("ReleaseDC"); uint32_t token = c.arg(0), dc_token = c.arg(1); auto it = h.dc_handles.find(dc_token);
        uintptr_t native = token ? window(token) : 0;
        if ((token && !native) || it == h.dc_handles.end() || !h.release_dc) { c.mem.w32(c.fs_base + 0x34, 6); return 0; }
        bool ok = h.release_dc(native, it->second); if (ok) h.dc_handles.erase(it); return ok ? 1u : 0u;
    });
    r.add("gdi32.dll", "ChoosePixelFormat", Conv::Stdcall, 2, [dc, call, count](Cpu& c) -> uint32_t {
        count("ChoosePixelFormat"); Host::GlCall q{}; q.name = "ChoosePixelFormat"; q.args = {c.arg(0), c.arg(1)};
        if (!dc(q.args[0])) { c.mem.w32(c.fs_base + 0x34, 6); return 0; }
        q.args[0] = dc(uint32_t(q.args[0])); q.input = c.mem.read_bytes(q.args[1], 40); q.args.resize(1);
        return call(c, q) ? uint32_t(q.result) : 0;
    });
    r.add("gdi32.dll", "SetPixelFormat", Conv::Stdcall, 3, [dc, call, count](Cpu& c) -> uint32_t {
        count("SetPixelFormat"); Host::GlCall q{}; q.name = "SetPixelFormat"; q.args = {c.arg(0), c.arg(1), c.arg(2)};
        if (!dc(q.args[0])) { c.mem.w32(c.fs_base + 0x34, 6); return 0; }
        q.args[0] = dc(uint32_t(q.args[0])); q.input = c.mem.read_bytes(q.args[2], 40); q.args.resize(2);
        return call(c, q) ? uint32_t(q.result) : 0;
    });
    r.add("gdi32.dll", "DescribePixelFormat", Conv::Stdcall, 4, [dc, call, count](Cpu& c) -> uint32_t {
        count("DescribePixelFormat"); Host::GlCall q{}; q.name = "DescribePixelFormat"; q.args = {c.arg(0), c.arg(1), c.arg(2), c.arg(3)};
        if (!dc(q.args[0])) { c.mem.w32(c.fs_base + 0x34, 6); return 0; }
        q.args[0] = dc(uint32_t(q.args[0])); q.output.resize(std::min<size_t>(size_t(q.args[2]), 40)); q.args.resize(3);
        if (!call(c, q)) return 0;
        if (c.arg(3) && !q.output.empty()) c.mem.write_bytes(c.arg(3), q.output.data(), uint32_t(q.output.size()));
        return uint32_t(q.result);
    });
    r.add("gdi32.dll", "SwapBuffers", Conv::Stdcall, 1, [dc, call, count](Cpu& c) -> uint32_t {
        count("SwapBuffers"); Host::GlCall q{}; q.name = "SwapBuffers"; q.args = {c.arg(0)};
        if (!dc(q.args[0])) { c.mem.w32(c.fs_base + 0x34, 6); return 0; }
        q.args[0] = dc(uint32_t(q.args[0])); return call(c, q) ? uint32_t(q.result) : 0;
    });
    r.add("opengl32.dll", "wglCreateContext", Conv::Stdcall, 1, [&h, dc, alloc_handle, call, count](Cpu& c) -> uint32_t {
        count("wglCreateContext"); Host::GlCall q{}; q.name = "wglCreateContext"; q.args = {c.arg(0)};
        if (!dc(q.args[0])) { c.mem.w32(c.fs_base + 0x34, 6); return 0; }
        q.args[0] = dc(uint32_t(q.args[0])); return call(c, q) ? alloc_handle(h.gl_contexts, q.result) : 0;
    });
    r.add("opengl32.dll", "wglDeleteContext", Conv::Stdcall, 1, [&h, context, call, count](Cpu& c) -> uint32_t {
        count("wglDeleteContext"); const uint32_t guest_ctx = c.arg(0);
        Host::GlCall q{}; q.name = "wglDeleteContext"; q.args = {guest_ctx};
        if (!context(q.args[0])) { c.mem.w32(c.fs_base + 0x34, 6); return 0; }
        q.args[0] = context(uint32_t(q.args[0])); if (!call(c, q)) return 0;
        if (q.result) {
            auto state_it = h.gl_context_states.find(guest_ctx);
            if (state_it != h.gl_context_states.end()) {
                for (const auto& entry : state_it->second.maps)
                    if (c.mem.mapped(entry.second.address)) c.mem.unmap(entry.second.address, entry.second.size);
                h.gl_context_states.erase(state_it);
            }
            if (h.gl_current_context == guest_ctx) h.gl_current_context = 0;
            h.gl_contexts.erase(guest_ctx);
        }
        return uint32_t(q.result);
    });
    r.add("opengl32.dll", "wglMakeCurrent", Conv::Stdcall, 2, [&h, dc, context, call, count](Cpu& c) -> uint32_t {
        count("wglMakeCurrent"); const uint32_t guest_ctx = c.arg(1);
        Host::GlCall q{}; q.name = "wglMakeCurrent"; q.args = {c.arg(0), guest_ctx};
        if (q.args[0] && !dc(q.args[0])) { c.mem.w32(c.fs_base + 0x34, 6); return 0; }
        if (q.args[1] && !context(q.args[1])) { c.mem.w32(c.fs_base + 0x34, 6); return 0; }
        q.args[0] = dc(uint32_t(q.args[0])); q.args[1] = context(uint32_t(q.args[1]));
        if (!call(c, q)) return 0;
        if (q.result) h.gl_current_context = guest_ctx;
        return uint32_t(q.result);
    });
    r.add("opengl32.dll", "wglGetCurrentContext", Conv::Stdcall, 0, [&h, count](Cpu& c) -> uint32_t {
        count("wglGetCurrentContext"); if (!h.gl_call) { c.mem.w32(c.fs_base + 0x34, 120); return 0; }
        Host::GlCall q{}; q.name = "wglGetCurrentContext"; h.gl_call(q);
        if (q.last_error) c.mem.w32(c.fs_base + 0x34, q.last_error);
        else if (q.gap) c.mem.w32(c.fs_base + 0x34, 120);
        for (const auto& item : h.gl_contexts) if (item.second == q.result) return item.first;
        return 0;
    });
    // The dynamic proc-address thunk returns only routes explicitly registered here.
    r.add("opengl32.dll", "wglGetProcAddress", Conv::Stdcall, 1, [&r, count](Cpu& c) -> uint32_t {
        count("wglGetProcAddress"); std::string name = c.mem.read_cstr(c.arg(0));
        auto it = r.map.find({"opengl32.dll", Registry::key_sym(name)});
        if (it == r.map.end()) return 0;
        return c.thunks.add(it->second);
    });
    auto intern_gl_string = [&h](Cpu& c, const std::string& text) -> uint32_t {
        const size_t need = text.size() + 1;
        if (need > (1u << 20)) return 0;
        auto it = h.gl_strings.find(text);
        if (it != h.gl_strings.end() && c.mem.range_accessible(it->second, uint32_t(need), PROT_R)) return it->second;
        uint32_t addr = 0;
        if (h.gl_string_cursor && uint64_t(h.gl_string_cursor) + need <= h.gl_string_end &&
            c.mem.range_accessible(h.gl_string_cursor, uint32_t(need), PROT_R)) {
            addr = h.gl_string_cursor;
            h.gl_string_cursor += uint32_t(need);
        } else {
            const uint32_t alloc_size = uint32_t((need + Memory::PAGE - 1) & ~(size_t(Memory::PAGE) - 1));
            uint32_t candidate = (h.gl_string_next + Memory::PAGE - 1) & ~(Memory::PAGE - 1);
            if (candidate < 0x70000000u || candidate >= 0xF0000000u) candidate = 0x70000000u;
            bool found = false;
            for (unsigned attempt = 0; attempt < 4096; ++attempt) {
                if (c.mem.free_range(candidate, alloc_size)) { found = true; break; }
                candidate += alloc_size;
                if (candidate < 0x70000000u || candidate >= 0xF0000000u) candidate = 0x70000000u;
            }
            if (!found) return 0;
            c.mem.map(candidate, alloc_size, PROT_R);
            addr = candidate;
            h.gl_string_next = candidate + alloc_size;
            const uint32_t remaining = alloc_size - uint32_t(need);
            if (!h.gl_string_cursor || remaining > h.gl_string_end - h.gl_string_cursor) {
                h.gl_string_cursor = candidate + uint32_t(need);
                h.gl_string_end = candidate + alloc_size;
            }
        }
        const uint32_t page_base = addr & ~(Memory::PAGE - 1);
        const uint32_t page_end = uint32_t((uint64_t(addr) + need + Memory::PAGE - 1) & ~uint64_t(Memory::PAGE - 1));
        c.mem.protect(page_base, page_end - page_base, PROT_R | PROT_W);
        if (!text.empty()) c.mem.write_bytes(addr, text.data(), uint32_t(text.size()));
        c.mem.w8(addr + uint32_t(text.size()), 0);
        c.mem.protect(page_base, page_end - page_base, PROT_R);
        h.gl_strings[text] = addr;
        return addr;
    };
    // Extension strings and swap control are registered under opengl32.dll, so wglGetProcAddress resolves them too.
    auto extension_string = [call, intern_gl_string](Cpu& c, Host::GlCall& q) -> uint32_t {
        if (!call(c, q) || q.gap) return 0;
        if (q.output.empty()) {
            if (q.result) { q.gap = true; call(c, q); }
            return 0;
        }
        size_t len = 0;
        while (len < q.output.size() && q.output[len] != 0) ++len;
        if (len >= (1u << 20)) { q.gap = true; call(c, q); return 0; }
        const uint32_t guest_str = intern_gl_string(c, std::string(reinterpret_cast<const char*>(q.output.data()), len));
        if (!guest_str) { q.gap = true; call(c, q); return 0; }
        return guest_str;
    };
    r.add("opengl32.dll", "wglSwapIntervalEXT", Conv::Stdcall, 1, [call, count](Cpu& c) -> uint32_t {
        count("wglSwapIntervalEXT"); Host::GlCall q{}; q.name = "wglSwapIntervalEXT"; q.args = {c.arg(0)};
        return call(c, q) ? uint32_t(q.result) : 0;
    });
    r.add("opengl32.dll", "wglGetSwapIntervalEXT", Conv::Stdcall, 0, [call, count](Cpu& c) -> uint32_t {
        count("wglGetSwapIntervalEXT"); Host::GlCall q{}; q.name = "wglGetSwapIntervalEXT";
        return call(c, q) ? uint32_t(q.result) : 0;
    });
    r.add("opengl32.dll", "wglGetExtensionsStringARB", Conv::Stdcall, 1, [dc, count, extension_string](Cpu& c) -> uint32_t {
        count("wglGetExtensionsStringARB"); Host::GlCall q{}; q.name = "wglGetExtensionsStringARB"; q.args = {c.arg(0)};
        if (!dc(q.args[0])) { c.mem.w32(c.fs_base + 0x34, 6); return 0; }
        q.args[0] = dc(uint32_t(q.args[0]));
        return extension_string(c, q);
    });
    r.add("opengl32.dll", "wglGetExtensionsStringEXT", Conv::Stdcall, 0, [count, extension_string](Cpu& c) -> uint32_t {
        count("wglGetExtensionsStringEXT"); Host::GlCall q{}; q.name = "wglGetExtensionsStringEXT";
        return extension_string(c, q);
    });
    for (unsigned export_index = 0; export_index < sizeof(kGlExports) / sizeof(kGlExports[0]); ++export_index) {
        const auto& exported = kGlExports[export_index];
        const unsigned short signature = kGlSignatureIds[export_index];
        const GlReturnKind return_kind = kGlReturnKinds[export_index];
        const std::string name = exported.name;
        const unsigned argc = exported.argc;
        const unsigned first_arg = exported.first_arg;
        const unsigned arg_count = exported.arg_count;
        r.add("opengl32.dll", name, Conv::Stdcall, argc, [&h, call, count, intern_gl_string, name, argc, first_arg, arg_count, signature, return_kind](Cpu& c) -> uint32_t {
            count(name); Host::GlCall q{}; q.name = name; q.signature = signature; q.return_kind = return_kind;
            for (unsigned i = 0; i < argc; ++i) q.args.push_back(c.arg(i));
            bool has_unsupported_arg = false;
            for (unsigned i = 0; i < arg_count; ++i) {
                const GlArgKind kind = kGlArgs[first_arg + i].kind;
                q.arg_kinds.push_back(kind);
                q.arg_slots.push_back(kGlArgs[first_arg + i].slots);
                has_unsupported_arg = has_unsupported_arg || kind == GlArgKind::Unsupported;
            }
            if (name == "glGetString" || name == "glGetStringi") {
                if (!call(c, q) || q.gap) return 0;
                if (q.output.empty()) {
                    if (q.result) { q.gap = true; call(c, q); }
                    return 0;
                }
                size_t len = 0;
                while (len < q.output.size() && q.output[len] != 0) ++len;
                if (len >= (1u << 20)) { q.gap = true; call(c, q); return 0; }
                const uint32_t guest_str = intern_gl_string(c, std::string(reinterpret_cast<const char*>(q.output.data()), len));
                if (!guest_str) { q.gap = true; call(c, q); return 0; }
                return guest_str;
            }
            auto bound_buffer = [&h](uint32_t target) -> uint32_t {
                auto& ctx = h.gl_ctx();
                auto it = ctx.bound_buffers.find(target);
                return it == ctx.bound_buffers.end() ? 0u : it->second;
            };
            // GL_ELEMENT_ARRAY_BUFFER binding is VAO state: switching VAOs swaps the shadow binding.
            auto switch_vao = [&h](uint32_t vao) {
                auto& ctx = h.gl_ctx();
                ctx.bound_vao = vao;
                auto it = ctx.vao_element_buffers.find(vao);
                ctx.element_array_buffer = it == ctx.vao_element_buffers.end() ? 0u : it->second;
                if (ctx.element_array_buffer) ctx.bound_buffers[0x8893u] = ctx.element_array_buffer;
                else ctx.bound_buffers.erase(0x8893u);
            };
            if (name == "glMapBufferRange" || name == "glMapBuffer" || name == "glMapBufferARB") {
                const uint32_t target = uint32_t(q.args[0]);
                const bool is_range = name == "glMapBufferRange";
                const int32_t range_offset = is_range ? int32_t(q.args[1]) : 0;
                const uint32_t size = is_range ? uint32_t(q.args[2]) : 0;
                const uint32_t access = uint32_t(q.args[is_range ? 3 : 1]);
                auto& ctx = h.gl_ctx();
                const uint32_t buffer = bound_buffer(target);
                const bool access_ok = is_range
                    ? ((access & 0x3u) != 0 && (access & ~0x3Fu) == 0 &&
                       !((access & 0x1u) && (access & 0x2Cu)) &&  // READ excludes INVALIDATE_RANGE/BUFFER and UNSYNCHRONIZED
                       !((access & 0x10u) && !(access & 0x2u)))   // FLUSH_EXPLICIT requires WRITE
                    : (access == 0x88B8u || access == 0x88B9u || access == 0x88BAu);
                if (!buffer || !access_ok || ctx.maps.count(buffer) ||
                    (is_range && (range_offset < 0 || !size || size > (1u << 26)))) {
                    c.mem.w32(c.fs_base + 0x34, 87); return 0;
                }
                q.buffer = buffer;
                if (!call(c, q) || q.gap || q.output.empty() || (size && q.output.size() != size) || q.output.size() > (1u << 26)) return 0;
                uint32_t address = (h.gl_map_next + Memory::PAGE - 1) & ~(Memory::PAGE - 1);
                bool found = false;
                for (unsigned attempt = 0; attempt < 4096; ++attempt) {
                    if (c.mem.free_range(address, uint32_t(q.output.size()))) { found = true; break; }
                    address += uint32_t((q.output.size() + Memory::PAGE - 1) & ~(size_t(Memory::PAGE - 1)));
                    if (address < 0x70000000u || address >= 0xF0000000u) address = 0x70000000u;
                }
                if (!found) return 0;
                const uint32_t map_size = uint32_t(q.output.size());
                c.mem.map(address, map_size, PROT_R | PROT_W);
                c.mem.write_bytes(address, q.output.data(), map_size);
                const uintptr_t offset = is_range ? uintptr_t(range_offset) : 0;
                const bool writable = is_range ? (access & 0x2u) != 0 : access != 0x88B8u;
                ctx.maps[buffer] = {address, map_size, buffer, offset, writable};
                h.gl_map_next = address + uint32_t((map_size + Memory::PAGE - 1) & ~(size_t(Memory::PAGE - 1)));
                return address;
            }
            if (name == "glUnmapBuffer" || name == "glUnmapBufferARB") {
                const uint32_t target = uint32_t(q.args[0]);
                auto& ctx = h.gl_ctx();
                const uint32_t buffer = bound_buffer(target);
                auto it = buffer ? ctx.maps.find(buffer) : ctx.maps.end();
                if (it == ctx.maps.end()) { c.mem.w32(c.fs_base + 0x34, 87); return 0; }
                Host::GlCall unmap{}; unmap.name = "x86GlUnmapBuffer"; unmap.args = {target, it->second.offset}; unmap.buffer = buffer;
                if (it->second.writable) unmap.input = c.mem.read_bytes(it->second.address, it->second.size);
                bool ok = call(c, unmap) && !unmap.gap && unmap.result != 0;
                if (unmap.rejected) { c.mem.w32(c.fs_base + 0x34, 87); return 0; } // host binding mismatch: keep outstanding map intact
                c.mem.unmap(it->second.address, it->second.size); ctx.maps.erase(it);
                return ok ? 1u : 0u;
            }
            if (return_kind == GlReturnKind::Pointer || has_unsupported_arg) {
                // Unbridged pointer-returning calls and pointer-to-pointer out-params must
                // fail closed instead of handing a truncated 64-bit host address to the guest.
                q.gap = true; call(c, q); return 0;
            }
            if ((name == "glBindBuffer" || name == "glBindBufferARB") && q.args.size() == 2) {
                if (!call(c, q) || q.gap || q.rejected) return 0;
                const uint32_t target = uint32_t(q.args[0]), buffer = uint32_t(q.args[1]);
                auto& ctx = h.gl_ctx();
                if (buffer) ctx.bound_buffers[target] = buffer;
                else ctx.bound_buffers.erase(target);
                if (target == 0x8892u) ctx.array_buffer = buffer;
                else if (target == 0x8893u) {
                    ctx.element_array_buffer = buffer;
                    if (buffer) ctx.vao_element_buffers[ctx.bound_vao] = buffer;
                    else ctx.vao_element_buffers.erase(ctx.bound_vao);
                }
                return uint32_t(q.result);
            }
            if ((name == "glBindVertexArray" || name == "glBindVertexArrayAPPLE") && q.args.size() == 1) {
                if (!call(c, q) || q.gap || q.rejected) return 0;
                switch_vao(uint32_t(q.args[0]));
                return uint32_t(q.result);
            }
            if (name == "glVertexArrayElementBuffer" && q.args.size() == 2) {
                if (!call(c, q) || q.gap || q.rejected) return 0;
                const uint32_t vao = uint32_t(q.args[0]), buffer = uint32_t(q.args[1]);
                auto& ctx = h.gl_ctx();
                if (buffer) ctx.vao_element_buffers[vao] = buffer;
                else ctx.vao_element_buffers.erase(vao);
                if (ctx.bound_vao == vao) {
                    ctx.element_array_buffer = buffer;
                    if (buffer) ctx.bound_buffers[0x8893u] = buffer;
                    else ctx.bound_buffers.erase(0x8893u);
                }
                return uint32_t(q.result);
            }
            if ((name == "glBindBufferBase" || name == "glBindBufferBaseEXT" || name == "glBindBufferRange" ||
                 name == "glBindBufferRangeEXT" || name == "glBindBufferOffsetEXT") && q.args.size() >= 3) {
                // Always forward to host so invalid ranges/indices raise GL_INVALID_VALUE for glGetError().
                if (!call(c, q) || q.gap || q.rejected) return 0;
                const uint32_t target = uint32_t(q.args[0]), buffer = uint32_t(q.args[2]);
                auto& ctx = h.gl_ctx();
                if (buffer) ctx.bound_buffers[target] = buffer;
                else ctx.bound_buffers.erase(target);
                return uint32_t(q.result);
            }
            if (name == "glVertexPointer") {
                h.vertex_size = int32_t(q.args[0]); h.vertex_type = q.args[1]; h.vertex_stride = int32_t(q.args[2]); h.vertex_array = q.args[3];
                h.vertex_buffer_backed = h.gl_ctx().array_buffer != 0;
                if (h.vertex_buffer_backed) call(c, q);
                return 0;
            }
            if (name == "glDrawElements") {
                const uint32_t count = uint32_t(q.args[1]), type = uint32_t(q.args[2]);
                auto& ctx = h.gl_ctx();
                if (h.vertex_buffer_backed && ctx.element_array_buffer) return call(c, q) ? uint32_t(q.result) : 0;
                if (h.vertex_buffer_backed || ctx.element_array_buffer) { q.gap = true; call(c, q); return 0; }
                if (!h.vertex_array || h.vertex_type != 0x1406u || h.vertex_size < 2 || h.vertex_size > 4 || h.vertex_stride < 0 || count > (1u << 20))
                    throw Fault(FaultKind::Unsupported, c.eip, uint32_t(q.args[3]), "x86 GL client indexed-array format is unsupported");
                const uint32_t index_width = type == 0x1401u ? 1u : type == 0x1403u ? 2u : type == 0x1405u ? 4u : 0u;
                if (!index_width) throw Fault(FaultKind::Unsupported, c.eip, uint32_t(q.args[3]), "x86 GL index type is unsupported");
                const uint32_t width = uint32_t(h.vertex_size) * 4u, stride = h.vertex_stride ? uint32_t(h.vertex_stride) : width;
                if (stride < width || uint64_t(count) * width > (1u << 26)) throw Fault(FaultKind::AccessViolation, c.eip, uint32_t(q.args[3]), "x86 GL indexed-array range overflow");
                auto indices = c.mem.read_bytes(uint32_t(q.args[3]), count * index_width);
                q.input.reserve(size_t(count) * width);
                for (uint32_t i = 0; i < count; ++i) {
                    uint32_t index = 0; for (uint32_t b = 0; b < index_width; ++b) index |= uint32_t(indices[size_t(i) * index_width + b]) << (8 * b);
                    uint64_t address = uint64_t(h.vertex_array) + uint64_t(index) * stride;
                    if (address + width > UINT32_MAX + uint64_t(1)) throw Fault(FaultKind::AccessViolation, c.eip, h.vertex_array, "x86 GL indexed-array address overflow");
                    auto bytes = c.mem.read_bytes(uint32_t(address), width); q.input.insert(q.input.end(), bytes.begin(), bytes.end());
                }
                q.name = "x86GlDrawElementsClient"; q.args = {q.args[0], count, uint32_t(h.vertex_size), h.vertex_type, stride};
                return call(c, q) ? uint32_t(q.result) : 0;
            }
            if (name == "glDrawArrays" && h.vertex_buffer_backed) return call(c, q) ? uint32_t(q.result) : 0;
            if (name == "glDrawArrays") {
                if (!h.vertex_array) throw Fault(FaultKind::Unsupported, c.eip, 0, "x86 GL client array pointer is null");
                if (h.vertex_type != 0x1406u || h.vertex_size < 2 || h.vertex_size > 4 || h.vertex_stride < 0 || q.args[2] > (1u << 20)) {
                    throw Fault(FaultKind::Unsupported, c.eip, h.vertex_array, "x86 GL client array format is unsupported");
                }
                const uint32_t width = uint32_t(h.vertex_size) * 4u;
                const uint32_t stride = h.vertex_stride ? uint32_t(h.vertex_stride) : width;
                const uint64_t first = q.args[1], count = q.args[2];
                const uint64_t last = uint64_t(h.vertex_array) + (count ? (first + count - 1) * stride + width : first * stride);
                if (stride < width || last > UINT32_MAX || q.args[2] * width > (1u << 26))
                    throw Fault(FaultKind::AccessViolation, c.eip, h.vertex_array, "x86 GL client array range overflow");
                q.input.reserve(size_t(q.args[2]) * width);
                for (uint32_t i = 0; i < q.args[2]; ++i) {
                    uint32_t address = uint32_t(uint64_t(h.vertex_array) + (first + i) * stride);
                    auto bytes = c.mem.read_bytes(address, width);
                    q.input.insert(q.input.end(), bytes.begin(), bytes.end());
                }
                q.args[1] = 0; q.args.push_back(uint32_t(h.vertex_size)); q.args.push_back(h.vertex_type);
                q.args.push_back(stride);
            }
            uint32_t output_dst = 0;
            if (name == "glReadPixels") {
                output_dst = uint32_t(q.args[6]);
                if (q.args[2] > 16384 || q.args[3] > 16384 || q.args[4] != 0x1908u || q.args[5] != 0x1401u)
                    throw Fault(FaultKind::Unsupported, c.eip, output_dst, "x86 GL readback format is unsupported");
                uint64_t bytes = uint64_t(q.args[2]) * q.args[3] * 4u;
                if (bytes > (1u << 26)) throw Fault(FaultKind::AccessViolation, c.eip, output_dst, "x86 GL readback is too large");
                q.output.resize(size_t(bytes)); q.args[6] = 0;
            }
            if (name == "glGetIntegerv" || name == "glGetFloatv") {
                const uint32_t pname = uint32_t(q.args[0]);
                uint32_t count = pname == 0x0BA2u || pname == 0x0C10u || pname == 0x0C23u || pname == 0x0C22u ? 4u :
                    pname == 0x0D3Au ? 2u : pname == 0x0BA6u || pname == 0x0BA7u || pname == 0x0BA8u ? 16u :
                    pname == 0x0D33u || pname == 0x0D36u || pname == 0x0D38u || pname == 0x0D3Bu ? 1u : 0u;
                if (!count || !q.args[1]) { q.gap = true; call(c, q); return 0; }
                output_dst = uint32_t(q.args[1]); q.output.resize(size_t(count) * sizeof(uint32_t)); q.args[1] = 0;
            }
            if (name == "glTexImage2D") {
                const uint32_t dst = uint32_t(q.args[8]);
                const uint32_t width = uint32_t(q.args[3]), height = uint32_t(q.args[4]);
                const uint32_t format = uint32_t(q.args[6]), type = uint32_t(q.args[7]);
                uint32_t components = format == 0x1903u || format == 0x1906u || format == 0x1902u || format == 0x1909u ? 1u :
                    format == 0x8227u || format == 0x190Au ? 2u : format == 0x1907u || format == 0x80E0u ? 3u :
                    format == 0x1908u || format == 0x80E1u ? 4u : 0u;
                uint32_t component_size = type == 0x1400u || type == 0x1401u ? 1u : type == 0x1402u || type == 0x1403u || type == 0x140Bu ? 2u :
                    type == 0x1404u || type == 0x1405u || type == 0x1406u ? 4u : 0u;
                uint32_t packed_size = type == 0x8032u || type == 0x8362u ? 1u :
                    type == 0x8363u || type == 0x8364u || type == 0x8033u || type == 0x8034u || type == 0x8035u || type == 0x8366u ? 2u :
                    type == 0x8036u || type == 0x8037u || type == 0x8038u || type == 0x8368u ? 4u : 0u;
                const uint64_t pixel_bytes = packed_size ? packed_size : uint64_t(components) * component_size;
                const uint32_t row_pixels = h.unpack_row_length ? h.unpack_row_length : width;
                const uint64_t raw_row = uint64_t(row_pixels) * pixel_bytes;
                const uint32_t alignment = h.unpack_alignment;
                if (width > 16384 || height > 16384 || !components || (!packed_size && !component_size) || row_pixels < width ||
                    (alignment != 1 && alignment != 2 && alignment != 4 && alignment != 8)) {
                    q.gap = true; call(c, q); return 0;
                }
                const uint64_t row_stride = (raw_row + alignment - 1) & ~(uint64_t(alignment) - 1);
                const uint64_t bytes = height ? uint64_t(h.unpack_skip_rows) * row_stride + uint64_t(h.unpack_skip_pixels) * pixel_bytes + uint64_t(height - 1) * row_stride + uint64_t(width) * pixel_bytes : 0;
                if (bytes > (1u << 26)) { q.gap = true; call(c, q); return 0; }
                if (dst) q.input = c.mem.read_bytes(dst, uint32_t(bytes));
                q.args[8] = 0;
            }
            // Vendor aliases (glUniform4fvARB, glUniform4uivEXT) take the core name's arguments.
            const std::string core = name.size() > 3 && (name.compare(name.size() - 3, 3, "ARB") == 0 || name.compare(name.size() - 3, 3, "EXT") == 0) ? name.substr(0, name.size() - 3) : name;
            if (core.size() >= 10 && core.compare(0, 9, "glUniform") == 0 && core.find("Matrix") == std::string::npos && core.back() == 'v') {
                // The component count is the digit right after "glUniform", not the last digit ("glUniform4uiv").
                const uint32_t components = core[9] >= '1' && core[9] <= '4' ? uint32_t(core[9] - '0') : 0u;
                const uint32_t count = uint32_t(q.args[1]), source = uint32_t(q.args[2]);
                const uint32_t scalar_size = core.find("dv") != std::string::npos || core.find("i64") != std::string::npos ? 8u : 4u;
                uint64_t bytes = uint64_t(count) * components * scalar_size;
                if (!components || (count && !source) || count > (1u << 20) || bytes > (1u << 26)) { q.gap = true; call(c, q); return 0; }
                if (bytes) q.input = c.mem.read_bytes(source, uint32_t(bytes));
                q.args[2] = 0;
            }
            if (name.size() >= 16 && name.compare(0, 9, "glUniform") == 0 && name.find("Matrix") != std::string::npos && name.back() == 'v') {
                const size_t matrix = name.find("Matrix") + 6;
                const uint32_t rows = matrix < name.size() && name[matrix] >= '2' && name[matrix] <= '4' ? uint32_t(name[matrix] - '0') : 0u;
                const bool rectangular = matrix + 1 < name.size() && name[matrix + 1] == 'x';
                const uint32_t columns = rectangular && matrix + 2 < name.size() && name[matrix + 2] >= '2' && name[matrix + 2] <= '4' ? uint32_t(name[matrix + 2] - '0') : rows;
                const uint32_t count = uint32_t(q.args[1]), source = uint32_t(q.args[3]);
                const uint32_t scalar_size = name.find("dv") != std::string::npos ? 8u : 4u;
                uint64_t bytes = uint64_t(count) * rows * columns * scalar_size;
                if (!rows || !columns || (count && !source) || count > (1u << 20) || bytes > (1u << 26)) { q.gap = true; call(c, q); return 0; }
                if (bytes) q.input = c.mem.read_bytes(source, uint32_t(bytes));
                q.args[3] = 0;
            }
            if (name == "glShaderSource") {
                const uint32_t count = uint32_t(q.args[1]), strings = uint32_t(q.args[2]), lengths = uint32_t(q.args[3]);
                if (!count || count > 1024 || !strings || uint64_t(strings) + uint64_t(count) * 4 > UINT32_MAX + uint64_t(1) ||
                    (lengths && uint64_t(lengths) + uint64_t(count) * 4 > UINT32_MAX + uint64_t(1))) { q.gap = true; call(c, q); return 0; }
                uint64_t total = 0; q.shader_sources.reserve(count); if (lengths) q.shader_lengths.reserve(count);
                for (uint32_t i = 0; i < count; ++i) {
                    const uint32_t source = c.mem.r32(strings + i * 4);
                    if (!source) { q.gap = true; call(c, q); return 0; }
                    std::vector<uint8_t> bytes;
                    if (lengths) {
                        const int32_t length = int32_t(c.mem.r32(lengths + i * 4));
                        if (length < 0 || length > (1 << 20)) { q.gap = true; call(c, q); return 0; }
                        bytes = c.mem.read_bytes(source, uint32_t(length)); q.shader_lengths.push_back(length);
                        total += uint32_t(length);
                    } else {
                        const std::string text = c.mem.read_cstr(source, 1u << 20);
                        bytes.assign(text.begin(), text.end()); bytes.push_back(0); total += text.size();
                    }
                    if (total > (1u << 20)) { q.gap = true; call(c, q); return 0; }
                    if (bytes.empty()) bytes.push_back(0);
                    q.shader_sources.push_back(std::move(bytes));
                }
                q.args[2] = q.args[3] = 0;
            }
            const bool custom_pointer = name == "glReadPixels" || name == "glTexImage2D" || name == "glShaderSource" ||
                name == "glGetIntegerv" || name == "glGetFloatv" || name.compare(0, 9, "glUniform") == 0;
            if (!custom_pointer) {
                q.pointers.reserve(arg_count);
                unsigned arg_slot = 0;
                for (unsigned i = 0; i < arg_count; ++i) {
                    const GlArg& metadata = kGlArgs[first_arg + i];
                    if (metadata.kind == GlArgKind::Pointer || metadata.kind == GlArgKind::OutputPointer) {
                        const uint32_t guest_address = uint32_t(q.args[arg_slot]);
                        if (guest_address) {
                            std::string expression = metadata.length;
                            uint64_t elements = 1; size_t position = 0; bool valid = !expression.empty(), first = true; char operation = '*';
                            auto parse_factor = [&](uint64_t& factor) {
                                while (position < expression.size() && expression[position] == ' ') ++position;
                                if (position >= expression.size()) return false;
                                if (expression[position] >= '0' && expression[position] <= '9') {
                                    factor = 0;
                                    while (position < expression.size() && expression[position] >= '0' && expression[position] <= '9') {
                                        unsigned digit = unsigned(expression[position++] - '0');
                                        if (factor > (UINT64_MAX - digit) / 10) return false;
                                        factor = factor * 10 + digit;
                                    }
                                    return true;
                                }
                                size_t start = position;
                                while (position < expression.size() && ((expression[position] >= 'a' && expression[position] <= 'z') ||
                                    (expression[position] >= 'A' && expression[position] <= 'Z') || expression[position] == '_')) ++position;
                                if (start == position) return false;
                                std::string identifier = expression.substr(start, position - start); unsigned length_slot = 0;
                                for (unsigned j = 0; j < arg_count; ++j) {
                                    if (identifier == kGlArgs[first_arg + j].name) { factor = uint32_t(q.args[length_slot]); return true; }
                                    length_slot += kGlArgs[first_arg + j].slots;
                                }
                                return false;
                            };
                            while (valid && position < expression.size()) {
                                uint64_t factor = 0;
                                if (!parse_factor(factor)) { valid = false; break; }
                                if (first) { elements = factor; first = false; }
                                else if (operation == '*') { if (factor && elements > UINT64_MAX / factor) valid = false; else elements *= factor; }
                                else if (!factor || elements % factor) valid = false;
                                else elements /= factor;
                                while (position < expression.size() && expression[position] == ' ') ++position;
                                if (position < expression.size()) {
                                    if (expression[position] != '*' && expression[position] != '/') { valid = false; break; }
                                    operation = expression[position++];
                                }
                            }
                            const uint64_t element_size = kGlArgSizes[first_arg + i];
                            if (element_size && elements > UINT64_MAX / element_size) valid = false;
                            uint64_t bytes = valid ? elements * element_size : 0;
                            if (!valid || bytes > (1u << 26) || bytes > UINT32_MAX) { q.gap = true; call(c, q); return 0; }
                            Host::GlCall::PointerBuffer buffer{}; buffer.guest_address = guest_address; buffer.arg_slot = arg_slot;
                            buffer.output = metadata.kind == GlArgKind::OutputPointer; buffer.bytes.resize(size_t(bytes));
                            if (!buffer.output && bytes) buffer.bytes = c.mem.read_bytes(guest_address, uint32_t(bytes));
                            q.pointers.push_back(std::move(buffer));
                            q.args[arg_slot] = q.pointers.back().bytes.empty() ? 0 : reinterpret_cast<uintptr_t>(q.pointers.back().bytes.data());
                        } else if (metadata.kind == GlArgKind::OutputPointer && !metadata.length[0]) {
                            q.gap = true; call(c, q); return 0;
                        }
                    }
                    arg_slot += metadata.slots;
                }
            }
            if (name == "glPixelStorei") {
                if (!call(c, q) || q.gap) return 0;
                const uint32_t pname = uint32_t(q.args[0]), value = uint32_t(q.args[1]);
                if (pname == 0x0CF5u && (value == 1 || value == 2 || value == 4 || value == 8)) h.unpack_alignment = value;
                else if (pname == 0x0CF2u && value <= (1u << 20)) h.unpack_row_length = value;
                else if (pname == 0x0CF3u && value <= (1u << 20)) h.unpack_skip_rows = value;
                else if (pname == 0x0CF4u && value <= (1u << 20)) h.unpack_skip_pixels = value;
                return uint32_t(q.result);
            }
            if (!call(c, q)) return 0;
            if (!q.gap && (name == "glDeleteBuffers" || name == "glDeleteBuffersARB") && !q.pointers.empty()) {
                auto& ctx = h.gl_ctx();
                const auto& bytes = q.pointers[0].bytes;
                for (size_t off = 0; off + 4 <= bytes.size(); off += 4) {
                    uint32_t id = 0; std::memcpy(&id, bytes.data() + off, 4);
                    if (!id) continue;
                    for (auto it = ctx.bound_buffers.begin(); it != ctx.bound_buffers.end(); ) {
                        if (it->second == id) it = ctx.bound_buffers.erase(it);
                        else ++it;
                    }
                    if (ctx.array_buffer == id) ctx.array_buffer = 0;
                    if (ctx.element_array_buffer == id) ctx.element_array_buffer = 0;
                    auto vao_it = ctx.vao_element_buffers.find(ctx.bound_vao);
                    if (vao_it != ctx.vao_element_buffers.end() && vao_it->second == id) ctx.vao_element_buffers.erase(vao_it);
                    auto map_it = ctx.maps.find(id);
                    if (map_it != ctx.maps.end()) {
                        c.mem.unmap(map_it->second.address, map_it->second.size);
                        ctx.maps.erase(map_it);
                    }
                }
            }
            if (!q.gap && (name == "glDeleteVertexArrays" || name == "glDeleteVertexArraysAPPLE") && !q.pointers.empty()) {
                auto& ctx = h.gl_ctx();
                const auto& bytes = q.pointers[0].bytes;
                for (size_t off = 0; off + 4 <= bytes.size(); off += 4) {
                    uint32_t id = 0; std::memcpy(&id, bytes.data() + off, 4);
                    if (!id) continue;
                    ctx.vao_element_buffers.erase(id);
                    if (ctx.bound_vao == id) switch_vao(0);
                }
            }
            if (!q.gap && !q.output.empty() && output_dst) c.mem.write_bytes(output_dst, q.output.data(), uint32_t(q.output.size()));
            if (!q.gap) for (const auto& pointer_buffer : q.pointers) if (pointer_buffer.output && !pointer_buffer.bytes.empty())
                c.mem.write_bytes(pointer_buffer.guest_address, pointer_buffer.bytes.data(), uint32_t(pointer_buffer.bytes.size()));
            return q.gap ? 0u : uint32_t(q.result);
        });
    }
    // WGL entry points also participate in GetProcAddress dispatch.
    r.add("opengl32.dll", "wglGetCurrentDC", Conv::Stdcall, 0, [&h, count](Cpu& c) -> uint32_t {
        count("wglGetCurrentDC"); if (!h.gl_call) { c.mem.w32(c.fs_base + 0x34, 120); return 0; }
        Host::GlCall q{}; q.name = "wglGetCurrentDC"; h.gl_call(q);
        if (q.last_error) c.mem.w32(c.fs_base + 0x34, q.last_error);
        else if (q.gap) c.mem.w32(c.fs_base + 0x34, 120);
        for (const auto& item : h.dc_handles) if (item.second == q.result) return item.first;
        return 0;
    });
}
inline void register_ws2(Registry& r, Host& h) {
    static constexpr uint32_t kMaxSockIo = 16u << 20;
    static constexpr uint32_t kMaxSockMeta = 4096u;
    static constexpr uint32_t kMaxFdSet = 1024u;
    auto count = [&h](const char* n) { ++h.calls[n]; };
    auto fail_err = [](Cpu& c, uint32_t err, uint32_t ret = 0xFFFFFFFFu) -> uint32_t {
        c.mem.w32(c.fs_base + 0x34, err);
        return ret;
    };
    auto check_range = [](Cpu& c, uint32_t ptr, uint32_t size, uint32_t prot) -> bool {
        if (!size) return ptr != 0;
        if (!ptr || uint64_t(ptr) + size > 0x100000000ull) return false;
        // range_accessible accepts a page that has ANY requested bit: test read and write separately.
        if ((prot & PROT_R) && !c.mem.range_accessible(ptr, size, PROT_R)) return false;
        if ((prot & PROT_W) && !c.mem.range_accessible(ptr, size, PROT_W)) return false;
        return true;
    };
    auto call_host = [&h, fail_err](Cpu& c, Host::SocketCall& q, uint32_t fail_ret = 0xFFFFFFFFu) -> bool {
        if (!h.socket_call) { fail_err(c, 10045, fail_ret); return false; }
        h.socket_call(q);
        if (!q.supported) { fail_err(c, 10045, fail_ret); return false; }
        if (q.result < 0 && q.last_error) c.mem.w32(c.fs_base + 0x34, q.last_error);
        return true;
    };
    auto ensure_scratch = [&h](Cpu& c) -> uint32_t {
        // One scratch page per guest thread: inet_ntoa/gethostbyname results are thread-local on Windows.
        const uint32_t tid = c.fs_base ? c.mem.r32(c.fs_base + 0x24) : 0u;
        uint32_t& slot = h.ws_scratch_pages[tid];
        if (slot && c.mem.range_accessible(slot, Memory::PAGE, PROT_R) && c.mem.range_accessible(slot, Memory::PAGE, PROT_W))
            return slot;
        uint32_t cand = 0x75000000u;
        for (unsigned attempt = 0; attempt < 4096; ++attempt) {
            if (c.mem.free_range(cand, Memory::PAGE)) {
                c.mem.map(cand, Memory::PAGE, PROT_R | PROT_W);
                slot = cand;
                return cand;
            }
            cand += Memory::PAGE;
            if (cand < 0x70000000u || cand >= 0xF0000000u) cand = 0x70000000u;
        }
        return 0;
    };
    auto pack_hostent = [ensure_scratch](Cpu& c, const Host::SocketCall& q) -> uint32_t {
        const uint32_t scratch = ensure_scratch(c);
        if (!scratch) return 0;
        const uint32_t base = scratch + 64u;
        const uint32_t end = scratch + Memory::PAGE;
        std::vector<uint8_t> zeros(Memory::PAGE - 64u, 0);
        c.mem.write_bytes(base, zeros.data(), uint32_t(zeros.size()));
        const size_t aliases_n = std::min<size_t>(q.host_aliases.size(), 16);
        const size_t addrs_n = std::min<size_t>(q.host_addrs.size(), 16);
        uint32_t cur = base + 16u;
        const uint32_t aliases_arr = cur;
        cur += uint32_t((aliases_n + 1) * 4);
        const uint32_t addrs_arr = cur;
        cur += uint32_t((addrs_n + 1) * 4);
        auto write_str = [&](const std::string& s) -> uint32_t {
            if (cur + s.size() + 1 > end) return 0;
            const uint32_t ptr = cur;
            if (!s.empty()) c.mem.write_bytes(ptr, s.data(), uint32_t(s.size()));
            c.mem.w8(ptr + uint32_t(s.size()), 0);
            cur += uint32_t(s.size() + 1);
            return ptr;
        };
        const uint32_t name_ptr = write_str(q.name);
        for (size_t i = 0; i < aliases_n; ++i) {
            const uint32_t p = write_str(q.host_aliases[i]);
            if (!p) break;
            c.mem.w32(aliases_arr + uint32_t(i * 4), p);
        }
        cur = (cur + 3u) & ~3u;
        for (size_t i = 0; i < addrs_n; ++i) {
            const auto& ab = q.host_addrs[i];
            if (ab.empty() || cur + ab.size() > end) break;
            c.mem.write_bytes(cur, ab.data(), uint32_t(ab.size()));
            c.mem.w32(addrs_arr + uint32_t(i * 4), cur);
            cur += uint32_t((ab.size() + 3u) & ~3u);
        }
        c.mem.w32(base + 0, name_ptr);
        c.mem.w32(base + 4, aliases_arr);
        c.mem.w(base + 8, uint16_t(q.host_addrtype), 2);
        c.mem.w(base + 10, uint16_t(q.host_length), 2);
        c.mem.w32(base + 12, addrs_arr);
        return base;
    };
    auto add_ws = [&r](const char* name, uint16_t ord, unsigned argc, std::function<uint32_t(Cpu&)> fn) {
        r.add("ws2_32.dll", name, Conv::Stdcall, argc, std::move(fn));
        r.add_ordinal("ws2_32.dll", ord, name);
    };
    auto startup = [&h, count, fail_err, check_range](Cpu& c) -> uint32_t {
        count("WSAStartup");
        Host::SocketCall q{}; q.kind = Host::SocketCall::Kind::Startup; q.version = uint16_t(c.arg(0));
        if (!h.socket_call) { c.mem.w32(c.fs_base + 0x34, 10093); return 10093; }
        // WSAStartup returns its error code directly; the 400-byte WSADATA must be writable before the host starts up.
        if (!check_range(c, c.arg(1), 400, PROT_W)) return fail_err(c, 10014, 10014);
        h.socket_call(q);
        if (q.result == 0) {
            ++h.wsa_startup_count;  // counted before any guest write so SocketGuard always pairs the native startup
            if (q.data.size() != 400) throw Fault(FaultKind::AccessViolation, c.eip, c.arg(1), "WSAStartup host returned malformed WSADATA");
            c.mem.write_bytes(c.arg(1), q.data.data(), 400);
        }
        if (q.result && q.last_error) c.mem.w32(c.fs_base + 0x34, q.last_error);
        return uint32_t(q.result);
    };
    auto cleanup = [&h, count, fail_err](Cpu& c) -> uint32_t {
        count("WSACleanup");
        // Never forward an unmatched WSACleanup to the host process, which may hold its own Winsock session.
        if (!h.socket_call || h.wsa_startup_count == 0) return fail_err(c, 10093);
        Host::SocketCall q{}; q.kind = Host::SocketCall::Kind::Cleanup;
        // The last guest cleanup retires every open socket token first, so a native handle the OS reuses can never hit a stale entry.
        if (h.wsa_startup_count == 1) h.close_open_sockets();
        h.socket_call(q);
        if (q.result == 0 && h.wsa_startup_count > 0) --h.wsa_startup_count;
        if (q.result && q.last_error) c.mem.w32(c.fs_base + 0x34, q.last_error);
        return uint32_t(q.result);
    };
    // Winsock errors live in the thread's last-error slot, the same one the failing routes write.
    auto last_error = [count](Cpu& c) -> uint32_t { count("WSAGetLastError"); return c.mem.r32(c.fs_base + 0x34); };
    auto set_last_error = [count](Cpu& c) -> uint32_t { count("WSASetLastError"); c.mem.w32(c.fs_base + 0x34, c.arg(0)); return 0; };
    r.add("ws2_32.dll", "WSAStartup", Conv::Stdcall, 2, startup);
    r.add("ws2_32.dll", "#115", Conv::Stdcall, 2, startup);
    r.add_ordinal("ws2_32.dll", 115, "WSAStartup");
    r.add("ws2_32.dll", "WSACleanup", Conv::Stdcall, 0, cleanup);
    r.add("ws2_32.dll", "#116", Conv::Stdcall, 0, cleanup);
    r.add_ordinal("ws2_32.dll", 116, "WSACleanup");
    r.add("ws2_32.dll", "WSAGetLastError", Conv::Stdcall, 0, last_error);
    r.add("ws2_32.dll", "#111", Conv::Stdcall, 0, last_error);
    r.add_ordinal("ws2_32.dll", 111, "WSAGetLastError");
    r.add("ws2_32.dll", "WSASetLastError", Conv::Stdcall, 1, set_last_error);
    r.add("ws2_32.dll", "#112", Conv::Stdcall, 1, set_last_error);
    r.add_ordinal("ws2_32.dll", 112, "WSASetLastError");

    add_ws("WSAAsyncSelect", 101, 4, [count, fail_err](Cpu& c) -> uint32_t {
        count("WSAAsyncSelect");
        return fail_err(c, 10045);
    });
    add_ws("htons", 9, 1, [count](Cpu& c) -> uint32_t {
        count("htons");
        const uint16_t v = uint16_t(c.arg(0));
        return uint32_t(uint16_t((v << 8) | (v >> 8)));
    });
    add_ws("ntohs", 15, 1, [count](Cpu& c) -> uint32_t {
        count("ntohs");
        const uint16_t v = uint16_t(c.arg(0));
        return uint32_t(uint16_t((v << 8) | (v >> 8)));
    });
    add_ws("htonl", 8, 1, [count](Cpu& c) -> uint32_t {
        count("htonl");
        const uint32_t v = c.arg(0);
        return ((v & 0xffu) << 24) | ((v & 0xff00u) << 8) | ((v & 0xff0000u) >> 8) | ((v & 0xff000000u) >> 24);
    });
    add_ws("ntohl", 14, 1, [count](Cpu& c) -> uint32_t {
        count("ntohl");
        const uint32_t v = c.arg(0);
        return ((v & 0xffu) << 24) | ((v & 0xff00u) << 8) | ((v & 0xff0000u) >> 8) | ((v & 0xff000000u) >> 24);
    });
    add_ws("inet_addr", 11, 1, [count, fail_err](Cpu& c) -> uint32_t {
        count("inet_addr");
        const uint32_t cp = c.arg(0);
        if (!cp || !c.mem.range_accessible(cp, 1, PROT_R)) return fail_err(c, 10014);
        const std::string s = c.mem.read_cstr(cp, 256);
        if (s.empty()) return 0xFFFFFFFFu;
        uint32_t parts[4]{};
        size_t nparts = 0;
        const char* p = s.c_str();
        for (;;) {
            if (nparts >= 4 || !*p) return 0xFFFFFFFFu;
            int base = 10;
            if (p[0] == '0') {
                if (p[1] == 'x' || p[1] == 'X') { base = 16; p += 2; if (!*p) return 0xFFFFFFFFu; }
                else base = 8;
            }
            uint64_t val = 0;
            bool any = false;
            while (*p) {
                unsigned d = 255;
                if (*p >= '0' && *p <= '9') d = unsigned(*p - '0');
                else if (base == 16 && *p >= 'a' && *p <= 'f') d = unsigned(*p - 'a' + 10);
                else if (base == 16 && *p >= 'A' && *p <= 'F') d = unsigned(*p - 'A' + 10);
                else break;
                if (d >= unsigned(base)) return 0xFFFFFFFFu;
                any = true;
                val = val * unsigned(base) + d;
                if (val > 0xFFFFFFFFull) return 0xFFFFFFFFu;
                ++p;
            }
            if (!any) return 0xFFFFFFFFu;
            parts[nparts++] = uint32_t(val);
            if (*p == '.') { ++p; continue; }
            if (*p == '\0') break;
            return 0xFFFFFFFFu;
        }
        uint32_t host_addr = 0;
        if (nparts == 1) host_addr = parts[0];
        else if (nparts == 2) { if (parts[0] > 0xffu || parts[1] > 0xffffffu) return 0xFFFFFFFFu; host_addr = (parts[0] << 24) | parts[1]; }
        else if (nparts == 3) { if (parts[0] > 0xffu || parts[1] > 0xffu || parts[2] > 0xffffu) return 0xFFFFFFFFu; host_addr = (parts[0] << 24) | (parts[1] << 16) | parts[2]; }
        else { if (parts[0] > 0xffu || parts[1] > 0xffu || parts[2] > 0xffu || parts[3] > 0xffu) return 0xFFFFFFFFu; host_addr = (parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3]; }
        return ((host_addr & 0xffu) << 24) | ((host_addr & 0xff00u) << 8) | ((host_addr & 0xff0000u) >> 8) | ((host_addr & 0xff000000u) >> 24);
    });
    add_ws("inet_ntoa", 12, 1, [count, call_host, ensure_scratch](Cpu& c) -> uint32_t {
        count("inet_ntoa");
        Host::SocketCall q{};
        q.kind = Host::SocketCall::Kind::InetNtoa;
        q.args[0] = c.arg(0);
        if (!call_host(c, q, 0) || q.result < 0) return 0;
        const uint32_t scratch = ensure_scratch(c);
        if (!scratch) return 0;
        const std::string s = q.name.substr(0, 63);
        if (!s.empty()) c.mem.write_bytes(scratch, s.data(), uint32_t(s.size()));
        c.mem.w8(scratch + uint32_t(s.size()), 0);
        return scratch;
    });
    add_ws("socket", 23, 3, [&h, count, call_host](Cpu& c) -> uint32_t {
        count("socket");
        Host::SocketCall q{};
        q.kind = Host::SocketCall::Kind::Socket;
        q.args[0] = c.arg(0);
        q.args[1] = c.arg(1);
        q.args[2] = c.arg(2);
        if (!call_host(c, q) || q.result < 0 || q.socket == ~uintptr_t(0)) return 0xFFFFFFFFu;
        return h.map_native_socket(q.socket);
    });
    add_ws("closesocket", 3, 1, [&h, count, call_host](Cpu& c) -> uint32_t {
        count("closesocket");
        const uint32_t token = c.arg(0);
        Host::SocketCall q{};
        q.kind = Host::SocketCall::Kind::CloseSocket;
        uintptr_t native = ~uintptr_t(0);
        const bool known = h.lookup_socket(token, native);
        q.socket = known ? native : ~uintptr_t(0);
        if (!call_host(c, q)) return 0xFFFFFFFFu;
        if (q.result == 0 && known) h.forget_socket(token);
        return uint32_t(q.result);
    });
    auto sock_addr_in = [&h, fail_err, check_range, call_host](Cpu& c, Host::SocketCall::Kind kind) -> uint32_t {
        Host::SocketCall q{};
        q.kind = kind;
        uintptr_t native = ~uintptr_t(0);
        h.lookup_socket(c.arg(0), native);
        q.socket = native;
        const uint32_t name = c.arg(1);
        const int32_t namelen = int32_t(c.arg(2));
        if (namelen < 0 || uint32_t(namelen) > kMaxSockMeta || (namelen > 0 && !check_range(c, name, uint32_t(namelen), PROT_R)))
            return fail_err(c, namelen > int32_t(kMaxSockMeta) ? 10022 : 10014);
        if (!name && namelen == 0) return fail_err(c, 10014);
        if (namelen > 0) q.addr = c.mem.read_bytes(name, uint32_t(namelen));
        if (!call_host(c, q)) return 0xFFFFFFFFu;
        return uint32_t(q.result);
    };
    add_ws("bind", 2, 3, [count, sock_addr_in](Cpu& c) -> uint32_t { count("bind"); return sock_addr_in(c, Host::SocketCall::Kind::Bind); });
    add_ws("connect", 4, 3, [count, sock_addr_in](Cpu& c) -> uint32_t { count("connect"); return sock_addr_in(c, Host::SocketCall::Kind::Connect); });
    add_ws("listen", 13, 2, [&h, count, call_host](Cpu& c) -> uint32_t {
        count("listen");
        Host::SocketCall q{};
        q.kind = Host::SocketCall::Kind::Listen;
        uintptr_t native = ~uintptr_t(0);
        h.lookup_socket(c.arg(0), native);
        q.socket = native;
        q.args[0] = c.arg(1);
        if (!call_host(c, q)) return 0xFFFFFFFFu;
        return uint32_t(q.result);
    });
    add_ws("accept", 1, 3, [&h, count, fail_err, check_range, call_host](Cpu& c) -> uint32_t {
        count("accept");
        Host::SocketCall q{};
        q.kind = Host::SocketCall::Kind::Accept;
        uintptr_t native = ~uintptr_t(0);
        h.lookup_socket(c.arg(0), native);
        q.socket = native;
        const uint32_t addr = c.arg(1), addrlen = c.arg(2);
        int32_t cap = 0;
        if (addr) {
            if (!check_range(c, addrlen, 4, PROT_R | PROT_W)) return fail_err(c, 10014);
            cap = int32_t(c.mem.r32(addrlen));
            if (cap < 0) return fail_err(c, 10014);
            cap = std::min<int32_t>(cap, int32_t(kMaxSockMeta));
            if (cap > 0 && !check_range(c, addr, uint32_t(cap), PROT_W)) return fail_err(c, 10014);
            q.has_addr = true;
            q.args[0] = uint32_t(cap);
        }
        if (!call_host(c, q) || q.result < 0 || q.socket == ~uintptr_t(0)) return 0xFFFFFFFFu;
        const uint32_t guest_sock = h.map_native_socket(q.socket);
        if (addr) {
            c.mem.w32(addrlen, q.args[0]);
            const uint32_t copy_n = uint32_t(std::min<size_t>(q.addr.size(), size_t(cap)));
            if (copy_n) c.mem.write_bytes(addr, q.addr.data(), copy_n);
        }
        return guest_sock;
    });
    add_ws("shutdown", 22, 2, [&h, count, call_host](Cpu& c) -> uint32_t {
        count("shutdown");
        Host::SocketCall q{};
        q.kind = Host::SocketCall::Kind::Shutdown;
        uintptr_t native = ~uintptr_t(0);
        h.lookup_socket(c.arg(0), native);
        q.socket = native;
        q.args[0] = c.arg(1);
        if (!call_host(c, q)) return 0xFFFFFFFFu;
        return uint32_t(q.result);
    });
    add_ws("send", 19, 4, [&h, count, fail_err, check_range, call_host](Cpu& c) -> uint32_t {
        count("send");
        Host::SocketCall q{};
        q.kind = Host::SocketCall::Kind::Send;
        uintptr_t native = ~uintptr_t(0);
        h.lookup_socket(c.arg(0), native);
        q.socket = native;
        const uint32_t buf = c.arg(1);
        const int32_t len = int32_t(c.arg(2));
        if (len < 0) return fail_err(c, 10022);
        const uint32_t send_len = std::min(uint32_t(len), kMaxSockIo);
        if (send_len && !check_range(c, buf, send_len, PROT_R)) return fail_err(c, 10014);
        if (send_len) q.data = c.mem.read_bytes(buf, send_len);
        q.args[0] = c.arg(3);
        if (!call_host(c, q)) return 0xFFFFFFFFu;
        return uint32_t(q.result);
    });
    add_ws("recv", 16, 4, [&h, count, fail_err, check_range, call_host](Cpu& c) -> uint32_t {
        count("recv");
        Host::SocketCall q{};
        q.kind = Host::SocketCall::Kind::Recv;
        uintptr_t native = ~uintptr_t(0);
        h.lookup_socket(c.arg(0), native);
        q.socket = native;
        const uint32_t buf = c.arg(1);
        const int32_t len = int32_t(c.arg(2));
        if (len < 0) return fail_err(c, 10022);
        const uint32_t recv_len = std::min(uint32_t(len), kMaxSockIo);
        if (recv_len && !check_range(c, buf, recv_len, PROT_W)) return fail_err(c, 10014);
        q.args[0] = recv_len;
        q.args[1] = c.arg(3);
        if (!call_host(c, q)) return 0xFFFFFFFFu;
        if (q.result < 0) {
            // WSAEMSGSIZE: the truncated prefix still reaches the caller's buffer.
            if (q.last_error == 10040) {
                const uint32_t prefix = uint32_t(std::min<size_t>(q.data.size(), recv_len));
                if (prefix) c.mem.write_bytes(buf, q.data.data(), prefix);
            }
            return 0xFFFFFFFFu;
        }
        const uint32_t copy_n = uint32_t(std::min<size_t>(size_t(q.result), std::min<size_t>(q.data.size(), recv_len)));
        if (copy_n) c.mem.write_bytes(buf, q.data.data(), copy_n);
        return copy_n;
    });
    add_ws("sendto", 20, 6, [&h, count, fail_err, check_range, call_host](Cpu& c) -> uint32_t {
        count("sendto");
        Host::SocketCall q{};
        q.kind = Host::SocketCall::Kind::SendTo;
        uintptr_t native = ~uintptr_t(0);
        h.lookup_socket(c.arg(0), native);
        q.socket = native;
        const uint32_t buf = c.arg(1), to = c.arg(4);
        const int32_t len = int32_t(c.arg(2)), tolen = int32_t(c.arg(5));
        if (len < 0) return fail_err(c, 10022);
        const uint32_t send_len = std::min(uint32_t(len), kMaxSockIo);
        if (send_len && !check_range(c, buf, send_len, PROT_R)) return fail_err(c, 10014);
        if (to) {
            if (tolen < 0 || uint32_t(tolen) > kMaxSockMeta || (tolen > 0 && !check_range(c, to, uint32_t(tolen), PROT_R)))
                return fail_err(c, tolen > int32_t(kMaxSockMeta) ? 10022 : 10014);
            q.has_addr = true;
            if (tolen > 0) q.addr = c.mem.read_bytes(to, uint32_t(tolen));
        }
        if (send_len) q.data = c.mem.read_bytes(buf, send_len);
        q.args[0] = c.arg(3);
        if (!call_host(c, q)) return 0xFFFFFFFFu;
        return uint32_t(q.result);
    });
    add_ws("recvfrom", 17, 6, [&h, count, fail_err, check_range, call_host](Cpu& c) -> uint32_t {
        count("recvfrom");
        Host::SocketCall q{};
        q.kind = Host::SocketCall::Kind::RecvFrom;
        uintptr_t native = ~uintptr_t(0);
        h.lookup_socket(c.arg(0), native);
        q.socket = native;
        const uint32_t buf = c.arg(1), from = c.arg(4), fromlen = c.arg(5);
        const int32_t len = int32_t(c.arg(2));
        if (len < 0) return fail_err(c, 10022);
        const uint32_t recv_len = std::min(uint32_t(len), kMaxSockIo);
        if (recv_len && !check_range(c, buf, recv_len, PROT_W)) return fail_err(c, 10014);
        int32_t cap = 0;
        if (from) {
            if (!check_range(c, fromlen, 4, PROT_R | PROT_W)) return fail_err(c, 10014);
            cap = int32_t(c.mem.r32(fromlen));
            if (cap < 0) return fail_err(c, 10014);
            cap = std::min<int32_t>(cap, int32_t(kMaxSockMeta));
            if (cap > 0 && !check_range(c, from, uint32_t(cap), PROT_W)) return fail_err(c, 10014);
            q.has_addr = true;
            q.args[2] = uint32_t(cap);
        }
        q.args[0] = recv_len;
        q.args[1] = c.arg(3);
        if (!call_host(c, q)) return 0xFFFFFFFFu;
        if (q.result < 0) {
            // WSAEMSGSIZE: the truncated prefix and the sender address still reach the caller.
            if (q.last_error == 10040) {
                const uint32_t prefix = uint32_t(std::min<size_t>(q.data.size(), recv_len));
                if (prefix) c.mem.write_bytes(buf, q.data.data(), prefix);
                if (from) {
                    c.mem.w32(fromlen, q.args[2]);
                    const uint32_t addr_n = uint32_t(std::min<size_t>(q.addr.size(), size_t(cap)));
                    if (addr_n) c.mem.write_bytes(from, q.addr.data(), addr_n);
                }
            }
            return 0xFFFFFFFFu;
        }
        const uint32_t copy_n = uint32_t(std::min<size_t>(size_t(q.result), std::min<size_t>(q.data.size(), recv_len)));
        if (copy_n) c.mem.write_bytes(buf, q.data.data(), copy_n);
        if (from) {
            c.mem.w32(fromlen, q.args[2]);
            const uint32_t addr_n = uint32_t(std::min<size_t>(q.addr.size(), size_t(cap)));
            if (addr_n) c.mem.write_bytes(from, q.addr.data(), addr_n);
        }
        return copy_n;
    });
    add_ws("setsockopt", 21, 5, [&h, count, fail_err, check_range, call_host](Cpu& c) -> uint32_t {
        count("setsockopt");
        Host::SocketCall q{};
        q.kind = Host::SocketCall::Kind::SetSockOpt;
        uintptr_t native = ~uintptr_t(0);
        h.lookup_socket(c.arg(0), native);
        q.socket = native;
        q.args[0] = c.arg(1);
        q.args[1] = c.arg(2);
        const uint32_t optval = c.arg(3);
        const int32_t optlen = int32_t(c.arg(4));
        if (optlen < 0 || uint32_t(optlen) > kMaxSockMeta || (optlen > 0 && !check_range(c, optval, uint32_t(optlen), PROT_R)))
            return fail_err(c, optlen > int32_t(kMaxSockMeta) ? 10022 : 10014);
        if (optlen > 0) q.data = c.mem.read_bytes(optval, uint32_t(optlen));
        if (!call_host(c, q)) return 0xFFFFFFFFu;
        return uint32_t(q.result);
    });
    add_ws("getsockopt", 7, 5, [&h, count, fail_err, check_range, call_host](Cpu& c) -> uint32_t {
        count("getsockopt");
        Host::SocketCall q{};
        q.kind = Host::SocketCall::Kind::GetSockOpt;
        uintptr_t native = ~uintptr_t(0);
        h.lookup_socket(c.arg(0), native);
        q.socket = native;
        q.args[0] = c.arg(1);
        q.args[1] = c.arg(2);
        const uint32_t optval = c.arg(3), optlen = c.arg(4);
        // SO_BSP_STATE returns a CSADDR_INFO holding native 64-bit pointers: it cannot be copied into 32-bit guest memory.
        if (c.arg(1) == 0xFFFFu && c.arg(2) == 0x1009u) return fail_err(c, 10042);
        if (!check_range(c, optlen, 4, PROT_R | PROT_W)) return fail_err(c, 10014);
        int32_t olen = int32_t(c.mem.r32(optlen));
        if (olen < 0) return fail_err(c, 10014);
        olen = std::min<int32_t>(olen, int32_t(kMaxSockMeta));
        if (olen > 0 && !check_range(c, optval, uint32_t(olen), PROT_W)) return fail_err(c, 10014);
        q.args[2] = uint32_t(olen);
        q.has_addr = optval != 0;
        if (!call_host(c, q) || q.result < 0) return 0xFFFFFFFFu;
        c.mem.w32(optlen, q.args[2]);
        const uint32_t copy_n = uint32_t(std::min<size_t>(q.data.size(), size_t(olen)));
        if (optval && copy_n) c.mem.write_bytes(optval, q.data.data(), copy_n);
        return uint32_t(q.result);
    });
    add_ws("ioctlsocket", 10, 3, [&h, count, fail_err, check_range, call_host](Cpu& c) -> uint32_t {
        count("ioctlsocket");
        Host::SocketCall q{};
        q.kind = Host::SocketCall::Kind::IoctlSocket;
        uintptr_t native = ~uintptr_t(0);
        h.lookup_socket(c.arg(0), native);
        q.socket = native;
        const uint32_t argp = c.arg(2);
        if (!check_range(c, argp, 4, PROT_R | PROT_W)) return fail_err(c, 10014);
        q.args[0] = c.arg(1);
        q.args[1] = c.mem.r32(argp);
        if (!call_host(c, q) || q.result < 0) return 0xFFFFFFFFu;
        c.mem.w32(argp, q.args[1]);
        return uint32_t(q.result);
    });
    auto sock_addr_out = [&h, fail_err, check_range, call_host](Cpu& c, Host::SocketCall::Kind kind) -> uint32_t {
        Host::SocketCall q{};
        q.kind = kind;
        uintptr_t native = ~uintptr_t(0);
        h.lookup_socket(c.arg(0), native);
        q.socket = native;
        const uint32_t name = c.arg(1), namelen = c.arg(2);
        if (!check_range(c, namelen, 4, PROT_R | PROT_W)) return fail_err(c, 10014);
        int32_t cap = int32_t(c.mem.r32(namelen));
        if (cap < 0) return fail_err(c, 10014);
        cap = std::min<int32_t>(cap, int32_t(kMaxSockMeta));
        if (!name || (cap > 0 && !check_range(c, name, uint32_t(cap), PROT_W))) return fail_err(c, 10014);
        q.args[0] = uint32_t(cap);
        if (!call_host(c, q) || q.result < 0) return 0xFFFFFFFFu;
        c.mem.w32(namelen, q.args[0]);
        const uint32_t copy_n = uint32_t(std::min<size_t>(q.addr.size(), size_t(cap)));
        if (copy_n) c.mem.write_bytes(name, q.addr.data(), copy_n);
        return uint32_t(q.result);
    };
    add_ws("getsockname", 6, 3, [count, sock_addr_out](Cpu& c) -> uint32_t { count("getsockname"); return sock_addr_out(c, Host::SocketCall::Kind::GetSockName); });
    add_ws("getpeername", 5, 3, [count, sock_addr_out](Cpu& c) -> uint32_t { count("getpeername"); return sock_addr_out(c, Host::SocketCall::Kind::GetPeerName); });
    add_ws("gethostname", 57, 2, [count, fail_err, check_range, call_host](Cpu& c) -> uint32_t {
        count("gethostname");
        const uint32_t name = c.arg(0);
        const int32_t namelen = int32_t(c.arg(1));
        if (!name || namelen < 0) return fail_err(c, 10014);
        const uint32_t cap = std::min<uint32_t>(uint32_t(namelen), kMaxSockMeta);
        if (cap && !check_range(c, name, cap, PROT_W)) return fail_err(c, 10014);
        Host::SocketCall q{};
        q.kind = Host::SocketCall::Kind::GetHostName;
        q.args[0] = cap;
        if (!call_host(c, q) || q.result < 0) return 0xFFFFFFFFu;
        if (cap) {
            const uint32_t copy_n = uint32_t(std::min<size_t>(q.name.size(), size_t(cap - 1)));
            if (copy_n) c.mem.write_bytes(name, q.name.data(), copy_n);
            c.mem.w8(name + copy_n, 0);
        }
        return uint32_t(q.result);
    });
    add_ws("select", 18, 5, [&h, count, fail_err, check_range, call_host](Cpu& c) -> uint32_t {
        count("select");
        if (!h.socket_call) return fail_err(c, 10045);
        const uint32_t readfds = c.arg(1), writefds = c.arg(2), exceptfds = c.arg(3), timeout = c.arg(4);
        Host::SocketCall q{};
        q.kind = Host::SocketCall::Kind::Select;
        q.args[0] = c.arg(0);
        std::map<uintptr_t, uint32_t> local_map;
        auto read_set = [&](uint32_t ptr, std::vector<uintptr_t>& out) -> bool {
            if (!ptr) return true;
            if (!check_range(c, ptr, 4, PROT_R | PROT_W)) { fail_err(c, 10014); return false; }
            const uint32_t n = c.mem.r32(ptr);
            if (n > kMaxFdSet) { fail_err(c, 10022); return false; }
            if (n && !check_range(c, ptr, 4 + n * 4, PROT_R | PROT_W)) { fail_err(c, 10014); return false; }
            out.reserve(n);
            for (uint32_t i = 0; i < n; ++i) {
                const uint32_t tok = c.mem.r32(ptr + 4 + i * 4);
                uintptr_t native = ~uintptr_t(0);
                if (!h.lookup_socket(tok, native)) { fail_err(c, 10038); return false; }
                local_map[native] = tok;
                out.push_back(native);
            }
            return true;
        };
        if (!read_set(readfds, q.read_fds) || !read_set(writefds, q.write_fds) || !read_set(exceptfds, q.except_fds))
            return 0xFFFFFFFFu;
        if (q.read_fds.empty() && q.write_fds.empty() && q.except_fds.empty())
            return fail_err(c, 10022);
        if (timeout) {
            if (!check_range(c, timeout, 8, PROT_R)) return fail_err(c, 10014);
            q.has_timeout = true;
            q.timeout_sec = int32_t(c.mem.r32(timeout));
            q.timeout_usec = int32_t(c.mem.r32(timeout + 4));
            if (q.timeout_sec < 0 || q.timeout_usec < 0) return fail_err(c, 10022);
        }
        if (!call_host(c, q) || q.result < 0) return 0xFFFFFFFFu;
        auto write_set = [&](uint32_t ptr, const std::vector<uintptr_t>& list) {
            if (!ptr) return;
            uint32_t n = 0;
            for (uintptr_t native : list) {
                auto it = local_map.find(native);
                const uint32_t tok = (it != local_map.end()) ? it->second : h.map_native_socket(native);
                if (tok != 0xFFFFFFFFu) {
                    c.mem.w32(ptr + 4 + n * 4, tok);
                    ++n;
                }
            }
            c.mem.w32(ptr, n);
        };
        write_set(readfds, q.read_fds);
        write_set(writefds, q.write_fds);
        write_set(exceptfds, q.except_fds);
        return uint32_t(q.result);
    });
    add_ws("__WSAFDIsSet", 151, 2, [count, check_range](Cpu& c) -> uint32_t {
        count("__WSAFDIsSet");
        const uint32_t fd = c.arg(0), set_ptr = c.arg(1);
        if (!check_range(c, set_ptr, 4, PROT_R)) return 0;
        const uint32_t n = std::min<uint32_t>(c.mem.r32(set_ptr), kMaxFdSet);
        if (!n || !check_range(c, set_ptr, 4 + n * 4, PROT_R)) return 0;
        for (uint32_t i = 0; i < n; ++i)
            if (c.mem.r32(set_ptr + 4 + i * 4) == fd) return 1;
        return 0;
    });
    add_ws("gethostbyname", 52, 1, [count, fail_err, check_range, call_host, pack_hostent](Cpu& c) -> uint32_t {
        count("gethostbyname");
        const uint32_t name_ptr = c.arg(0);
        if (name_ptr && !check_range(c, name_ptr, 1, PROT_R)) return fail_err(c, 10014, 0);
        Host::SocketCall q{};
        q.kind = Host::SocketCall::Kind::GetHostByName;
        q.has_addr = name_ptr != 0;
        if (name_ptr) q.name = c.mem.read_cstr(name_ptr, 1024);
        if (!call_host(c, q, 0) || q.result < 0) return 0;
        return pack_hostent(c, q);
    });
    add_ws("gethostbyaddr", 51, 3, [count, fail_err, check_range, call_host, pack_hostent](Cpu& c) -> uint32_t {
        count("gethostbyaddr");
        const uint32_t addr = c.arg(0);
        const int32_t len = int32_t(c.arg(1));
        if (len < 0 || uint32_t(len) > kMaxSockMeta || (len > 0 && !check_range(c, addr, uint32_t(len), PROT_R)))
            return fail_err(c, len > int32_t(kMaxSockMeta) ? 10022 : 10014, 0);
        Host::SocketCall q{};
        q.kind = Host::SocketCall::Kind::GetHostByAddr;
        q.args[0] = c.arg(2);
        q.has_addr = addr != 0;
        if (addr && len > 0) q.addr = c.mem.read_bytes(addr, uint32_t(len));
        if (!call_host(c, q, 0) || q.result < 0) return 0;
        return pack_hostent(c, q);
    });
    // wsock32.dll is Winsock 1.1 over the same routes. Its ordinals are 1.1's (inet_addr 10, inet_ntoa 11, ioctlsocket 12,
    // where ws2_32 uses 11, 12 and 10), and its getsockopt/setsockopt take 1.1's IPPROTO_IP option numbers (winsock.h),
    // rewritten to ws2_32's (ws2ipdef.h) for the call.
    static const struct { const char* name; uint16_t ordinal; } wsock32_exports[] = {
        {"accept", 1}, {"bind", 2}, {"closesocket", 3}, {"connect", 4}, {"getpeername", 5}, {"getsockname", 6}, {"getsockopt", 7},
        {"htonl", 8}, {"htons", 9}, {"inet_addr", 10}, {"inet_ntoa", 11}, {"ioctlsocket", 12}, {"listen", 13}, {"ntohl", 14},
        {"ntohs", 15}, {"recv", 16}, {"recvfrom", 17}, {"select", 18}, {"send", 19}, {"sendto", 20}, {"setsockopt", 21},
        {"shutdown", 22}, {"socket", 23}, {"gethostbyaddr", 51}, {"gethostbyname", 52}, {"gethostname", 57}, {"WSAAsyncSelect", 101},
        {"WSAGetLastError", 111}, {"WSASetLastError", 112}, {"WSAStartup", 115}, {"WSACleanup", 116}, {"__WSAFDIsSet", 151}};
    for (const auto& e : wsock32_exports) {
        const Thunk& ws2 = r.map.at({"ws2_32.dll", Registry::key_sym(e.name)});
        std::function<uint32_t(Cpu&)> fn = ws2.fn;
        if (!strcmp(e.name, "getsockopt") || !strcmp(e.name, "setsockopt"))
            fn = [inner = ws2.fn](Cpu& c) -> uint32_t {
                // IP_OPTIONS 1 stays; MULTICAST_IF/TTL/LOOP, ADD/DROP_MEMBERSHIP 2-6 -> 9-13; TTL 7 -> 4; TOS 8 -> 3; DONTFRAGMENT 9 -> 14.
                static const uint32_t ws2_option[10] = {0, 1, 9, 10, 11, 12, 13, 4, 3, 14};
                const uint32_t slot = c.reg[ESP] + 12, option = c.mem.r32(slot);
                if (c.arg(1) != 0 || option >= 10) return inner(c);  // not IPPROTO_IP
                struct OptionRestore { Memory& mem; uint32_t slot, value; ~OptionRestore() { mem.w32(slot, value); } } restore{c.mem, slot, option};
                c.mem.w32(slot, ws2_option[option]);
                return inner(c);
            };
        r.add("wsock32.dll", e.name, ws2.conv, ws2.argc, std::move(fn));
        r.add_ordinal("wsock32.dll", e.ordinal, e.name);
    }
}
}
