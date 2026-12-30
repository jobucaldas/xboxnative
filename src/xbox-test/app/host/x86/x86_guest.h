// SPDX-License-Identifier: GPL-3.0-or-later
// Guest OS surface for the PE32 interpreter (milestone 1/2): the kernel32 and
// msvcrt calls a real i686 CRT startup and a console program make. Every guest
// pointer is bounds- and permission-checked through Memory, so a bad pointer is
// a Fault and never a host access. Buffers the guest hands us are copied in and
// out; no guest address is ever treated as a host pointer.
//
// Only the (dll, symbol) pairs registered here are served. Anything else stays a
// named UnresolvedImport Fault, so an unimplemented API is reported by name
// instead of being silently stubbed. That is deliberate: a milestone subset is
// never mistaken for general Win32 support.
#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <stdexcept>
#include <tuple>
#include <string>
#include <thread>
#include <vector>
#if defined(_WIN32)
#include <windows.h>
#elif defined(__linux__)
#include <sys/sysinfo.h>  // GlobalMemoryStatus: host RAM and swap
#endif
#include "x86_win32.h"
#include "x86_steam.h"
#include "x86_version.h"
#include "x86_dinput8.h"
#include "x86_castle_and_sys.h"
#include "x86_d3d9.h"
#include "x86_d3d8.h"
#include "x86_d3d11.h"
#include "x86_dsound.h"
#include "x86_x3daudio.h"
#include "x86_xact.h"
#include "x86_dxdiag.h"
#include "x86_xaudio2.h"
#include "x86_gdi_advapi_ws2.h"
namespace x86 {
// Loaded guest DLLs, shared between the loader and the Guest surface. Kept in
// x86_pe.h's Dll form so GetProcAddress reads the same export tables the
// import binder filled.
struct Dll;
// UTF-8 -> UTF-16 code units (supplementary planes become surrogate pairs).
// Malformed, overlong, surrogate or out-of-range sequences give U+FFFD per bad lead byte.
inline std::u16string utf8_to_utf16(const std::string& s) {
    std::u16string out;
    for(size_t i=0;i<s.size();){
        uint8_t b=uint8_t(s[i]);
        uint32_t cp=0xFFFDu; size_t len=1;
        if(b<0x80){cp=b;}
        else if(b>=0xC2&&b<=0xF4){
            size_t need=b>=0xF0?3:b>=0xE0?2:1;
            uint32_t v=b&(0x3Fu>>need); bool ok=i+need<s.size();
            for(size_t k=1;ok&&k<=need;++k){uint8_t t=uint8_t(s[i+k]);if((t&0xC0)!=0x80)ok=false;else v=(v<<6)|(t&0x3Fu);}
            static const uint32_t min_cp[]={0,0x80,0x800,0x10000};
            if(ok&&v>=min_cp[need]&&v<=0x10FFFFu&&!(v>=0xD800&&v<=0xDFFF)){cp=v;len=need+1;}
        }
        i+=len;
        if(cp>=0x10000){cp-=0x10000;out.push_back(char16_t(0xD800+(cp>>10)));out.push_back(char16_t(0xDC00+(cp&0x3FF)));}
        else out.push_back(char16_t(cp));
    }
    return out;
}

// 8x8 glyphs for printable ASCII 0x20..0x7e (public domain font8x8_basic): bit 0 of a row byte is
// the leftmost pixel. TextOut scales them to the selected font's cell, there is no native rasterizer.
inline constexpr uint8_t gdi_glyphs[95][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},{0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00},{0x36,0x36,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x36,0x36,0x7F,0x36,0x7F,0x36,0x36,0x00},{0x0C,0x3E,0x03,0x1E,0x30,0x1F,0x0C,0x00},{0x00,0x63,0x33,0x18,0x0C,0x66,0x63,0x00},
    {0x1C,0x36,0x1C,0x6E,0x3B,0x33,0x6E,0x00},{0x06,0x06,0x03,0x00,0x00,0x00,0x00,0x00},{0x18,0x0C,0x06,0x06,0x06,0x0C,0x18,0x00},
    {0x06,0x0C,0x18,0x18,0x18,0x0C,0x06,0x00},{0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00},{0x00,0x0C,0x0C,0x3F,0x0C,0x0C,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x06},{0x00,0x00,0x00,0x3F,0x00,0x00,0x00,0x00},{0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x00},
    {0x60,0x30,0x18,0x0C,0x06,0x03,0x01,0x00},{0x3E,0x63,0x73,0x7B,0x6F,0x67,0x3E,0x00},{0x0C,0x0E,0x0C,0x0C,0x0C,0x0C,0x3F,0x00},
    {0x1E,0x33,0x30,0x1C,0x06,0x33,0x3F,0x00},{0x1E,0x33,0x30,0x1C,0x30,0x33,0x1E,0x00},{0x38,0x3C,0x36,0x33,0x7F,0x30,0x78,0x00},
    {0x3F,0x03,0x1F,0x30,0x30,0x33,0x1E,0x00},{0x1C,0x06,0x03,0x1F,0x33,0x33,0x1E,0x00},{0x3F,0x33,0x30,0x18,0x0C,0x0C,0x0C,0x00},
    {0x1E,0x33,0x33,0x1E,0x33,0x33,0x1E,0x00},{0x1E,0x33,0x33,0x3E,0x30,0x18,0x0E,0x00},{0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x00},
    {0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x06},{0x18,0x0C,0x06,0x03,0x06,0x0C,0x18,0x00},{0x00,0x00,0x3F,0x00,0x00,0x3F,0x00,0x00},
    {0x06,0x0C,0x18,0x30,0x18,0x0C,0x06,0x00},{0x1E,0x33,0x30,0x18,0x0C,0x00,0x0C,0x00},{0x3E,0x63,0x7B,0x7B,0x7B,0x03,0x1E,0x00},
    {0x0C,0x1E,0x33,0x33,0x3F,0x33,0x33,0x00},{0x3F,0x66,0x66,0x3E,0x66,0x66,0x3F,0x00},{0x3C,0x66,0x03,0x03,0x03,0x66,0x3C,0x00},
    {0x1F,0x36,0x66,0x66,0x66,0x36,0x1F,0x00},{0x7F,0x46,0x16,0x1E,0x16,0x46,0x7F,0x00},{0x7F,0x46,0x16,0x1E,0x16,0x06,0x0F,0x00},
    {0x3C,0x66,0x03,0x03,0x73,0x66,0x7C,0x00},{0x33,0x33,0x33,0x3F,0x33,0x33,0x33,0x00},{0x1E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00},
    {0x78,0x30,0x30,0x30,0x33,0x33,0x1E,0x00},{0x67,0x66,0x36,0x1E,0x36,0x66,0x67,0x00},{0x0F,0x06,0x06,0x06,0x46,0x66,0x7F,0x00},
    {0x63,0x77,0x7F,0x7F,0x6B,0x63,0x63,0x00},{0x63,0x67,0x6F,0x7B,0x73,0x63,0x63,0x00},{0x1C,0x36,0x63,0x63,0x63,0x36,0x1C,0x00},
    {0x3F,0x66,0x66,0x3E,0x06,0x06,0x0F,0x00},{0x1E,0x33,0x33,0x33,0x3B,0x1E,0x38,0x00},{0x3F,0x66,0x66,0x3E,0x36,0x66,0x67,0x00},
    {0x1E,0x33,0x07,0x0E,0x38,0x33,0x1E,0x00},{0x3F,0x2D,0x0C,0x0C,0x0C,0x0C,0x1E,0x00},{0x33,0x33,0x33,0x33,0x33,0x33,0x3F,0x00},
    {0x33,0x33,0x33,0x33,0x33,0x1E,0x0C,0x00},{0x63,0x63,0x63,0x6B,0x7F,0x77,0x63,0x00},{0x63,0x63,0x36,0x1C,0x1C,0x36,0x63,0x00},
    {0x33,0x33,0x33,0x1E,0x0C,0x0C,0x1E,0x00},{0x7F,0x63,0x31,0x18,0x4C,0x66,0x7F,0x00},{0x1E,0x06,0x06,0x06,0x06,0x06,0x1E,0x00},
    {0x03,0x06,0x0C,0x18,0x30,0x60,0x40,0x00},{0x1E,0x18,0x18,0x18,0x18,0x18,0x1E,0x00},{0x08,0x1C,0x36,0x63,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF},{0x0C,0x0C,0x18,0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x1E,0x30,0x3E,0x33,0x6E,0x00},
    {0x07,0x06,0x06,0x3E,0x66,0x66,0x3B,0x00},{0x00,0x00,0x1E,0x33,0x03,0x33,0x1E,0x00},{0x38,0x30,0x30,0x3E,0x33,0x33,0x6E,0x00},
    {0x00,0x00,0x1E,0x33,0x3F,0x03,0x1E,0x00},{0x1C,0x36,0x06,0x0F,0x06,0x06,0x0F,0x00},{0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x1F},
    {0x07,0x06,0x36,0x6E,0x66,0x66,0x67,0x00},{0x0C,0x00,0x0E,0x0C,0x0C,0x0C,0x1E,0x00},{0x30,0x00,0x30,0x30,0x30,0x33,0x33,0x1E},
    {0x07,0x06,0x66,0x36,0x1E,0x36,0x67,0x00},{0x0E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00},{0x00,0x00,0x33,0x7F,0x7F,0x6B,0x63,0x00},
    {0x00,0x00,0x1F,0x33,0x33,0x33,0x33,0x00},{0x00,0x00,0x1E,0x33,0x33,0x33,0x1E,0x00},{0x00,0x00,0x3B,0x66,0x66,0x3E,0x06,0x0F},
    {0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x78},{0x00,0x00,0x3B,0x6E,0x66,0x06,0x0F,0x00},{0x00,0x00,0x3E,0x03,0x1E,0x30,0x1F,0x00},
    {0x08,0x0C,0x3E,0x0C,0x0C,0x2C,0x18,0x00},{0x00,0x00,0x33,0x33,0x33,0x33,0x6E,0x00},{0x00,0x00,0x33,0x33,0x33,0x1E,0x0C,0x00},
    {0x00,0x00,0x63,0x6B,0x7F,0x7F,0x36,0x00},{0x00,0x00,0x63,0x36,0x1C,0x36,0x63,0x00},{0x00,0x00,0x33,0x33,0x33,0x3E,0x30,0x1F},
    {0x00,0x00,0x3F,0x19,0x0C,0x26,0x3F,0x00},{0x38,0x0C,0x0C,0x07,0x0C,0x0C,0x38,0x00},{0x18,0x18,0x18,0x00,0x18,0x18,0x18,0x00},
    {0x07,0x0C,0x0C,0x38,0x0C,0x0C,0x07,0x00},{0x6E,0x3B,0x00,0x00,0x00,0x00,0x00,0x00},
};

// ---- guest heap: first-fit free list over a lazily mapped guest arena ----
struct GuestHeap {
    Memory& mem;
    uint32_t base, mapped_end = 0, top = 0;
    // The arena never grows to `limit`, where the DLL relocation and VirtualAlloc arenas start, and maps at most
    // `max_mapped` bytes in total, so a bogus request fails instead of exhausting host memory. Pages that something
    // else already mapped (a DLL at its preferred base, say) are skipped, so the arena may be non-contiguous.
    uint32_t limit = 0x38000000u;
    uint64_t mapped_bytes = 0, max_mapped = 0x30000000ull;
    // `size` is the 8-byte aligned arena block; `req_size` is the unrounded size the caller asked for.
    struct Block { uint32_t addr, size; bool free; uint32_t req_size = 0; };
    std::vector<Block> blocks;
    GuestHeap(Memory& m, uint32_t at) : mem(m), base(at) {}
    void map_upto(uint32_t end) {
        if (end <= mapped_end) return;
        uint32_t a = mapped_end ? mapped_end : base;
        uint32_t want = ((end - a) + 0xffffu) & ~0xffffu;
        mem.map(a, want, PROT_R | PROT_W);
        mapped_end = a + want;
        mapped_bytes += want;
    }
    // True when the mapped run can reach `end` as it is, or by mapping free pages up to `end`, within the caps.
    bool room_to(uint64_t end) const {
        if (end <= mapped_end) return true;
        const uint32_t from = mapped_end ? mapped_end : base;
        const uint64_t want = ((end - from) + 0xffffu) & ~uint64_t(0xffff);
        return from + want <= limit && mapped_bytes + want <= max_mapped && mem.free_range(from, uint32_t(want));
    }
    // The pages after the mapped run are taken: continue in the next free 64 KiB aligned range that holds `n` bytes.
    // The unused tail of the old run becomes a free block; blocks stay ordered by address.
    void skip_to_free_range(uint32_t n) {
        const uint64_t want = (uint64_t(n) + 0xffffu) & ~uint64_t(0xffff);
        if (mapped_bytes + want > max_mapped) throw std::runtime_error("PE32 heap exhausted");
        uint64_t cand = (uint64_t(mapped_end) + 0xffffu) & ~uint64_t(0xffff);
        for (;;) {
            if (cand + want > limit) throw std::runtime_error("PE32 heap exhausted");
            uint64_t a = cand;
            while (a < cand + want && !mem.mapped(uint32_t(a))) a += Memory::PAGE;
            if (a >= cand + want) break;
            cand = (a + 0x10000u) & ~uint64_t(0xffff);
        }
        if (top < mapped_end) {
            const Block tail{top, mapped_end - top, true};
            if (!blocks.empty() && blocks.back().free && blocks.back().addr + blocks.back().size == tail.addr) blocks.back().size += tail.size;
            else blocks.push_back(tail);
        }
        top = mapped_end = uint32_t(cand);
    }
    uint32_t alloc(uint32_t n) {
        if (n > 0x7ffffff0u) throw std::runtime_error("PE32 heap allocation exceeds limit");
        const uint32_t req = n;
        if (!n) n = 1;
        n = (n + 7u) & ~7u;
        for (size_t i = 0; i < blocks.size(); ++i) {
            if (!blocks[i].free || blocks[i].size < n) continue;
            uint32_t a = blocks[i].addr, sz = blocks[i].size;
            if (sz >= n + 16) {
                blocks[i].size = n; blocks[i].free = false;
                blocks.insert(blocks.begin() + long(i) + 1, Block{a + n, sz - n, true});
            } else blocks[i].free = false;
            blocks[i].req_size = req;
            return a;
        }
        if (!top) top = mapped_end = base;
        if (uint64_t(top) + n > limit) throw std::runtime_error("PE32 heap exhausted");
        if (!room_to(uint64_t(top) + n)) skip_to_free_range(n);
        map_upto(top + n);
        uint32_t a = top;
        blocks.push_back(Block{a, n, false, req});
        top = a + n;
        return a;
    }
    uint32_t try_alloc(uint32_t n) {
        try { return alloc(n); } catch (const std::exception&) { return 0; }
    }
    // The aligned block size: nonzero for every live block, 0 for an address that is not one. Callers use it as the liveness test.
    uint32_t size_of(uint32_t addr) const {
        for (const Block& b : blocks) if (!b.free && b.addr == addr) return b.size;
        return 0;
    }
    // The size the caller asked for (0 for a 0-byte block or an address that is not live).
    uint32_t requested_size_of(uint32_t addr) const {
        for (const Block& b : blocks) if (!b.free && b.addr == addr) return b.req_size;
        return 0;
    }
    bool live(uint32_t addr) const {
        for (const Block& b : blocks) if (!b.free && b.addr == addr) return true;
        return false;
    }
    void release(uint32_t addr) {
        for (size_t i = 0; i < blocks.size(); ++i) {
            if (blocks[i].addr != addr) continue;
            blocks[i].free = true;
            // Coalesce only blocks that touch: two free blocks either side of an unmapped gap stay separate
            while (i + 1 < blocks.size() && blocks[i + 1].free && blocks[i].addr + blocks[i].size == blocks[i + 1].addr) {  // forward
                blocks[i].size += blocks[i + 1].size; blocks.erase(blocks.begin() + long(i) + 1);
            }
            if (i && blocks[i - 1].free && blocks[i - 1].addr + blocks[i - 1].size == blocks[i].addr) {  // backward
                blocks[i - 1].size += blocks[i].size; blocks.erase(blocks.begin() + long(i));
            }
            return;
        }
    }
    void zero_range(uint32_t from, uint32_t to) {
        const uint8_t zeros[256]{};
        while (from < to) { const uint32_t chunk = std::min<uint32_t>(to - from, uint32_t(sizeof zeros)); mem.write_bytes(from, zeros, chunk); from += chunk; }
    }
    // Moves the block; HEAP_ZERO_MEMORY clears [old requested size, new requested size) so slack bytes never leak.
    uint32_t realloc(uint32_t addr, uint32_t n, bool zero = false) {
        uint32_t old = requested_size_of(addr);
        uint32_t p = alloc(n);
        if (old) mem.write_bytes(p, mem.read_bytes(addr, old < n ? old : n).data(), old < n ? old : n);
        if (zero && n > old) zero_range(p + old, p + n);
        if (addr) release(addr);
        return p;
    }
    // HEAP_REALLOC_IN_PLACE_ONLY: grows into an adjacent free block or the arena top, or shrinks, and otherwise returns 0
    // with the block untouched.
    uint32_t realloc_in_place(uint32_t addr, uint32_t n, bool zero) {
        if (n > 0x7ffffff0u) return 0;
        const uint32_t need = ((n ? n : 1u) + 7u) & ~7u;
        for (size_t i = 0; i < blocks.size(); ++i) {
            if (blocks[i].free || blocks[i].addr != addr) continue;
            const uint32_t old_req = blocks[i].req_size;
            uint32_t total = blocks[i].size;
            if (need > total) {
                size_t last = i; uint32_t end = addr + total;
                if (i + 1 < blocks.size() && blocks[i + 1].free && blocks[i + 1].addr == end) { last = i + 1; end += blocks[i + 1].size; }
                if (uint64_t(addr) + need > end) {
                    const uint64_t want_end = uint64_t(addr) + need;
                    if (last + 1 != blocks.size() || end != top || want_end > limit || !room_to(want_end)) return 0;
                    map_upto(uint32_t(want_end)); top = uint32_t(want_end); end = top;
                }
                if (last != i) blocks.erase(blocks.begin() + long(last));
                total = end - addr;
                blocks[i].size = total;
            }
            if (total >= need + 16) {
                blocks[i].size = need;
                uint32_t rest = total - need;
                if (i + 1 < blocks.size() && blocks[i + 1].free && blocks[i + 1].addr == addr + total) { rest += blocks[i + 1].size; blocks.erase(blocks.begin() + long(i) + 1); }
                blocks.insert(blocks.begin() + long(i) + 1, Block{addr + need, rest, true});
            }
            blocks[i].req_size = n;
            if (zero && n > old_req) zero_range(addr + old_req, addr + n);
            return addr;
        }
        return 0;
    }
    uint32_t try_realloc(uint32_t addr, uint32_t n, uint32_t flags = 0) {
        const bool zero = (flags & 0x08u) != 0;
        if (flags & 0x10u) return addr ? realloc_in_place(addr, n, zero) : 0;
        try { return realloc(addr, n, zero); } catch (const std::exception&) { return 0; }
    }
};

// The one volume the guest sees: its serial number is the same in GetVolumeInformation and GetFileInformationByHandle
constexpr uint32_t kGuestVolumeSerial = 0x12345678u;

// ---- the guest process surface ----
struct Guest {
    using Clock = std::chrono::steady_clock;
    Memory& mem; Host& host; Registry& reg;
    GuestHeap heap;
    static uint64_t steady_millis() {
        return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count());
    }
    static uint64_t steady_micros() {
        return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count());
    }
    uint64_t tick_now() const { return host.tick_count ? host.tick_count() : steady_millis(); }
    static void sleep_until(Clock::time_point deadline) {
        if (Clock::now() < deadline) std::this_thread::sleep_until(deadline);
    }
    static uint32_t remaining_timeout(Clock::time_point deadline, uint32_t timeout) {
        if (timeout == 0xffffffffu) return timeout;
        auto now = Clock::now();
        if (deadline <= now) return 0u;
        auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - now).count();
        return left > 0xfffffffeLL ? 0xfffffffeu : uint32_t(left);
    }
    std::string exe_path, cmdline;
    SteamClientRegistry steam_registry=steam_client_registry_config();
    std::map<std::string,std::string> module_paths=staged_module_paths();
    std::map<uint32_t,bool> steam_registry_keys;
    uint32_t steam_registry_serial=0;
    std::map<uint32_t,uintptr_t> registry_handles;
    uint32_t registry_serial=0;
    std::map<uint32_t,bool> crypto_contexts;
    uint32_t crypto_serial=0;
    std::map<std::string, uint32_t> modules;   // lowercase module name -> guest base
    std::vector<uint32_t> atexit_fns;
    std::vector<uint8_t> iob;                  // 3 FILE structs, guest-visible
    uint32_t iob_addr = 0x7FFD0000;
    uint32_t initenv = 0, commode = 0, fmode = 0, mb_cur_max = 0, errno_ptr = 0;
    uint32_t startupinfo = 0, cmdline_ptr = 0, env_ptr = 0, env_w_ptr = 0, module_name_ptr = 0;
    uint32_t image_base = 0, image_size = 0;  // image_size 0 = unknown: FROM_ADDRESS falls back to a 16 MiB window
    uint32_t image_entry = 0;                 // the executable's absolute entry point, for its PEB.Ldr entry
    bool in_exe_image(uint32_t p) const { return p >= image_base && p - image_base < (image_size ? image_size : 0x1000000u); }
    std::map<std::string, std::string> guest_environment;
    std::map<std::string, std::string> guest_environment_names;
    std::string dll_directory;  // SetDllDirectory: an extra DLL search directory, empty when none
    struct ResourceRef { uint32_t module=0, data=0, size=0; };
    std::map<uint32_t,ResourceRef> resource_handles;
    uint32_t resource_serial=0;
    // HMENU table behind LoadMenuA and the menu routes: a menu owns its items; a popup item owns its submenu's handle.
    struct MenuItem { uint32_t state=0, type=0, id=0, submenu=0; std::string text; };
    struct Menu { std::vector<MenuItem> items; uint32_t parent=0; };
    std::map<uint32_t,Menu> menus;
    uint32_t menu_serial=0;
    // The exe's implicit TLS directory (the runner copies it from its Image, so
    // each new thread gets its own block) and the TEB of the running thread,
    // mirroring Cpu.fs_base for host helpers that have no Cpu.
    Image::Tls exe_tls;
    // TLS images are ordered as the runner's main-thread slot array: loaded DLLs
    // first, then the executable. Direct Guest harnesses leave this empty and
    // use exe_tls as the legacy executable-only fallback.
    std::vector<Image*> tls_images;
    uint32_t cur_teb = TEB_ADDR;
    // EncodePointer/DecodePointer (and the System variants): the security
    // cookie; VC/UCRT startup encodes every function pointer it stores and
    // decodes it on use, so the pair must be a real inverse or a decoded
    // pointer is garbage. The key is per-process ("random-looking" to the
    // guest) and the encoding is XOR, so decode(encode(p)) == p and
    // encode(NULL) == decode(NULL) == NULL hold exactly as the documented
    // pointer == NULL exactly as the documented invariant requires (a plain
    // XOR answers the cookie for NULL and breaks every "encoded pointer not
    // yet set == 0" check the CRT startup makes). A conditional XOR is still
    // a real inverse pair (Bugbot 4559749432).
    uint32_t pointer_cookie = 0x3FD2A71Eu ^ uint32_t(reinterpret_cast<uintptr_t>(this));
    uint32_t encode_ptr(uint32_t p) const { return p ? p ^ pointer_cookie : 0; }
    unsigned heap_serial = 0;
    std::map<uint32_t, uint32_t> heap_handles;  // handle -> arena base
    std::map<uint32_t, uint32_t> critical_section_debug;  // RTL_CRITICAL_SECTION -> debug record
    std::map<uint32_t, uint32_t> virtual_alloc; // allocation base -> reserved size; mapped pages inside it are the committed ones
    // Lowest address the NULL-address VirtualAlloc search starts from: above the DLL relocation arena
    // (0x38000000-0x60000000), lowered when a region is released so its range is reused.
    uint32_t virtual_top = 0x60000000u;
    // Windows reserves in 64 KiB units: a region owns its pages and the tail up to the next 64 KiB boundary.
    static uint64_t virtual_span_end(uint32_t base, uint32_t size) { return (uint64_t(base) + size + 0xffffu) & ~uint64_t(0xffffu); }
    // A search hint is always 64 KiB aligned and never below the arena: a region reserved below it (an explicit
    // low address) must not drag the NULL search into the DLL relocation arena.
    static uint32_t virtual_hint(uint64_t addr) {
        return uint32_t(std::min<uint64_t>(std::max<uint64_t>((addr + 0xffffu) & ~uint64_t(0xffffu), 0x60000000u), 0xffff0000u));
    }
    std::map<uint32_t, uint32_t>::iterator virtual_region_at(uint32_t addr) {
        auto it = virtual_alloc.upper_bound(addr);
        if (it == virtual_alloc.begin()) return virtual_alloc.end();
        --it;
        return uint64_t(addr) < uint64_t(it->first) + it->second ? it : virtual_alloc.end();
    }
    // True when [base, base+size) touches no tracked region (tail included) and no mapped page.
    bool virtual_range_free(uint32_t base, uint32_t size) {
        if (uint64_t(base) + size > Memory::ADDRESS_SPACE_SIZE) return false;
        auto next = virtual_alloc.upper_bound(base);
        if (next != virtual_alloc.begin()) { auto prev = next; --prev; if (virtual_span_end(prev->first, prev->second) > base) return false; }
        if (next != virtual_alloc.end() && uint64_t(next->first) < uint64_t(base) + size) return false;
        return mem.free_range(base, size);
    }
    // First 64 KiB-aligned range of `size` bytes (page multiple) at or above virtual_top; 0 when none is left.
    uint32_t virtual_find(uint32_t size) {
        uint64_t span = (uint64_t(size) + 0xffffu) & ~uint64_t(0xffffu), cand = virtual_hint(virtual_top);
        for (;;) {
            if (cand + span > Memory::ADDRESS_SPACE_SIZE) return 0;
            auto next = virtual_alloc.upper_bound(uint32_t(cand));
            if (next != virtual_alloc.begin()) {
                auto prev = next; --prev;
                uint64_t e = virtual_span_end(prev->first, prev->second);
                if (e > cand) { cand = e; continue; }
            }
            if (next != virtual_alloc.end() && next->first < cand + span) { cand = virtual_span_end(next->first, next->second); continue; }
            bool hit = false;
            for (uint64_t a = cand; a < cand + size && !hit; a += Memory::PAGE)
                if (mem.mapped(uint32_t(a))) { cand = (a + 0x10000u) & ~uint64_t(0xffffu); hit = true; }
            if (!hit) return uint32_t(cand);
        }
    }
    unsigned next_tls = 0, thread_serial = 0;
    uint64_t tls_used = 1;  // TlsAlloc/FlsAlloc slot bitmap; slot 0 reserved (see TlsAlloc)
    std::map<uint32_t, uint32_t> fls_callbacks;  // FLS index -> guest cleanup callback
    struct SrwObject { uint32_t writer = 0; std::map<uint32_t, uint32_t> readers; };
    std::map<uint32_t, SrwObject> srw_locks;  // guest lock address -> current owner(s)
    std::map<uint32_t, uint32_t> sections;  // handle -> size in bytes
    uint32_t section_serial = 0, section_top = 0x64000000u;
    // kernel32 file mappings. The contents live here between views (a file-backed mapping snapshots its file when it is
    // created, so the guest may close the file handle afterwards). A mapping owns one run of guest pages, `view`, taken by
    // its first view; later shared views over a range that run covers are aliases into it and share its pages. `views` counts
    // the live views and the pages go away with the last one. `file` is the guest file handle a writable view is written
    // back to (0 for a pagefile mapping; a closed handle skips the write-back).
    struct FileMapping { uint32_t size = 0, refs = 0, protect = 0, view = 0, file = 0, views = 0; std::u16string name; std::vector<uint8_t> data; };
    // `base` is the address of the mapping's page run; `live` counts the views at exactly this address (the base entry
    // stays at 0 while aliases still use its pages).
    struct FileView { uint32_t id = 0, size = 0, offset = 0; bool copy = false, write = false; uint32_t live = 1, base = 0; };
    std::map<uint32_t, uint32_t> mapping_handles;     // guest handle -> mapping id
    std::map<uint32_t, FileMapping> mappings;
    std::map<std::u16string, uint32_t> mapping_names;
    std::map<uint32_t, FileView> file_views;          // view base -> view
    uint32_t mapping_serial = 0, file_view_hint = 0x64000000u;  // lowest address a new view may take (rewound by unmap)
    // Thread bodies CreateThread recorded (handle, start, param); each body
    // runs at the guest's first blocking wait (see the CreateThread comment).
    // The handle rides along so the body's exit code can be recorded under the
    // handle GetExitCodeThread is called with.
    std::vector<std::tuple<uint32_t, uint32_t, uint32_t>> pending_threads;
    // ExitThread ends only the calling thread (MSDN: "Ends the calling thread"),
    // so a body that calls it is unwound to run_pending_threads by a ThreadExit
    // exception and the guest code after the call never runs. Outside a body
    // (the main thread) ExitThread only records its code: the process keeps
    // going (Bugbot 4559267305). ExitProcess/do_exit ends the process.
    struct ThreadExit {};
    // A worker body parked by park_unsatisfiable_worker: unwound to run_pending_threads
    // like ExitThread, but it never finished, so no exit code is recorded for it. park_blocked_worker throws it too
    // for a resumable park: the body is unwound off the host stack only, its guest context is kept (GuestThread). A worker that suspends itself with
    // SuspendThread is parked the same way (resumably when allowed, otherwise unwound for good): this runner has one host
    // thread, so the body cannot sit suspended while the main thread continues.
    struct ThreadPark {};
    bool in_thread_body = false;
    // The running worker body's thread handle (0 on the main thread) and the handles of workers parked by SuspendThread.
    // ResumeThread clears the marker and reports the prior suspend count (1); a resumably parked body then runs on from its
    // SuspendThread, which returns 0.
    uint32_t current_worker_handle = 0;
    std::set<uint32_t> parked_threads;
    // User-mode APCs queued for the running thread, run in order by an alertable wait. A completion routine takes
    // (error, bytes, OVERLAPPED*), a QueueUserAPC routine takes (param).
    struct Apc { uint32_t routine, argc, args[3]; };
    static constexpr size_t kMaxQueuedApcs = 4096;
    std::vector<Apc> apcs;
    bool queue_apc(uint32_t routine, std::initializer_list<uint32_t> args) {
        if (apcs.size() >= kMaxQueuedApcs || args.size() > 3) return false;
        Apc a{routine, uint32_t(args.size()), {0, 0, 0}};
        std::copy(args.begin(), args.end(), a.args);
        apcs.push_back(a);
        return true;
    }
    // Runs the queued APCs; true when any ran (the wait then ends with WAIT_IO_COMPLETION). The pass is bounded, so a routine
    // that queues itself again cannot hold the wait forever.
    bool drain_apcs(Cpu& c) {
        if (apcs.empty()) return false;
        for (size_t n = 0; n < kMaxQueuedApcs && !apcs.empty(); ++n) {
            const Apc a = apcs.front(); apcs.erase(apcs.begin());
            if (a.argc == 1) c.call(a.routine, {a.args[0]});
            else c.call(a.routine, {a.args[0], a.args[1], a.args[2]});
        }
        return true;
    }
    // Consecutive timed-out non-zero finite waits of the running worker body. A daemon loop such as
    // `while (running) SleepConditionVariableSRW(cv, srw, timeout);` can never be satisfied while its
    // creator waits, so the body is parked once the streak reaches kMaxWorkerIdleWaits. Any acquisition
    // resets it; zero-timeout polls leave it alone. A native-event wait in a body is capped at one
    // Host::WORKER_PARK_SLICE_MS (25 ms) slice, and each capped slice that times out counts as one wait:
    // a body looping on a never-signaled native event parks after 4 slices (about 100 ms of host silence)
    // however large its own timeout is, so it cannot hold the single-threaded creator forever.
    uint32_t worker_idle_waits = 0;
    static constexpr uint32_t kMaxWorkerIdleWaits = 4u;
    // A worker body may sleep on the host clock for up to kWorkerSleepBudgetMs in total, so short timed delays honor
    // elapsed time while longer sleeps skip the host clock. A worker that polls Sleep() parks after kMaxWorkerSleepPolls
    // consecutive polls with fewer than kSleepProgressInsns guest instructions between them; progress resets the count.
    static constexpr uint32_t kMaxWorkerSleepPolls = 64;
    static constexpr uint64_t kSleepProgressInsns = 10000;
    static constexpr uint32_t kWorkerSleepBudgetMs = 100;
    uint32_t worker_sleep_polls = 0;
    uint64_t worker_last_sleep_insn = 0;
    uint32_t worker_slept_ms = 0;
    struct GlobalAtomEntry { std::u16string name; std::u16string key; uint32_t refs = 0; };
    static char16_t fold_upper16(char16_t ch) {
        // ASCII
        if (ch >= 0x0061u && ch <= 0x007Au) return char16_t(ch - 0x0020u);
        // Latin-1 Supplement (skip division sign 0x00F7)
        if (ch >= 0x00E0u && ch <= 0x00F6u) return char16_t(ch - 0x0020u);
        if (ch >= 0x00F8u && ch <= 0x00FEu) return char16_t(ch - 0x0020u);
        if (ch == 0x00FFu) return 0x0178u;
        // Latin Extended-A
        if (ch >= 0x0101u && ch <= 0x012Fu && (ch & 1u)) return char16_t(ch - 1u);
        if (ch >= 0x0133u && ch <= 0x0137u && (ch & 1u)) return char16_t(ch - 1u);
        if (ch >= 0x013Au && ch <= 0x0148u && !(ch & 1u)) return char16_t(ch - 1u);
        if (ch >= 0x014Bu && ch <= 0x0177u && (ch & 1u)) return char16_t(ch - 1u);
        if (ch >= 0x017Au && ch <= 0x017Eu && !(ch & 1u)) return char16_t(ch - 1u);
        if (ch == 0x017Fu) return 0x0053u;
        // Greek and Coptic
        if (ch == 0x03ACu) return 0x0386u;
        if (ch >= 0x03ADu && ch <= 0x03AFu) return char16_t(ch - 0x0025u);
        if (ch >= 0x03B1u && ch <= 0x03C1u) return char16_t(ch - 0x0020u);
        if (ch == 0x03C2u) return 0x03A3u;
        if (ch >= 0x03C3u && ch <= 0x03CBu) return char16_t(ch - 0x0020u);
        if (ch == 0x03CCu) return 0x038Cu;
        if (ch == 0x03CDu) return 0x038Eu;
        if (ch == 0x03CEu) return 0x038Fu;
        // Cyrillic
        if (ch >= 0x0430u && ch <= 0x044Fu) return char16_t(ch - 0x0020u);
        if (ch >= 0x0450u && ch <= 0x045Fu) return char16_t(ch - 0x0050u);
        if (ch >= 0x0461u && ch <= 0x0481u && (ch & 1u)) return char16_t(ch - 1u);
        if (ch >= 0x048Bu && ch <= 0x04BFu && (ch & 1u)) return char16_t(ch - 1u);
        if (ch >= 0x04C2u && ch <= 0x04CEu && !(ch & 1u)) return char16_t(ch - 1u);
        if (ch >= 0x04D1u && ch <= 0x04FFu && (ch & 1u)) return char16_t(ch - 1u);
        return ch;
    }
    static std::u16string fold_global_atom_key(const std::u16string& s) {
        std::u16string out;
        out.reserve(s.size());
        for (char16_t ch : s) out.push_back(fold_upper16(ch));
        return out;
    }
    std::map<std::u16string, uint16_t> global_atoms_by_key;
    std::map<uint16_t, GlobalAtomEntry> global_atoms_by_id;
    uint16_t add_global_atom(const std::u16string& name) {
        const std::u16string key = fold_global_atom_key(name);
        auto it = global_atoms_by_key.find(key);
        if (it != global_atoms_by_key.end()) {
            ++global_atoms_by_id[it->second].refs;
            return it->second;
        }
        for (uint32_t id = 0xC000u; id <= 0xFFFFu; ++id) {
            const uint16_t atom = static_cast<uint16_t>(id);
            if (!global_atoms_by_id.count(atom) && !host.window_class_atoms.count(atom)) {
                global_atoms_by_key[key] = atom;
                global_atoms_by_id[atom] = GlobalAtomEntry{name, key, 1u};
                return atom;
            }
        }
        return 0u;
    }
    uint32_t thread_exit_code = 0;
    std::map<uint32_t, uint32_t> thread_exit_codes;  // handle -> exit code
    std::map<uint32_t, uint32_t> thread_ids;         // handle -> thread identifier
    std::map<uint32_t, uint32_t> thread_stack_sizes; // handle -> dwStackSize the creator asked for (0: default)
    enum class SyncKind { Event, Mutex, Semaphore };
    struct SyncObject { SyncKind kind; std::u16string name; uint32_t refs = 0, owner = 0, recursion = 0, count = 0, maximum = 0; uintptr_t native_event = 0; bool manual = false, signaled = false, abandoned = false; };
    std::map<uint32_t, uint32_t> sync_handles;        // guest handle -> object id
    std::map<uint32_t, SyncObject> sync_objects;
    std::map<std::u16string, uint32_t> sync_names;    // names are case-sensitive (Win32)
    // Thread pool objects (work, timer, wait) are synthetic handles. Each queued
    // callback is a run with its own instance handle, kept in pool_runs until it
    // returns; pool_queue holds the instances that have not run yet, in order.
    enum class PoolKind { Work, Timer, Wait };
    struct PoolObject { PoolKind kind = PoolKind::Work; uint32_t callback = 0, context = 0, event = 0, period = 0; bool armed = false, has_due = false; uint64_t due = 0; };
    struct PoolRun { uint32_t owner = 0, result = 0, free_module = 0; };
    std::map<uint32_t, PoolObject> pool_objects;
    std::map<uint32_t, PoolRun> pool_runs;
    std::vector<uint32_t> pool_queue;
    uint32_t pool_serial = 0, pool_run_serial = 0;
    // Waiters on a key (a condition variable or an address) and the wakes not yet
    // consumed by one of them: a wake with no waiter is lost, as on Windows. A resumably parked condition variable
    // waiter counts in `waiters`, but a wake that reaches it is kept on its WaitDescriptor (`woken`), so `wakes` only
    // holds those for waiters still on a host stack and a later waiter cannot take a parked waiter's wake.
    struct WakeQueue { uint32_t waiters = 0, wakes = 0; };
    std::map<uint32_t, WakeQueue> condition_queues, address_queues;
    // What one resumably parked worker waits on (see "Resumable cooperative workers"); the re-executed stub reads its own
    // arguments, this only decides when it runs again. Handles: WaitForSingleObject(Ex)/WaitForMultipleObjects(Ex) on
    // `handles`. Sleep: Sleep/SleepEx, only its deadline ends it. Condvar: SleepConditionVariableSRW (`lock`, `shared`) or
    // SleepConditionVariableCS (lock 0) on the variable `key`; the parked waiter stays counted in condition_queues[key], so
    // a wake reaches it and is recorded in `woken`. Iocp: GetQueuedCompletionStatus on the port `key`. Suspend: a worker that suspended
    // itself, until ResumeThread. A finite wait carries its absolute `deadline`.
    enum class WaitKind : uint8_t { Handles, Sleep, Condvar, Iocp, Suspend };
    struct WaitDescriptor {
        uint32_t worker = 0; std::vector<uint32_t> handles; bool wait_all = false, has_native = false;
        WaitKind kind = WaitKind::Handles; uint32_t key = 0, lock = 0; bool shared = false, woken = false;
        std::optional<Clock::time_point> deadline;
    };
    static WaitDescriptor handle_wait(std::vector<uint32_t> handles, bool wait_all = false) {
        WaitDescriptor d; d.handles = std::move(handles); d.wait_all = wait_all; return d;
    }
    // How a resumed stub completes without waiting again, taken once by the stub it was made for (take_resume_token):
    // its wait timed out, its port was closed (abandoned), or the host already completed it (a condition variable wake
    // with the lock taken again, a ResumeThread). `esp` is the stub's own ESP, so no other call can take it.
    struct ResumeToken { WaitKind kind = WaitKind::Handles; bool timed_out = false, abandoned = false; uint32_t esp = 0; };
    std::optional<ResumeToken> resume_token;
    std::optional<ResumeToken> take_resume_token(const Cpu& c, WaitKind kind) {
        if (!resume_token || resume_token->kind != kind || resume_token->esp != c.reg[ESP]) return std::nullopt;
        return std::exchange(resume_token, std::nullopt);
    }
    std::map<uint32_t, uint32_t> init_once_context;  // INIT_ONCE word -> context of its completed init
    std::map<uint32_t, uint64_t> file_handles;         // guest handle -> Play host HANDLE
    std::map<uint32_t, uint32_t> process_snapshots;     // CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS) handle -> next entry cursor
    uint32_t process_snapshot_serial = 0;
    std::set<uint32_t> writable_file_handles;        // guest file handles opened with write access (file mappings need one)
    // I/O completion ports (x86_iocp_desktop.h). A port queues packets FIFO; file_keys holds the key of each associated file.
    struct IocpPacket { uint32_t bytes, key, overlapped; };
    struct IocpPort { std::deque<IocpPacket> queue; std::map<uint32_t, uint32_t> file_keys; };
    std::map<uint32_t, IocpPort> iocp_ports;
    uint32_t iocp_serial = 0;
    uint32_t error_mode = 0;                           // SetErrorMode: the process error mode, returned as the previous mode
    std::map<uint32_t, uint32_t> version_text;         // VerQueryValueA text block address -> narrow copy in the guest heap
    std::map<int32_t, uint32_t> std_handles{{-10, Host::H_STDIN}, {-11, Host::H_STDOUT}, {-12, Host::H_STDERR}};
    std::map<uint32_t, uint64_t> find_handles;         // guest search handle -> native find HANDLE
    std::map<uint32_t, std::pair<uint32_t, uint32_t>> com_apartments; // guest thread id -> model, init count
    struct GdiObject { uint32_t kind=0, width=0, height=0, bits=0, bpp=0, color=0; bool top_down=true, stock=false; uint32_t pitch=0, masks[3]{0x7c00u,0x03e0u,0x001fu};  // 16bpp BI_BITFIELDS masks (555 unless a DIB says otherwise)
        // Fonts (kind 3) keep the logical LOGFONT fields verbatim; width/height hold the rasterizer cell size.
        int32_t lf_height=0, lf_width=0, escapement=0, orientation=0; uint32_t weight=0, charset=0, out_precision=0, clip_precision=0, quality=0, pitch_family=0;
        bool italic=false, underline=false, strikeout=false; std::u16string face{}; };
    struct GdiDc { uint32_t bitmap=0, brush=0, pen=0, font=0, bk_color=0x00ffffffu, text_color=0, hwnd=0; int bk_mode=2; bool window=false; };
    std::map<uint32_t, GdiObject> gdi_objects;
    std::map<uint32_t, GdiDc> gdi_dcs;
    uint32_t gdi_serial=0;
    uint32_t file_serial = 0, find_serial = 0, sync_serial = 0, sync_handle_serial = 0;
    static constexpr uint32_t process_id = Host::process_id;     // GetCurrentProcessId; OpenProcess accepts only this id
    std::set<uint32_t> process_handles; uint32_t process_handle_serial = 0;  // OpenProcess results, closable via CloseHandle
    std::map<uint32_t, bool> mm_timers;
    uint32_t mm_timer_serial = 0;
    // Guest DLLs loaded by the process (lowercase module name -> Dll) and the
    // order they were mapped in (DllMain PROCESS_DETACH runs in reverse).
    // `dll_source` supplies DLL bytes by module name; empty = not found.
    std::map<std::string, Dll> dlls;
    std::vector<std::string> dll_order;
    DllSource dll_source;
    std::function<void(uint32_t, uint32_t)> invalidate_dbt;
    // DllMain absolute entry addresses by module name, run by the Cpu after
    // the thunk page is mapped; the loader records them, run_dll_mains
    // dispatches. (Image::entry is already absolute: base + entry RVA.)
    std::map<std::string, uint32_t> dll_entries;
    // LOAD_LIBRARY_AS_DATAFILE / AS_IMAGE_RESOURCE views by base: never in `dlls`, `modules` or PEB.Ldr.
    // Their HMODULE is base | 1 (data file) and/or | 2 (image resource); see resource_module.
    std::map<uint32_t, Dll> data_modules;
    // A module handle as the resource APIs read it: NULL is the executable, and the low two bits a
    // data-file view carries are flags, not address (Windows masks them the same way).
    uint32_t resource_module(uint32_t h) const { return h ? h & ~3u : image_base; }
    bool resource_module_known(uint32_t base) const {
        if (!base) return false;
        if (base == image_base || data_modules.count(base)) return true;
        for (const auto& dll : dlls) if (dll.second.image.base == base) return true;
        return false;
    }
    // The heap arena starts at 0x08000000: above the exe (0x400000) and its
    // stack, below the 0x10000000 base mingw/MSVC give every DLL by default —
    // a DLL at its preferred base and later heap growth must never fight over
    // the same pages (mem.map throws on overlap; Bugbot 4559749442). The
    // 128 MiB headroom is the heap's before it reaches the first DLL; past
    // it the arena skips whatever is mapped (see GuestHeap).
    Guest(Memory& m, Host& h, Registry& r) : mem(m), host(h), reg(r), heap(m, 0x08000000u) {}
    void register_all();
    void register_donor_if_needed(Cpu& c, const std::string& name);  // x86_atl_registrar.h
    // Module names are case-insensitive on Windows, and GetModuleHandleA
    // lowercases its lookup, so every insert goes through here: a mixed-case
    // executable name ("Proteus.exe") must still be found by the guest.
    void add_module(std::string name, uint32_t base) {
        for (auto& ch : name) ch = char(std::tolower((unsigned char)ch));
        modules[name] = base;
    }
    // --- guest-memory helpers ---
    std::string str(uint32_t p) const { return p ? mem.read_cstr(p) : std::string(); }
    std::u16string wstr(uint32_t p) const {
        std::u16string s;
        if (p) for (uint32_t i = 0;; ++i) { uint16_t w = uint16_t(mem.r(p + i * 2, 2)); if (!w) break; s.push_back(w); }
        return s;
    }
    uint32_t put_str(const std::string& s) {
        uint32_t p = heap.alloc(uint32_t(s.size() + 1));
        mem.write_bytes(p, s.c_str(), uint32_t(s.size() + 1));
        return p;
    }
    uint32_t put_wstr(const std::u16string& s) {
        uint32_t p = heap.alloc(uint32_t((s.size() + 1) * 2));
        for (size_t i = 0; i < s.size(); ++i) { mem.w8(p + uint32_t(i * 2), uint8_t(s[i])); mem.w8(p + uint32_t(i * 2 + 1), uint8_t(s[i] >> 8)); }
        mem.w8(p + uint32_t(s.size() * 2), 0); mem.w8(p + uint32_t(s.size() * 2 + 1), 0);
        return p;
    }
    void copy_out(uint32_t dst, const void* src, uint32_t n) { if (dst && n) mem.write_bytes(dst, src, n); }
    void copy_in(void* dst, uint32_t src, uint32_t n) { if (src && n) { auto b = mem.read_bytes(src, n); std::memcpy(dst, b.data(), n); } }
    uint32_t last_error() const { return mem.r32(cur_teb + 0x34); }
    void set_last_error(uint32_t v) { mem.w32(cur_teb + 0x34, v); }
    std::string env_key(std::string s) const { for(char& ch:s) ch=char(std::tolower((unsigned char)ch)); return s; }
    // The standard NT variables every Windows process starts with. A name the
    // harness already set keeps its value; the guest can still change or delete it.
    void seed_nt_environment() {
        static const std::pair<const char*, const char*> defaults[] = {
            {"OS", "Windows_NT"}, {"SystemRoot", "C:\\Windows"}, {"windir", "C:\\Windows"},
            {"ComSpec", "C:\\Windows\\system32\\cmd.exe"}, {"PROCESSOR_ARCHITECTURE", "x86"},
            {"USERPROFILE", "C:\\Users\\Player"},
            {"APPDATA", "C:\\Users\\Player\\AppData\\Roaming"}};
        for (const auto& item : defaults) {
            const std::string key = env_key(item.first);
            if (guest_environment.count(key)) continue;
            guest_environment_names[key] = item.first;
            guest_environment[key] = item.second;
        }
    }
    void rebuild_environment() {
        std::string a; std::u16string w;
        for(const auto& item:guest_environment) { const auto& name=guest_environment_names[item.first];a+=name+"="+item.second; a.push_back(0); for(unsigned char ch:name)w.push_back(ch);w.push_back(u'=');for(unsigned char ch:item.second)w.push_back(ch);w.push_back(0); }
        if(guest_environment.empty()){a.push_back(0);w.push_back(0);}a.push_back(0);w.push_back(0);
        env_ptr=heap.alloc(uint32_t(a.size()));mem.write_bytes(env_ptr,a.data(),uint32_t(a.size()));
        env_w_ptr=heap.alloc(uint32_t(w.size()*2));for(size_t i=0;i<w.size();++i)mem.w(env_w_ptr+uint32_t(i*2),w[i],2);
    }
    uint32_t add_sync_handle(uint32_t id) { uint32_t h=0x70000000u+(++sync_handle_serial);sync_handles[h]=id;++sync_objects[id].refs;return h; }
    std::u16string sync_name(uint32_t namep, bool wide) const {
        if (wide) return wstr(namep);
        std::string narrow = str(namep); std::u16string name;
        for (unsigned char ch : narrow) name.push_back(char16_t(ch));
        return name;
    }
    bool native_event_create_enabled() const {
        if (host.native_events.create) return true;
#if defined(_WIN32)
        return true;
#else
        return false;
#endif
    }
    bool native_event_backend_active() const {
        if (host.native_events.wait_multiple) return true;
#if defined(_WIN32)
        return true;
#else
        return false;
#endif
    }
    uintptr_t native_event_create(bool manual, bool initial, uint32_t& error) const {
        if (host.native_events.create) {
            uintptr_t h = host.native_events.create(manual, initial);
            if (!h) error = 8;
            return h;
        }
#if defined(_WIN32)
        HANDLE event = CreateEventExW(nullptr, nullptr,
            (manual ? CREATE_EVENT_MANUAL_RESET : 0) | (initial ? CREATE_EVENT_INITIAL_SET : 0),
            EVENT_ALL_ACCESS);
        if (!event) { error = GetLastError(); return 0; }
        return reinterpret_cast<uintptr_t>(event);
#else
        (void)manual; (void)initial; (void)error;
        return 0;
#endif
    }
    void native_event_close(uintptr_t handle) const {
        if (!handle) return;
        if (host.native_events.close) { host.native_events.close(handle); return; }
#if defined(_WIN32)
        CloseHandle(reinterpret_cast<HANDLE>(handle));
#endif
    }
    void native_event_set(uintptr_t handle) const {
        if (!handle) return;
        if (host.native_events.set) { host.native_events.set(handle); return; }
#if defined(_WIN32)
        SetEvent(reinterpret_cast<HANDLE>(handle));
#endif
    }
    void native_event_reset(uintptr_t handle) const {
        if (!handle) return;
        if (host.native_events.reset) { host.native_events.reset(handle); return; }
#if defined(_WIN32)
        ResetEvent(reinterpret_cast<HANDLE>(handle));
#endif
    }
    void native_event_pulse(uintptr_t handle) const {
        if (!handle) return;
        if (host.native_events.pulse) { host.native_events.pulse(handle); return; }
#if defined(_WIN32)
        using PulseEventFn = BOOL (WINAPI*)(HANDLE);
        static HMODULE base = LoadLibraryExW(L"kernelbase.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        static HMODULE k32 = LoadLibraryExW(L"kernel32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto pulse = base ? reinterpret_cast<PulseEventFn>(GetProcAddress(base, "PulseEvent")) : nullptr;
        if (!pulse && k32) pulse = reinterpret_cast<PulseEventFn>(GetProcAddress(k32, "PulseEvent"));
        if (pulse) pulse(reinterpret_cast<HANDLE>(handle));
#endif
    }
    uint32_t native_event_wait_multiple(const uintptr_t* handles, uint32_t count, bool wait_all, uint32_t timeout) const {
        if (!count || count > 64 || !handles) return 0xffffffffu;
        if (host.native_events.wait_multiple) return host.native_events.wait_multiple(handles, count, wait_all, timeout);
#if defined(_WIN32)
        HANDLE native[64]{};
        for (uint32_t i = 0; i < count; ++i) native[i] = reinterpret_cast<HANDLE>(handles[i]);
        DWORD waited = count == 1
            ? WaitForSingleObjectEx(native[0], timeout, FALSE)
            : WaitForMultipleObjectsEx(count, native, wait_all ? TRUE : FALSE, timeout, FALSE);
        if (waited == WAIT_TIMEOUT) return 258u;
        if (waited == WAIT_FAILED) return 0xffffffffu;
        if (waited >= WAIT_OBJECT_0 && waited < WAIT_OBJECT_0 + count) return uint32_t(waited - WAIT_OBJECT_0);
        return 0xffffffffu;
#else
        (void)wait_all; (void)timeout;
        return 0xffffffffu;
#endif
    }
    uint32_t create_sync(SyncKind kind, uint32_t namep, bool wide, bool manual, bool initial, int32_t count, int32_t maximum, uint32_t owner) {
        std::u16string name = sync_name(namep, wide); uint32_t id = 0;
        if (!name.empty()) { auto it = sync_names.find(name); if (it != sync_names.end()) { id = it->second; if (sync_objects[id].kind != kind) { set_last_error(6); return 0; } set_last_error(183); } }
        if (!id) { id = ++sync_serial; SyncObject o{}; o.kind=kind; o.name=name; o.manual=manual; o.signaled=initial; o.owner=owner; o.recursion=owner?1u:0u; o.count=uint32_t(count); o.maximum=uint32_t(maximum);
            if (kind == SyncKind::Event && native_event_create_enabled()) {
                uint32_t err = 0;
                o.native_event = native_event_create(manual, initial, err);
                if (!o.native_event) { set_last_error(err ? err : 8); return 0; }
            }
            sync_objects[id]=o; if (!name.empty()) sync_names[name]=id; set_last_error(0); }
        return add_sync_handle(id);
    }
    uint32_t open_sync(SyncKind kind, uint32_t namep, bool wide) { std::u16string name=sync_name(namep,wide);auto it=sync_names.find(name);if(it==sync_names.end()){set_last_error(2);return 0;}if(sync_objects[it->second].kind!=kind){set_last_error(6);return 0;}return add_sync_handle(it->second); }
    bool close_sync(uint32_t h) { auto it=sync_handles.find(h); if(it==sync_handles.end())return false; uint32_t id=it->second; sync_handles.erase(it); auto& o=sync_objects[id]; if(!--o.refs){if(!o.name.empty())sync_names.erase(o.name);
        if(o.native_event)native_event_close(o.native_event);
        sync_objects.erase(id);} wake_parked_waiters(); return true; }
    uint32_t add_mapping_handle(uint32_t id) { uint32_t h=0x62000000u+(++mapping_serial);mapping_handles[h]=id;++mappings[id].refs;return h; }
    // A mapping, and its name, go away once no handle and no view refers to it.
    void drop_mapping(uint32_t id) { auto& m=mappings[id]; if(m.refs||m.view)return; mapping_names.erase(m.name); mappings.erase(id); }
    bool close_mapping(uint32_t h) { auto it=mapping_handles.find(h); if(it==mapping_handles.end())return false; uint32_t id=it->second; mapping_handles.erase(it); --mappings[id].refs; drop_mapping(id); return true; }
    // Host file I/O at an absolute position. The host file pointer is the guest's, so it is restored afterwards.
    bool file_seek(uint64_t native, int64_t distance, uint32_t method, int64_t& position, uint32_t& error) {
        Host::FileCall q{Host::FileCall::Kind::SeekEx}; q.handle=native; q.distance=distance; q.method=method; q.args[0]=1;
        if(!call_file(q)){error=q.error?q.error:120;return false;}
        position=q.position; return true;
    }
    bool file_size_of(uint64_t native, uint64_t& size, uint32_t& error) {
        Host::FileCall q{Host::FileCall::Kind::Size}; q.handle=native; q.args[0]=1;
        if(!call_file(q)){error=q.error?q.error:120;return false;}
        size=(uint64_t(q.args[1])<<32)|uint32_t(q.value); return true;
    }
    // Reads up to `len` bytes at `pos` straight into `dst`; got < len means end of file. The file position is restored.
    bool file_read_at(uint64_t native, uint64_t pos, uint32_t len, uint8_t* dst, uint32_t& got, uint32_t& error) {
        int64_t old=0,at=0; got=0;
        if(!file_seek(native,0,1,old,error)) return false;
        bool ok=file_seek(native,int64_t(pos),0,at,error);
        while(ok&&got<len) {
            const uint32_t want=std::min<uint32_t>(len-got,1u<<24);
            Host::FileCall q{Host::FileCall::Kind::Read}; q.handle=native; q.args[0]=want;
            if(!call_file(q)){error=q.error?q.error:120;ok=false;break;}
            if(!q.args[1]||q.args[1]>want||q.data.size()<q.args[1]) break;
            std::copy(q.data.begin(),q.data.begin()+q.args[1],dst+got); got+=q.args[1];
            if(q.args[1]<want) break;
        }
        uint32_t ignored=0; file_seek(native,old,0,at,ignored); return ok;
    }
    // Writes `len` bytes at `pos`. The file position is restored.
    bool file_write_at(uint64_t native, uint64_t pos, const uint8_t* bytes, uint32_t len, uint32_t& error) {
        int64_t old=0,at=0;
        if(!file_seek(native,0,1,old,error)) return false;
        bool ok=file_seek(native,int64_t(pos),0,at,error);
        for(uint32_t done=0;ok&&done<len;) {
            const uint32_t n=std::min<uint32_t>(len-done,1u<<24);
            Host::FileCall q{Host::FileCall::Kind::Write}; q.handle=native; q.data.assign(bytes+done,bytes+done+n);
            if(!call_file(q)||q.args[0]!=n){error=q.error?q.error:5;ok=false;break;}
            done+=n;
        }
        uint32_t ignored=0; file_seek(native,old,0,at,ignored); return ok;
    }
    // Host bytes live mappings can hold, file-backed and pagefile alike, charged at their full size: a file-backed mapping
    // is copied whole at creation and a pagefile one fills in as views write back. They share one 256 MiB budget.
    static constexpr uint64_t kMappingHostCap = 0x10000000ull;
    uint64_t mapping_host_bytes() const { uint64_t n=0; for(const auto& [id,m]:mappings) n+=m.size; return n; }
    // CreateFileMapping over a file the guest opened. The mapping copies the file into host memory once, here (the guest may
    // close its handle afterwards); live mappings, pagefile ones included, share a 256 MiB budget. A read-only or copy-on-write mapping cannot outgrow
    // its file, a writable one extends the file as Windows does and needs a handle opened for writing.
    uint32_t create_file_mapping(Cpu& c, bool wide) {
        const uint32_t protect=c.arg(2)&0xffu; const uint64_t native=file_handles[c.arg(0)];
        const bool writable=protect==0x04||protect==0x40;
        if(protect!=0x02&&protect!=0x04&&protect!=0x08&&protect!=0x20&&protect!=0x40){set_last_error(87);return 0;}
        if(writable&&!writable_file_handles.count(c.arg(0))){set_last_error(5);return 0;}  // ERROR_ACCESS_DENIED
        const std::u16string name=c.arg(5)?sync_name(c.arg(5),wide):std::u16string();
        if(!name.empty()) {
            auto it=mapping_names.find(name);
            if(it!=mapping_names.end()){set_last_error(183);return add_mapping_handle(it->second);}
            if(sync_names.count(name)){set_last_error(6);return 0;}
        }
        uint32_t error=0; uint64_t file_size=0, size=(uint64_t(c.arg(3))<<32)|c.arg(4);
        if(!file_size_of(native,file_size,error)){set_last_error(error);return 0;}
        if(!size){ if(!file_size){set_last_error(1006);return 0;} size=file_size; }  // ERROR_FILE_INVALID
        if(size>kMappingHostCap||mapping_host_bytes()+size>kMappingHostCap||(size>file_size&&!writable)){set_last_error(8);return 0;}
        const uint32_t id=++mapping_serial; FileMapping m; m.size=uint32_t(size); m.protect=protect; m.name=name; m.file=c.arg(0);
        m.data.assign(size,0); uint32_t got=0;  // the file is read straight into the mapping, past EOF stays zero
        if(!file_read_at(native,0,uint32_t(std::min(size,file_size)),m.data.data(),got,error)){set_last_error(error);return 0;}
        if(size>file_size){ const uint8_t zero=0; if(!file_write_at(native,size-1,&zero,1,error)){set_last_error(error);return 0;} }
        mappings[id]=std::move(m);
        if(!name.empty()) mapping_names[name]=id;
        set_last_error(0); return add_mapping_handle(id);
    }
    // CreateFileMapping(file, attrs, protect, sizeHigh, sizeLow, name). A name that is already a mapping returns a second handle
    // to it with ERROR_ALREADY_EXISTS; a name held by another kind of object is ERROR_INVALID_HANDLE.
    uint32_t create_mapping(Cpu& c, bool wide) {
        const uint32_t protect=c.arg(2)&0xffu; const uint64_t size=(uint64_t(c.arg(3))<<32)|c.arg(4);
        if(c.arg(0)!=0xffffffffu) {
            if(file_handles.count(c.arg(0))) return create_file_mapping(c,wide);
            set_last_error(6); return 0;
        }
        if(protect!=0x02&&protect!=0x04&&protect!=0x08){set_last_error(87);return 0;}
        if(!size){set_last_error(87);return 0;}
        if(size>kMappingHostCap){set_last_error(8);return 0;}
        const std::u16string name=c.arg(5)?sync_name(c.arg(5),wide):std::u16string();
        if(!name.empty()) {
            auto it=mapping_names.find(name);
            if(it!=mapping_names.end()){set_last_error(183);return add_mapping_handle(it->second);}
            if(sync_names.count(name)){set_last_error(6);return 0;}
        }
        if(mapping_host_bytes()+size>kMappingHostCap){set_last_error(8);return 0;}
        const uint32_t id=++mapping_serial; FileMapping m; m.size=uint32_t(size); m.protect=protect; m.name=name; mappings[id]=m;
        if(!name.empty()) mapping_names[name]=id;
        set_last_error(0); return add_mapping_handle(id);
    }
    // OpenFileMapping(access, inherit, name): an absent name is ERROR_FILE_NOT_FOUND, as on a machine where nothing created it.
    uint32_t open_mapping(Cpu& c, bool wide) {
        if(!c.arg(2)){set_last_error(87);return 0;}
        const std::u16string name=sync_name(c.arg(2),wide);
        auto it=mapping_names.find(name);
        if(it==mapping_names.end()){set_last_error(sync_names.count(name)?6u:2u);return 0;}
        if((c.arg(0)&2u)&&mappings[it->second].protect!=0x04&&mappings[it->second].protect!=0x40){set_last_error(5);return 0;}
        return add_mapping_handle(it->second);
    }
    // MapViewOfFile[Ex](handle, access, offsetHigh, offsetLow, bytes[, base]). access: FILE_MAP_COPY 1, WRITE 2, READ 4.
    uint32_t map_view(Cpu& c, uint32_t base) {
        auto h=mapping_handles.find(c.arg(0)); if(h==mapping_handles.end()){set_last_error(6);return 0;}
        const uint32_t id=h->second, access=c.arg(1), offset=c.arg(3); FileMapping& m=mappings[id];
        const bool write=(access&2u)!=0, copy=(access&1u)&&!write;
        const bool can_write=m.protect==0x04||m.protect==0x40, exec=(access&0x20u)&&(m.protect==0x20||m.protect==0x40);
        if((write&&!can_write)||(copy&&(m.protect==0x02||m.protect==0x20))||((access&0x20u)&&!exec)){set_last_error(5);return 0;}
        if(c.arg(2)||(offset&0xffffu)||offset>=m.size){set_last_error(87);return 0;}
        const uint32_t size=c.arg(4)?c.arg(4):m.size-offset;
        if(uint64_t(offset)+size>m.size){set_last_error(87);return 0;}
        if(m.view) {
            // A second view aliases the pages of the first: only a shared view over a range the first covers can.
            FileView& first=file_views[m.view];
            if(copy||first.copy||base||offset<first.offset||uint64_t(offset)+size>uint64_t(first.offset)+first.size)
                throw Fault(FaultKind::Unsupported,c.eip,c.eip,"MapViewOfFile: a second view of one mapping needs shared pages over a range the first view covers");
            const uint32_t alias=m.view+(offset-first.offset);
            const uint8_t was=mem.protect_of(m.view); uint8_t now=uint8_t(was|PROT_R|(write?PROT_W:0)|(exec?PROT_X:0));
            if(now!=was) { mem.protect(m.view,first.size,now); if((now&PROT_X)&&!(was&PROT_X)&&invalidate_dbt) invalidate_dbt(m.view,first.size); }
            if(write) first.write=true;
            auto it=file_views.find(alias);
            if(it==file_views.end()) file_views[alias]=FileView{id,size,offset,false,write,1,m.view};
            else { ++it->second.live; it->second.size=std::max(it->second.size,size); it->second.write=it->second.write||write; }
            ++m.views; set_last_error(0); return alias;
        }
        const uint64_t span=(uint64_t(size)+0xffffu)&~uint64_t(0xffff);
        uint32_t at=base;
        if(base){ if((base&0xffffu)||!mem.free_range(base,size)){set_last_error(487);return 0;} }
        else {
            // First fit in [0x64000000, 0x7FFC0000), 64 KiB steps from the lowest address that may be free, wrapping once;
            // the arena ends below the 0x7FFD0000 runtime pages, and freed views are reused.
            constexpr uint32_t lo=0x64000000u, hi=0x7FFC0000u; uint64_t found=0; bool ok=false;
            for(int pass=0;pass<2&&!ok;++pass) {
                const uint64_t from=pass?lo:std::max<uint64_t>(file_view_hint,lo), to=pass?std::min<uint64_t>(file_view_hint,hi):hi;
                for(uint64_t a=(from+0xffffu)&~uint64_t(0xffff);a+span<=to&&!ok;a+=0x10000u) if(mem.free_range(uint32_t(a),uint32_t(span))){found=a;ok=true;}
            }
            if(!ok){set_last_error(8);return 0;}
            at=uint32_t(found); file_view_hint=uint32_t(found+span);
            if(found+span>section_top) section_top=uint32_t(found+span);  // views stay below section_top, as NtUnmapViewOfSection expects
        }
        mem.map(at,size,PROT_R|PROT_W);
        if(!m.data.empty()) mem.write_bytes(at,m.data.data()+offset,size);  // a file-backed mapping zero-fills past EOF
        if(exec) { mem.protect(at,size,uint8_t(PROT_R|PROT_X|((write||copy)?PROT_W:0))); if(invalidate_dbt) invalidate_dbt(at,size); }
        else if(!write&&!copy) mem.protect(at,size,PROT_R);
        m.view=at; m.views=1; file_views[at]=FileView{id,size,offset,copy,write,1,at}; set_last_error(0); return at;
    }
    // Compares [from, from+len) of a shared writable view with the mapping's copy and writes only the modified runs, to the
    // copy and, while the file handle is still open, to the file. Bytes the guest did not touch are never written, so a
    // WriteFile made since the mapping was created survives. The file keeps its length (the mapping size bounds the view).
    bool flush_view(uint32_t at, const FileView& v, uint32_t from, uint32_t len) {
        FileMapping& m=mappings[v.id];
        if(v.copy||!v.write||!len||!(mem.protect_of(at)&PROT_W)) return true;
        if(m.data.empty()) m.data.assign(m.size,0);
        const auto bytes=mem.read_bytes(from,len); uint8_t* copy=m.data.data()+v.offset+(from-at);
        auto f=file_handles.find(m.file); const bool to_file=m.file&&f!=file_handles.end(); bool ok=true;
        for(uint32_t i=0;i<len;) {
            if(bytes[i]==copy[i]){++i;continue;}
            uint32_t j=i; while(j<len&&bytes[j]!=copy[j]) ++j;
            uint32_t error=0;
            if(to_file&&!file_write_at(f->second,uint64_t(v.offset)+(from-at)+i,bytes.data()+i,j-i,error)){set_last_error(error);ok=false;}
            else std::copy(bytes.begin()+i,bytes.begin()+j,copy+i);
            i=j;
        }
        return ok;
    }
    // The live view whose base is `at`, or end(): a base left with no views (only aliases still use its pages) is not one.
    std::map<uint32_t, FileView>::iterator live_view(uint32_t at) {
        auto it=file_views.find(at); return it!=file_views.end()&&it->second.live?it:file_views.end();
    }
    // A shared view writes its modified bytes back; a copy-on-write view does not. The pages are released with the mapping's
    // last live view, whichever of the aliases that is.
    void unmap_view(uint32_t at) {
        auto it=live_view(at); if(it==file_views.end()) return;
        const FileView v=it->second; FileMapping& m=mappings[v.id];
        flush_view(at,v,at,v.size);
        --it->second.live; --m.views;
        if(m.views) { if(!it->second.live&&v.base!=at) file_views.erase(it); return; }
        const FileView first=file_views[m.view];
        flush_view(m.view,first,m.view,first.size);
        if(invalidate_dbt) invalidate_dbt(m.view,first.size);
        mem.unmap(m.view,first.size);
        for(auto i=file_views.begin();i!=file_views.end();) i=i->second.id==v.id?file_views.erase(i):std::next(i);
        m.view=0; drop_mapping(v.id);
        file_view_hint=std::min(file_view_hint,first.base);
    }
    uint32_t add_file_handle(uint64_t native, bool writable=false) { uint32_t h=0x50000000u+(++file_serial); file_handles[h]=native; if(writable)writable_file_handles.insert(h); return h; }
    bool call_file(Host::FileCall& call) { if(!host.file_call){call.error=120;return false;} host.file_call(call); return call.succeeded; }
    static std::string trim_profile(std::string s) {
        size_t a=s.find_first_not_of(" \t\r\n"), b=s.find_last_not_of(" \t\r\n");
        return a==std::string::npos?std::string():s.substr(a,b-a+1);
    }
    static std::string profile_value(const std::string& text,const std::string& section,const std::string& key,const std::string& fallback) {
        auto fold=[](std::string s){for(char& c:s)c=char(std::tolower((unsigned char)c));return s;};
        std::string current, want_section=fold(section), want_key=fold(key); size_t p=0;
        while(p<=text.size()) { size_t e=text.find_first_of("\r\n",p);if(e==std::string::npos)e=text.size();std::string line=trim_profile(text.substr(p,e-p));p=e+1;
            if(line.empty()||line[0]==';'||line[0]=='#')continue;
            if(line.front()=='['&&line.back()==']'){current=fold(trim_profile(line.substr(1,line.size()-2)));continue;}
            if(current!=want_section)continue;
            size_t eq=line.find('=');
            if(eq==std::string::npos||fold(trim_profile(line.substr(0,eq)))!=want_key)continue;
            std::string v=trim_profile(line.substr(eq+1));
            if(v.size()>=2&&((v.front()==char(34)&&v.back()==char(34))||(v.front()==char(39)&&v.back()==char(39))))v=v.substr(1,v.size()-2);
            return v;
        } return fallback;
    }
    bool profile_file(uint32_t pathp, bool wide, std::string& contents, bool write, uint32_t& error) {
        if(!pathp){error=87;return false;}
        Host::FileCall open{Host::FileCall::Kind::CreateW};if(wide)open.path_w=wstr(pathp);else{std::string path=str(pathp);open.path_w.assign(path.begin(),path.end());}
        open.args[0]=write?0x40000000u:0x80000000u;open.args[1]=3;open.args[2]=write?2u:3u;open.args[3]=0x80;
        if(!call_file(open)){error=open.error?open.error:120;return false;}
        uint64_t handle=open.value;bool ok=false;
        if(write){Host::FileCall q{Host::FileCall::Kind::Write};q.handle=handle;q.data.assign(contents.begin(),contents.end());ok=call_file(q)&&q.args[0]==q.data.size();if(!ok)error=q.error?q.error:5;}
        else {Host::FileCall size{Host::FileCall::Kind::Size};size.handle=handle;if(call_file(size)&&size.value<=16u*1024u*1024u){Host::FileCall read{Host::FileCall::Kind::Read};read.handle=handle;read.args[0]=uint32_t(size.value);ok=call_file(read)&&read.args[1]==size.value;if(ok)contents.assign(read.data.begin(),read.data.end());else error=read.error?read.error:5;}else error=size.error?size.error:223;}
        Host::FileCall close{Host::FileCall::Kind::Close};close.handle=handle;if(!call_file(close)&&ok){ok=false;error=close.error?close.error:5;}
        return ok;
    }
    // WaitForSingleObject runs pending guest bodies first. Native-backed event
    // objects delegate to the OS (or host native event backend) so asynchronous
    // XAudio/DirectSound callbacks can wake a wait; mutexes and semaphores
    // remain synchronous guest-state checks.
    uint32_t sync_wait(Cpu& c, uint32_t h, uint32_t timeout) {
        c.wait_heartbeat(timeout);
        auto it=sync_handles.find(h); if(it==sync_handles.end())return 0xffffffffu; auto& o=sync_objects[it->second];
        uint32_t tid=c.fs_base?c.mem.r32(c.fs_base+0x24):0u; if(!tid)tid=1u;
        if(o.kind==SyncKind::Event&&o.native_event&&native_event_backend_active()){
            // A worker's INFINITE wait gets one bounded slice for host producers (native events, dsound
            // completions); only a timeout there parks the body, so the creator is never blocked by it.
            // The main thread's INFINITE wait is sliced too: between slices cooperative workers are pumped, and a
            // wait that no host producer and no cooperative work wakes within main_infinite_wait_cap_ms faults.
            const bool park=in_thread_body&&timeout==0xffffffffu;
            const bool sliced=main_wait_sliced(timeout);
            auto idle_since=Clock::now();
            for(;;){
                auto cur=sync_handles.find(h);  // a pumped worker may have closed the handle
                if(cur==sync_handles.end()||!sync_objects.count(cur->second))return 0xffffffffu;
                auto& ev=sync_objects[cur->second];
                const uint32_t wait_ms=in_thread_body?std::min<uint32_t>(timeout,worker_slice_ms()):sliced?kMainWaitSliceMs:timeout;
                uint32_t waited=258u;
                bool handled=false;
                if(!host.native_events.wait_multiple&&host.dsound_wait){
                    waited=host.dsound_wait(c,h,wait_ms);
                    handled=waited!=Host::DSOUND_WAIT_UNHANDLED;
                }
                if(!handled)waited=native_event_wait_multiple(&ev.native_event,1,false,wait_ms);
                if(waited==0u){ev.signaled=ev.manual;return wait_acquired(0u);}
                if(waited!=258u)return 0xffffffffu;
                if(park)park_blocked_worker(c,"WaitForSingleObject",{h},false);
                if(!sliced)return wait_timed_out(timeout,"WaitForSingleObject",&c,handle_wait({h}));
                if(!main_wait_slice_done(c,idle_since))throw Fault(FaultKind::Unsupported,c.eip,c.eip,"WaitForSingleObject: unsignaled infinite wait on handle "+std::to_string(h)+" (no host wake within "+std::to_string(main_infinite_wait_cap_ms)+" ms)");
            }
        }
        if(o.kind==SyncKind::Event&&o.signaled){if(!o.manual)o.signaled=false;return wait_acquired(0u);}
        if(o.kind==SyncKind::Semaphore&&o.count){--o.count;return wait_acquired(0u);}
        if(o.kind==SyncKind::Mutex&&(!o.owner||o.owner==tid)){uint32_t r=o.abandoned?0x80u:0u;o.abandoned=false;o.owner=tid;++o.recursion;return wait_acquired(r);}
        if(timeout==0xffffffffu){
            park_blocked_worker(c,"WaitForSingleObject",{h},false);
            // The main thread: parked workers that become runnable may signal the object (handshakes with a worker).
            if(main_pump_wait(c,[&]{return handle_closed(h)||handle_readiness(h,tid)==WaitReadiness::Ready;}))return sync_wait(c,h,0);
            throw Fault(FaultKind::Unsupported,c.eip,c.eip,"WaitForSingleObject: unsignaled infinite wait on handle "+std::to_string(h));
        }
        if(timeout&&!in_thread_body) std::this_thread::sleep_for(std::chrono::milliseconds(timeout));  // a worker body never sleeps on a guest-only wait
        return wait_timed_out(timeout,"WaitForSingleObject",&c,handle_wait({h}));
    }
    // The main thread's INFINITE native-backed wait is sliced into kMainWaitSliceMs host waits. Between slices the
    // cooperative workers are pumped (the yield point where resumable workers run) and the heartbeat is refreshed, so
    // a legitimate host producer (audio callback, device thread) keeps the wait alive. A wait that no producer wakes
    // and no cooperative work progresses for main_infinite_wait_cap_ms can never be satisfied: it faults like a
    // guest-only unsignaled INFINITE wait instead of hanging inside the host call.
    static constexpr uint32_t kMainWaitSliceMs = 50u;
    uint32_t main_infinite_wait_cap_ms = 3000u;
    uint64_t coop_work_serial = 0;  // bumped for every worker body or pool callback run
    bool main_wait_sliced(uint32_t timeout) const { return !in_thread_body && timeout == 0xffffffffu; }
    // After an idle slice: pumps workers, then reports whether the wait may continue (false once the cap expired).
    bool main_wait_slice_done(Cpu& c, Clock::time_point& idle_since) {
        const uint64_t before = coop_work_serial;
        run_pending_threads(c, true);
        const auto now = Clock::now();
        if (coop_work_serial != before) idle_since = now;
        else if (now - idle_since >= std::chrono::milliseconds(main_infinite_wait_cap_ms)) return false;
        c.wait_heartbeat(0xffffffffu);
        return true;
    }
    // A satisfied wait ends the running worker body's idle streak (see worker_idle_waits).
    uint32_t wait_acquired(uint32_t r) { if(in_thread_body){worker_idle_waits=0;worker_sleep_polls=0;} return r; }
    // A wait that timed out: returns WAIT_TIMEOUT. In a worker body a non-zero finite timeout counts
    // toward the idle streak and parks the body once it reaches kMaxWorkerIdleWaits; a zero-timeout
    // poll and an INFINITE wait (parked by its caller) are not counted. A capped native-event slice counts
    // as one timed-out wait, so a native event the host never signals parks the body after about 100 ms.
    // With the stub's CPU and its wait `park`, the body parks resumably when allowed: it runs on once the wait can complete
    // or `timeout` ms pass (the stub then returns its timeout). Otherwise the body is abandoned, as before.
    uint32_t wait_timed_out(uint32_t timeout, const char* what) { return wait_timed_out(timeout, what, nullptr, WaitDescriptor()); }
    uint32_t wait_timed_out(uint32_t timeout, const char* what, const Cpu* c, WaitDescriptor park) {
        if(in_thread_body&&timeout!=0u&&timeout!=0xffffffffu&&++worker_idle_waits>=kMaxWorkerIdleWaits){
            if(c)park_timed_worker(*c,what,std::move(park),timeout);
            park_unsatisfiable_worker(what,true);
        }
        return 258u;
    }
    // validate_only checks the handle array (unknown handles, wait-all duplicates) and returns 0 or 0xffffffff,
    // without running guest threads, waiting or acquiring any object.
    uint32_t sync_wait_multiple(Cpu& c, uint32_t count, uint32_t handles, bool wait_all, uint32_t timeout, bool allow_empty=false, bool validate_only=false) {
        const uint32_t max_count=allow_empty?63u:64u;
        if((!count&&!allow_empty)||count>max_count||(count&&!handles)){set_last_error(87);return 0xffffffffu;}
        Clock::time_point deadline{};
        if(timeout!=0xffffffffu) deadline=Clock::now()+std::chrono::milliseconds(timeout);
        if(validate_only&&!count)return 0u;
        if(!validate_only){run_pending_threads(c);c.wait_heartbeat(timeout);}
        if(!count){
            if(timeout==0xffffffffu){park_unsatisfiable_worker("WaitForMultipleObjects");throw Fault(FaultKind::Unsupported,c.eip,c.eip,"WaitForMultipleObjects: unsignaled infinite wait");}
            if(!in_thread_body)sleep_until(deadline);
            return wait_timed_out(timeout,"WaitForMultipleObjects",&c,handle_wait({}));
        }
        struct WaitEntry {
            uint32_t handle = 0;
            uint32_t object_id = 0;
            uintptr_t native_event = 0;
            uintptr_t aux_event = 0;
            bool is_thread = false;
            bool is_process = false;  // this process (pseudo handle or OpenProcess): never signaled while it runs
        };
        const bool native_active=native_event_backend_active();
        WaitEntry entries[64]{};
        for(uint32_t i=0;i<count;++i){
            uint32_t h=mem.r32(handles+i*4);
            entries[i].handle=h;
            if(thread_ids.count(h)||thread_exit_codes.count(h)){entries[i].is_thread=true;continue;}
            if(h==0xFFFFFFFFu||process_handles.count(h)){entries[i].is_process=true;continue;}
            auto it=sync_handles.find(h);
            if(it==sync_handles.end()||!sync_objects.count(it->second)){set_last_error(6);return 0xffffffffu;}
            entries[i].object_id=it->second;
            const auto& o=sync_objects[it->second];
            if(o.kind==SyncKind::Event&&o.native_event&&native_active){
                entries[i].native_event=o.native_event;
                if(!host.native_events.wait_multiple&&host.dsound_aux_event)
                    entries[i].aux_event=host.dsound_aux_event(h);
            }
        }
        if(wait_all){
            for(uint32_t i=0;i<count;++i){
                for(uint32_t j=i+1;j<count;++j){
                    if(entries[i].is_thread&&entries[j].is_thread&&entries[i].handle==entries[j].handle){set_last_error(87);return 0xffffffffu;}
                    if(entries[i].is_process&&entries[j].is_process){set_last_error(87);return 0xffffffffu;}
                    if(!entries[i].is_thread&&!entries[j].is_thread&&!entries[i].is_process&&!entries[j].is_process&&entries[i].object_id==entries[j].object_id){set_last_error(87);return 0xffffffffu;}
                }
            }
        }
        if(validate_only)return 0u;
        uint32_t tid=c.fs_base?mem.r32(c.fs_base+0x24):0u; if(!tid)tid=1u;
        // A thread handle is ready once its thread ended. A worker whose wait cannot park resumably still sees every
        // thread handle as ready, as before parking was resumable, so it cannot block on a thread that never runs.
        const bool legacy_threads=in_thread_body&&!resumable_park_allowed(c);
        std::vector<uint32_t> waited_handles;
        for(uint32_t i=0;i<count;++i)waited_handles.push_back(entries[i].handle);
        auto guest_ready = [&](const WaitEntry& e) -> bool {
            if(e.is_thread)return legacy_threads||!thread_alive(e.handle);
            if(e.is_process)return false;
            const auto& o=sync_objects[e.object_id];
            if(o.kind==SyncKind::Event)return o.signaled;
            if(o.kind==SyncKind::Semaphore)return o.count!=0;
            if(o.kind==SyncKind::Mutex)return !o.owner||o.owner==tid;
            return false;
        };
        auto guest_acquire = [&](const WaitEntry& e) -> uint32_t {
            if(e.is_thread)return 0u;
            auto& o=sync_objects[e.object_id];
            if(o.kind==SyncKind::Event){if(!o.manual)o.signaled=false;return 0u;}
            if(o.kind==SyncKind::Semaphore){--o.count;return 0u;}
            if(o.kind==SyncKind::Mutex){uint32_t r=o.abandoned?0x80u:0u;o.abandoned=false;o.owner=tid;++o.recursion;return r;}
            return 0xffffffffu;
        };
        auto entry_closed = [&](const WaitEntry& e) { return !e.is_thread&&!e.is_process&&!sync_objects.count(e.object_id); };
        // The lowest-index thread entry whose worker is parked: the main thread abandons it when nothing else can
        // complete its INFINITE wait (a shutdown join on a worker that can never resume).
        auto parked_thread_entry = [&]() -> uint32_t {
            for(uint32_t i=0;i<count;++i)if(entries[i].is_thread&&find_parked(entries[i].handle)!=parked_workers.end())return i;
            return count;
        };
        // Transfer any already-completed waveOut auxiliary event into the guest's
        // native event so readiness checks and wait-all see it without losing it.
        for(uint32_t i=0;i<count;++i){
            if(entries[i].aux_event&&host.dsound_aux_process){
                if(native_event_wait_multiple(&entries[i].aux_event,1,false,0)==0u)
                    host.dsound_aux_process(c,entries[i].handle);
            }
        }

        if(!wait_all){
            const bool sliced=main_wait_sliced(timeout);
            auto idle_since=Clock::now();
            for(;;){
            // In-order scan stops at the lowest-index ready object so no later
            // auto-reset event (guest or native) is ever polled or consumed. A sliced main-thread wait
            // rescans after each pump, so an object a pumped worker signaled is seen in index order.
            for(uint32_t i=0;i<count;++i)
                if(!entries[i].is_thread&&!entries[i].is_process&&!sync_objects.count(entries[i].object_id)){set_last_error(6);return 0xffffffffu;}  // closed by a pumped worker
            for(uint32_t i=0;i<count;++i){
                if(entries[i].native_event){
                    uint32_t waited=native_event_wait_multiple(&entries[i].native_event,1,false,0);
                    if(waited==0u){
                        auto& o=sync_objects[entries[i].object_id];
                        o.signaled=o.manual;
                        return wait_acquired(i);
                    }
                    if(waited!=258u){set_last_error(6);return 0xffffffffu;}
                } else if(guest_ready(entries[i])){
                    uint32_t r=guest_acquire(entries[i]);
                    if(r==0xffffffffu){set_last_error(6);return 0xffffffffu;}
                    return wait_acquired(r+i);
                }
            }
            // Not ready yet: collect unique native handles (preserving lowest guest index)
            // and perform a real blocking native wait.
            uintptr_t native_handles[64]{};
            uint32_t native_to_guest[64]{};
            bool native_is_aux[64]{};
            uint32_t native_count=0;
            auto push_native = [&](uintptr_t nh, uint32_t guest_idx, bool is_aux) {
                if(!nh||native_count>=64)return;
                for(uint32_t k=0;k<native_count;++k)if(native_handles[k]==nh)return;
                native_handles[native_count]=nh;
                native_to_guest[native_count]=guest_idx;
                native_is_aux[native_count]=is_aux;
                ++native_count;
            };
            for(uint32_t i=0;i<count;++i)if(entries[i].native_event)push_native(entries[i].native_event,i,false);
            for(uint32_t i=0;i<count;++i)if(entries[i].aux_event)push_native(entries[i].aux_event,i,true);
            if(!native_count){
                if(timeout==0xffffffffu){
                    park_blocked_worker(c,"WaitForMultipleObjects",waited_handles,false);
                    // The main thread: parked workers that become runnable may signal an object or end a thread.
                    if(main_pump_wait(c,[&]{for(uint32_t i=0;i<count;++i)if(entry_closed(entries[i])||guest_ready(entries[i]))return true;return false;}))continue;
                    const uint32_t stuck=parked_thread_entry();
                    if(stuck<count){abandon_parked_worker(c,entries[stuck].handle,"its creator joins it with an INFINITE wait nothing else can satisfy");continue;}
                    throw Fault(FaultKind::Unsupported,c.eip,c.eip,"WaitForMultipleObjects: unsignaled infinite wait");
                }
                if(!in_thread_body&&parked_thread_entry()<count){
                    // A timed main-thread join on a parked worker: workers run between short sleeps, so the join ends
                    // as soon as the thread does; one nothing can wake is abandoned once such joins stalled.
                    const uint32_t rem=remaining_timeout(deadline,timeout);
                    if(rem){std::this_thread::sleep_for(std::chrono::milliseconds(std::min<uint32_t>(rem,kMainWaitSliceMs)));run_pending_threads(c,true);continue;}
                    const uint32_t stuck=parked_thread_entry();
                    if(abandon_stalled_join(c,entries[stuck].handle))continue;
                    return wait_timed_out(timeout,"WaitForMultipleObjects");
                }
                if(!in_thread_body)sleep_until(deadline);
                return wait_timed_out(timeout,"WaitForMultipleObjects",&c,handle_wait(waited_handles));
            }
            uint32_t rem=remaining_timeout(deadline,timeout);
            if(!rem)return wait_timed_out(timeout,"WaitForMultipleObjects",&c,handle_wait(waited_handles));
            const bool park=in_thread_body&&timeout==0xffffffffu;  // bounded slice for host producers; park only on its timeout
            uint32_t waited=native_event_wait_multiple(native_handles,native_count,false,in_thread_body?std::min<uint32_t>(rem,worker_slice_ms()):sliced?kMainWaitSliceMs:rem);
            if(waited<native_count){
                uint32_t guest_idx=native_to_guest[waited];
                if(native_is_aux[waited]&&host.dsound_aux_process){
                    host.dsound_aux_process(c,entries[guest_idx].handle);
                    native_event_wait_multiple(&entries[guest_idx].native_event,1,false,0);
                }
                auto& o=sync_objects[entries[guest_idx].object_id];
                o.signaled=o.manual;
                return wait_acquired(guest_idx);
            }
            if(waited==258u){
                if(park)park_blocked_worker(c,"WaitForMultipleObjects",waited_handles,false);
                if(!sliced)return wait_timed_out(timeout,"WaitForMultipleObjects",&c,handle_wait(waited_handles));
                if(!main_wait_slice_done(c,idle_since)){
                    const uint32_t stuck=parked_thread_entry();
                    if(stuck<count){abandon_parked_worker(c,entries[stuck].handle,"its creator joins it with an INFINITE wait nothing else can satisfy");idle_since=Clock::now();continue;}
                    throw Fault(FaultKind::Unsupported,c.eip,c.eip,"WaitForMultipleObjects: unsignaled infinite wait (no host wake within "+std::to_string(main_infinite_wait_cap_ms)+" ms)");
                }
                continue;
            }
            set_last_error(6);
            return 0xffffffffu;
            }
        }


        // wait_all == true: atomic-acquire semantics.
        // Check every guest-only object first without consuming anything; if any
        // guest-only object is unready, no native event is touched or consumed.
        for(bool pumped=false;;){
            for(uint32_t i=0;i<count;++i)if(entry_closed(entries[i])){set_last_error(6);return 0xffffffffu;}  // closed by a pumped worker
            uint32_t unready=0;
            while(unready<count&&(entries[unready].native_event||guest_ready(entries[unready])))++unready;
            if(unready==count)break;
            if(timeout==0xffffffffu){
                park_blocked_worker(c,"WaitForMultipleObjects",waited_handles,true);
                // The main thread: parked workers that become runnable may complete the guest-only objects.
                if(!pumped){
                    pumped=true;
                    if(main_pump_wait(c,[&]{
                        for(uint32_t i=0;i<count;++i)if(entry_closed(entries[i]))return true;
                        for(uint32_t i=0;i<count;++i)if(!entries[i].native_event&&!guest_ready(entries[i]))return false;
                        return true;
                    }))continue;
                }
                // Only parked threads nobody can wake are missing: abandon them so the join completes.
                bool only_parked_threads=true;
                for(uint32_t i=0;i<count;++i)
                    if(!entries[i].native_event&&!guest_ready(entries[i])&&!(entries[i].is_thread&&find_parked(entries[i].handle)!=parked_workers.end()))only_parked_threads=false;
                if(only_parked_threads){
                    for(uint32_t i=0;i<count;++i)
                        if(entries[i].is_thread&&find_parked(entries[i].handle)!=parked_workers.end())
                            abandon_parked_worker(c,entries[i].handle,"its creator joins it with an INFINITE wait nothing else can satisfy");
                    continue;
                }
                throw Fault(FaultKind::Unsupported,c.eip,c.eip,"WaitForMultipleObjects: unsignaled infinite wait");
            }
            if(!in_thread_body)sleep_until(deadline);
            return wait_timed_out(timeout,"WaitForMultipleObjects",&c,handle_wait(waited_handles,true));
        }
        uintptr_t native_handles[64]{};
        uint32_t native_entries[64]{};
        uintptr_t aux_handles[64]{};
        uint32_t aux_entries[64]{};
        uint32_t native_count=0, aux_count=0;
        for(uint32_t i=0;i<count;++i){
            if(entries[i].native_event){
                native_handles[native_count]=entries[i].native_event;
                native_entries[native_count]=i;
                ++native_count;
                if(entries[i].aux_event){
                    aux_handles[aux_count]=entries[i].aux_event;
                    aux_entries[aux_count]=i;
                    ++aux_count;
                }
            }
        }
        if(native_count){
            uint32_t waited=258u;
            const bool park=in_thread_body&&timeout==0xffffffffu;  // bounded slices for host producers; park only after an idle one
            const bool sliced=main_wait_sliced(timeout);
            auto idle_since=Clock::now();
            const char* const unsignaled="WaitForMultipleObjects: unsignaled infinite wait";
            // After a pump nothing is acquired yet: a pumped worker may have closed an object or consumed a guest-only
            // one, which fails the wait here exactly as the up-front checks do, before any native event is touched.
            auto idle_slice_continues=[&]{
                if(!main_wait_slice_done(c,idle_since))throw Fault(FaultKind::Unsupported,c.eip,c.eip,std::string(unsignaled)+" (no host wake within "+std::to_string(main_infinite_wait_cap_ms)+" ms)");
                for(uint32_t i=0;i<count;++i)
                    if(!entries[i].is_thread&&!entries[i].is_process&&!sync_objects.count(entries[i].object_id))return false;
                for(uint32_t i=0;i<count;++i)
                    if(!entries[i].native_event&&!guest_ready(entries[i]))throw Fault(FaultKind::Unsupported,c.eip,c.eip,unsignaled);
                return true;
            };
            if(!aux_count){
                for(;;){
                    waited=native_event_wait_multiple(native_handles,native_count,true,in_thread_body?std::min<uint32_t>(remaining_timeout(deadline,timeout),worker_slice_ms()):sliced?kMainWaitSliceMs:remaining_timeout(deadline,timeout));
                    if(waited!=258u||!sliced)break;
                    if(!idle_slice_continues()){set_last_error(6);return 0xffffffffu;}
                }
            } else {
                bool idle_slice=false;  // the last aux slice saw no completion
                for(;;){
                    waited=native_event_wait_multiple(native_handles,native_count,true,0);
                    if(waited!=258u)break;
                    // Re-polled above; still unsignaled after a full idle slice, so no host producer is going to finish it.
                    if(in_thread_body&&idle_slice){if(park)park_blocked_worker(c,"WaitForMultipleObjects",waited_handles,true);break;}  // a finite worker wait ends after one idle slice
                    uint32_t rem=remaining_timeout(deadline,timeout);
                    if(!rem)break;
                    uint32_t slice=in_thread_body?std::min<uint32_t>(rem,worker_slice_ms()):(rem==0xffffffffu||rem>10u)?10u:rem;
                    uint32_t aux_w=native_event_wait_multiple(aux_handles,aux_count,false,slice);
                    if(aux_w<aux_count&&host.dsound_aux_process){
                        host.dsound_aux_process(c,entries[aux_entries[aux_w]].handle);  // completes the wait's native event
                        idle_slice=false;
                        idle_since=Clock::now();
                    }
                    else if(aux_w!=258u){waited=0xffffffffu;break;}
                    else{
                        idle_slice=true;
                        if(sliced&&!idle_slice_continues()){set_last_error(6);return 0xffffffffu;}
                    }
                }
            }
            if(waited==258u){if(park)park_blocked_worker(c,"WaitForMultipleObjects",waited_handles,true);return wait_timed_out(timeout,"WaitForMultipleObjects",&c,handle_wait(waited_handles,true));}
            if(waited>=native_count){set_last_error(6);return 0xffffffffu;}
            for(uint32_t k=0;k<native_count;++k){
                auto& o=sync_objects[entries[native_entries[k]].object_id];
                o.signaled=o.manual;
            }
        }
        // All native events are atomically acquired; now acquire all guest-only objects.
        uint32_t abandoned=0u;
        for(uint32_t i=0;i<count;++i){
            if(entries[i].native_event)continue;
            uint32_t r=guest_acquire(entries[i]);
            if(r==0x80u)abandoned=0x80u;
        }
        return wait_acquired(abandoned);
    }
    void abandon_mutexes(uint32_t tid) { for(auto& kv:sync_objects)if(kv.second.kind==SyncKind::Mutex&&kv.second.owner==tid){kv.second.owner=kv.second.recursion=0;kv.second.abandoned=true;} }
    // A FILE* is one of our three iob entries; anything else is a bad handle.
    // The index is the C stream number: 0 stdin, 1 stdout, 2 stderr.
    int file_index(uint32_t f) const {
        if (f >= iob_addr && f < iob_addr + 3 * 32 && (f - iob_addr) % 32 == 0) return int((f - iob_addr) / 32);
        return -1;
    }
    uint32_t file_ptr(int i) const { return iob_addr + uint32_t(i) * 32; }
    // `which` is a C stream number (0/1/2), the same one file_index returns, so
    // stderr reaches host.err on both the FILE* and the WriteFile path.
    void emit(int which, const std::string& s) {
        (which == 2 ? host.err : host.out) += s;
        if (host.tee) host.tee(s);
    }
    void write_file(int which, const std::string& s) { emit(which, s); }
    // printf-family core. `next` yields the next 32-bit argument slot: the guest
    // stack for printf/fprintf/sprintf, or a walk over the guest va_list for the
    // v* forms (on i386 a va_list is a char* to the first vararg). The i386
    // calling convention aligns every argument to 4 bytes only: a double is two
    // consecutive slots wherever they fall, with no padding before it (mingw's
    // va_arg and msvcrt's own printf both read it that way; measured, not
    // assumed). A `long long`/`__int64` is likewise two slots, low dword first.
    struct FmtArgs { std::function<uint32_t()> next; };
    std::string format(FmtArgs a, const std::string& fmt);
    // Copy a formatted result into guest memory. A negative `cap` means
    // unbounded (sprintf); 0 writes nothing (snprintf with a zero size). With
    // append_nul the result is NUL-terminated inside cap. Returns the full
    // length the format would have produced, as C99 snprintf does.
    int store(const std::string& s, uint32_t out_ptr, int cap, bool append_nul);
    std::string format_stack(Cpu& c, const std::string& fmt, unsigned first_arg) {
        unsigned ai = first_arg;
        return format({[&c, &ai]() { return c.arg(ai++); }}, fmt);
    }
    std::string format_va(const std::string& fmt, uint32_t& ap) {
        return format({[this, &ap]() { uint32_t v = mem.r32(ap); ap += 4; return v; }}, fmt);
    }
    // sprintf/_snprintf/snprintf take their varargs on the stack, not a va_list:
    // only the v* forms walk a pointer.
    int format_stack_to(Cpu& c, uint32_t fmt_ptr, unsigned first_arg, uint32_t out_ptr, int cap, bool append_nul) {
        return store(format_stack(c, str(fmt_ptr), first_arg), out_ptr, cap, append_nul);
    }
    int format_va_to(uint32_t fmt_ptr, uint32_t argp, uint32_t out_ptr, int cap, bool append_nul) {
        return store(format_va(str(fmt_ptr), argp), out_ptr, cap, append_nul);
    }
    // SYSTEMTIME is eight WORDs (year, month, dayOfWeek, day, hour, minute,
    // second, milliseconds), 16 bytes total, so every field is a 2-byte store.
    void fill_system_time(uint32_t p) {
        if (!p) return;
        static const uint16_t f[8] = {2026, 11, 0, 9, 12, 0, 0, 0};
        for (unsigned i = 0; i < 8; ++i) mem.w(p + i * 2, f[i], 2);
    }
    void run_atexit(Cpu& c);
    void do_exit(Cpu& c, uint32_t code);
    // Runs every thread body CreateThread recorded, in creation order, before
    // the blocking wait (or yield) that triggered it proceeds. Each body runs on
    // its own TEB (a page of its own, fs_base pointing at it), so the SEH chain,
    // stack bounds, thread id, LastError and TlsSlots are that thread's, as
    // Windows gives every thread its own TEB. The exe's implicit TLS is per
    // thread too: the TEB's ThreadLocalStoragePointer (fs:[0x2C]) addresses a
    // block copied from the image's TLS template, so __declspec(thread) data is
    // separate per thread (MSDN "Using Thread Local Storage"). TLS callbacks run
    // with DLL_THREAD_ATTACH before the body and DLL_THREAD_DETACH after it, on
    // the thread's own TEB; the TEB and block are freed when the thread ends.
    // The main thread's TEB is restored afterwards.
    static constexpr uint64_t kThreadBudget = 300ull * 1000 * 1000;  // instructions per thread body run
    static constexpr uint32_t kThreadRegionBase = 0x7E000000u;      // thread TEBs: above the DLL and section arenas
    struct ThreadTeb { uint32_t base, size; };
    struct ThreadTebMapping {
        Memory& mem;
        ThreadTeb teb;
        bool active = true;
        ~ThreadTebMapping() { if (active) mem.unmap(teb.base, teb.size); }
        void release() { if (active) { mem.unmap(teb.base, teb.size); active = false; } }
    };
    // Each worker runs on a stack of its own, as Windows gives every thread one:
    // [base, top) in its own window below D3D9_GUEST_BASE (0x7D000000), with an unmapped page below it so an overflow
    // faults instead of writing into a neighbour. dwStackSize == 0 uses the executable's PE stack reserve
    // (defaulting to 1 MiB when no PE stack is configured), and every request is clamped to [256 KiB, 2 MiB]
    // and rounded up to a page.
    static constexpr uint32_t kThreadStackRegionBase = 0x78000000u, kThreadStackRegionEnd = 0x7D000000u;
    static constexpr uint32_t kThreadStackStep = 0x10000u, kThreadStackMin = 0x40000u;
    static constexpr uint32_t kThreadStackDefault = 0x100000u, kThreadStackMax = 0x200000u;
    uint32_t default_thread_stack_size = 0;
    struct ThreadStack { uint32_t base, size; uint32_t top() const { return base + size; } };
    struct ThreadStackMapping {
        Memory& mem;
        ThreadStack stack;
        bool active = true;  // cleared when a parked GuestThread takes the stack over
        ~ThreadStackMapping() { if (active) mem.unmap(stack.base, stack.size); }
    };
    uint32_t thread_stack_size(uint32_t requested) const {
        const uint32_t fallback = default_thread_stack_size ? default_thread_stack_size : kThreadStackDefault;
        const uint32_t want = requested == 0 ? fallback : requested;
        const uint32_t clamped = std::min(std::max(want, kThreadStackMin), kThreadStackMax);
        return (clamped + Memory::PAGE - 1) & ~(Memory::PAGE - 1);  // clamped first, so the rounding cannot wrap
    }
    ThreadStack map_thread_stack(Cpu& c, uint32_t requested) {
        const uint32_t size = thread_stack_size(requested);
        uint32_t base = kThreadStackRegionBase;
        while (!c.mem.free_range(base - Memory::PAGE, size + Memory::PAGE)) {  // the guard page must be free too
            base += kThreadStackStep;
            if (uint64_t(base) + size > kThreadStackRegionEnd) throw std::runtime_error("no address space for a worker stack");
        }
        c.mem.map(base, size, PROT_R | PROT_W);
        return ThreadStack{base, size};
    }
    ThreadTeb map_thread_teb(Cpu& c, uint32_t tid, uint32_t stack_base, uint32_t stack_top) {
        size_t count = tls_images.size();
        uint64_t tls_bytes = 0;
        if (count) {
            tls_bytes = uint64_t(count * sizeof(uint32_t)) + 15;
            for (Image* image : tls_images) {
                if (!image) continue;
                uint32_t raw = image->tls.end - image->tls.start;
                tls_bytes += ((uint64_t(raw) + image->tls.zero_fill + 15) & ~uint64_t(15));
            }
        } else if (exe_tls.present) {
            count = 1;
            tls_bytes = sizeof(uint32_t) + 15 + (exe_tls.end - exe_tls.start) + exe_tls.zero_fill;
        }
        if (tls_bytes > 16u * 1024u * 1024u) throw std::runtime_error("PE32 TLS thread storage exceeds 16 MiB");
        uint32_t tls_pages = uint32_t((tls_bytes + Memory::PAGE - 1) / Memory::PAGE);
        uint32_t size = Memory::PAGE + tls_pages * Memory::PAGE;
        uint32_t base = kThreadRegionBase;
        while (!c.mem.free_range(base, size)) {
            base += 0x10000u;
            if (base >= 0x7FF00000u) throw std::runtime_error("no address space for a thread TEB");
        }
        c.mem.map(base, size, PROT_R | PROT_W);
        uint32_t main = cur_teb;
        c.mem.w32(base + 0x00, 0xFFFFFFFFu);                    // ExceptionList: empty chain
        c.mem.w32(base + 0x04, stack_top);                      // StackBase: this worker's stack
        c.mem.w32(base + 0x08, stack_base);                     // StackLimit
        c.mem.w32(base + 0x18, base);                           // Self
        c.mem.w32(base + 0x20, c.mem.r32(main + 0x20));         // ClientId.UniqueProcess
        c.mem.w32(base + 0x24, tid);                            // ClientId.UniqueThread
        c.mem.w32(base + 0x30, c.mem.r32(main + 0x30));         // ProcessEnvironmentBlock
        // LastError (0x34) and TlsSlots (0xE10..) start zeroed: this thread's own.
        if (count) {
            uint32_t slots = base + Memory::PAGE;
            // Each block starts 16-byte aligned, as the Windows loader's heap blocks are.
            uint32_t block = (slots + uint32_t(count * sizeof(uint32_t)) + 15u) & ~15u;
            c.mem.w32(base + 0x2C, slots);
            if (!tls_images.empty()) {
                for (size_t i = 0; i < tls_images.size(); ++i) {
                    if (!tls_images[i]) continue; // unloaded DLL: its slot stays NULL
                    Image& image = *tls_images[i];
                    uint32_t raw = image.tls.end - image.tls.start;
                    uint64_t total = uint64_t(raw) + image.tls.zero_fill;
                    c.mem.w32(slots + uint32_t(i * sizeof(uint32_t)), block);
                    for (uint32_t n = 0; n < raw; ++n) c.mem.w8(block + n, c.mem.r8(image.tls.start + n));
                    for (uint32_t n = raw; n < total; ++n) c.mem.w8(block + n, 0);
                    block += uint32_t((total + 15) & ~uint64_t(15));
                }
            } else {
                uint32_t raw = exe_tls.end - exe_tls.start;
                c.mem.w32(slots, block);
                for (uint32_t n = 0; n < raw; ++n) c.mem.w8(block + n, c.mem.r8(exe_tls.start + n));
                for (uint32_t n = raw; n < raw + exe_tls.zero_fill; ++n) c.mem.w8(block + n, 0);
            }
        }
        return ThreadTeb{base, size};
    }
    // TLS callbacks for one image, called as (image base, reason, NULL) like
    // the loader does. Process attach uses this before that image's DllMain.
    void tls_callbacks_call_image(Cpu& c, Image& image, uint32_t reason) {
        for (uint32_t p = image.tls.callbacks; p; p += 4) {
            uint32_t fn = c.mem.r32(p);
            if (!fn) break;
            c.call(fn, {image.base, reason, 0});
        }
    }
    // TLS callbacks for `reason` (DLL_THREAD_ATTACH 2 / DLL_THREAD_DETACH 3),
    // called as (image base, reason, NULL) like the loader does.
    void tls_callbacks_call(Cpu& c, uint32_t reason) {
        if (tls_images.empty()) {
            if (!exe_tls.present) return;
            Image image{}; image.base = image_base; image.tls = exe_tls;
            tls_callbacks_call_image(c, image, reason);
            return;
        }
        if (reason == 3) {
            for (auto it = tls_images.rbegin(); it != tls_images.rend(); ++it) if (*it) tls_callbacks_call_image(c, **it, reason);
        } else {
            for (Image* image : tls_images) if (image) tls_callbacks_call_image(c, *image, reason);
        }
    }
    // The worker's context lives exactly as long as this object: the worker's TEB
    // is the current thread, its in-body flag holds and its instruction budget
    // applies. The destructor restores the main thread's state, so every exit
    // path (normal return, ExitThread unwind, host exception) restores it once and
    // no worker TEB is ever left active.
    // The host-tracked SEH dispatches (Cpu::seh_frames) and host call() entries (Cpu::call_entry_esps) are per thread
    // as well: the worker starts with empty ones, so a dispatch or a longjmp floor in the thread that ran it is never
    // mistaken for the worker's own, and a resumed worker sees the same shape it parked with.
    struct ThreadScope {
        Guest& g; Cpu& c;
        uint32_t main_teb, main_fs, main_stack_teb_limit; uint64_t main_limit; bool main_in_body; uint32_t main_idle_waits;
        uint32_t main_sleep_polls; uint64_t main_last_sleep_insn; uint32_t main_slept_ms;
        uint32_t main_worker_handle; std::vector<Apc> main_apcs;
        uint32_t main_stack_reserve_base, main_stack_limit, main_stack_guard, main_stack_top;
        unsigned main_body_depth; std::optional<uint32_t> main_resume_slice; std::optional<ResumeToken> main_resume_token;
        std::vector<Cpu::ActiveSeh> main_seh_frames; std::vector<uint32_t> main_call_entry_esps;
        ThreadScope(Guest& gg, Cpu& cc, uint32_t teb, ThreadStack stk, uint64_t budget, uint32_t handle = 0)
            : g(gg), c(cc), main_teb(gg.cur_teb), main_fs(cc.fs_base), main_stack_teb_limit(cc.mem.stack_teb_limit), main_limit(cc.limit), main_in_body(gg.in_thread_body), main_idle_waits(gg.worker_idle_waits),
              main_sleep_polls(gg.worker_sleep_polls), main_last_sleep_insn(gg.worker_last_sleep_insn),
              main_slept_ms(gg.worker_slept_ms),
              main_worker_handle(gg.current_worker_handle), main_apcs(std::move(gg.apcs)),
              main_stack_reserve_base(cc.mem.stack_reserve_base), main_stack_limit(cc.mem.stack_limit),
              main_stack_guard(cc.mem.stack_guard), main_stack_top(cc.mem.stack_top),
              main_body_depth(gg.worker_body_depth), main_resume_slice(gg.resume_slice_once),
              main_resume_token(std::exchange(gg.resume_token, std::nullopt)),
              main_seh_frames(std::move(cc.seh_frames)), main_call_entry_esps(std::move(cc.call_entry_esps)) {
            c.seh_frames.clear(); c.call_entry_esps.clear();
            g.worker_body_depth = kNoWorkerBody; g.resume_slice_once.reset();
            g.apcs.clear(); g.current_worker_handle = handle;
            g.cur_teb = teb; c.fs_base = teb; c.mem.stack_teb_limit = teb + 0x08; g.in_thread_body = true; g.worker_idle_waits = 0;
            // The worker's stack descriptors replace the main thread's: VirtualQuery reports its own MEM_PRIVATE
            // region, and stack_guard stays 0 so a worker can never grow (or trip) the main thread's guard page.
            c.mem.stack_reserve_base = stk.base; c.mem.stack_limit = stk.base; c.mem.stack_guard = 0; c.mem.stack_top = stk.top();
            g.worker_sleep_polls = 0; g.worker_last_sleep_insn = 0; g.worker_slept_ms = 0;
            // Each body gets `budget` instructions per run. The interpreter is
            // single-threaded, so a body that never returns (a worker that waits on
            // the main thread) must fail the run by name instead of hanging the host.
            if (c.executed + budget < c.limit) c.limit = c.executed + budget;
        }
        ~ThreadScope() {
            g.cur_teb = main_teb; c.fs_base = main_fs; c.mem.stack_teb_limit = main_stack_teb_limit; c.limit = main_limit;
            c.mem.stack_reserve_base = main_stack_reserve_base; c.mem.stack_limit = main_stack_limit;
            c.mem.stack_guard = main_stack_guard; c.mem.stack_top = main_stack_top;
            if (main_teb && main_stack_limit) c.mem.w32(main_teb + 0x08, main_stack_limit);
            g.in_thread_body = main_in_body; g.worker_idle_waits = main_idle_waits; g.worker_sleep_polls = main_sleep_polls; g.worker_last_sleep_insn = main_last_sleep_insn; g.worker_slept_ms = main_slept_ms; g.current_worker_handle = main_worker_handle; g.apcs = std::move(main_apcs);
            g.worker_body_depth = main_body_depth; g.resume_slice_once = main_resume_slice; g.resume_token = main_resume_token;
            c.seh_frames = std::move(main_seh_frames); c.call_entry_esps = std::move(main_call_entry_esps); }
    };
    // Thread-library notifications exclude the executable, which has no DllMain
    // entry in dll_order. DisableThreadLibraryCalls suppresses only DllMain
    // thread notifications; static TLS callbacks still run.
    void dll_thread_mains(Cpu& c, uint32_t reason) {
        const std::vector<std::string> order = dll_order;
        if (reason == 3) {
            for (auto it = order.rbegin(); it != order.rend(); ++it) {
                auto dll = dlls.find(*it);
                auto entry = dll_entries.find(*it);
                if (dll == dlls.end() || dll->second.disable_thread_library_calls || entry == dll_entries.end()) continue;
                c.call(entry->second, {dll->second.image.base, reason, 0});
            }
        } else {
            for (const auto& name : order) {
                auto dll = dlls.find(name);
                auto entry = dll_entries.find(name);
                if (dll == dlls.end() || dll->second.disable_thread_library_calls || entry == dll_entries.end()) continue;
                c.call(entry->second, {dll->second.image.base, reason, 0});
            }
        }
    }
    // A worker body runs inside the wait of the thread that created it, and nothing
    // below the body's frames can signal an object while that creator waits. So an
    // INFINITE wait the body cannot satisfy would spin or hang the process. Such a
    // body is parked instead: run_pending_threads unwinds it (as ExitThread does) and
    // the creator's wait re-checks its own object. Outside a body this returns and
    // the caller keeps its own wait.
    void park_unsatisfiable_worker(const char* what, bool repeated_timeout = false) {
        if (!in_thread_body) return;
        if (!std::strcmp(what, "SuspendThread")) {
            emit(2, "x86: worker suspended itself in single-threaded cooperative mode; parked so main thread can continue\n");
            throw ThreadPark{};
        }
        emit(2, std::string("x86: worker thread parked in ") + what +
                (repeated_timeout ? ": repeated timed waits cannot be satisfied while its creator waits; the thread body is abandoned\n"
                                  : ": an INFINITE wait cannot be satisfied while its creator waits; the thread body is abandoned\n"));
        throw ThreadPark{};
    }
    // ---- Resumable cooperative workers ----
    // A worker body that blocks in an INFINITE WaitForSingleObject(Ex) or WaitForMultipleObjects(Ex) on events,
    // semaphores, mutexes or thread handles is parked with its context kept instead of abandoned: its stack and TEB
    // stay mapped, and the CPU state at the blocking stub (eip at the stub, ESP at its return address) is saved in a
    // GuestThread. The same holds for SleepConditionVariableSRW/CS, GetQueuedCompletionStatus on an empty port and a
    // self-SuspendThread, and for a finite wait or Sleep poll loop that reached its idle threshold, which parks with its
    // absolute deadline (see WaitDescriptor).
    // At each yield point of another thread (run_pending_threads: the creator's waits, Sleep, the message
    // waits) a parked worker whose wait can now complete (or whose deadline passed) is resumed by re-executing that stub
    // (Cpu::resume_call): the stub re-reads its arguments from the worker's stack and either completes, so the body
    // continues, or parks again. A wait the host completes for it (a condition variable wake, a timeout, ResumeThread)
    // hands the stub a one-shot ResumeToken instead, so the re-executed stub only reports the outcome.
    // No host coroutine is involved: the resumed body runs nested on the host stack of the thread that yielded.
    // While parked the thread is alive: GetExitCodeThread answers STILL_ACTIVE, its handle is unsignaled, and neither
    // DLL_THREAD_DETACH nor mutex abandonment has happened. A park that is not resumable (see resumable_park_allowed)
    // falls back to park_unsatisfiable_worker, which abandons the body as before.
    struct CpuContext {
        uint32_t reg[8] = {}, eip = 0, eflags = 2, mxcsr = 0x1f80, gs_base = 0;
        uint16_t seg_reg[6] = {};
        Fpu fpu; Sse xmm;
        void save(const Cpu& c) {
            std::memcpy(reg, c.reg, sizeof reg); eip = c.eip; eflags = c.eflags; mxcsr = c.mxcsr; gs_base = c.gs_base;
            std::memcpy(seg_reg, c.seg_reg, sizeof seg_reg); fpu = c.fpu; xmm = c.xmm;
        }
        void load(Cpu& c) const {
            std::memcpy(c.reg, reg, sizeof reg); c.eip = eip; c.eflags = eflags; c.mxcsr = mxcsr; c.gs_base = gs_base;
            std::memcpy(c.seg_reg, seg_reg, sizeof seg_reg); c.fpu = fpu; c.xmm = xmm;
        }
    };
    // The wait a parked worker is blocked on is a WaitDescriptor (declared with condition_queues).
    struct GuestThread {
        uint32_t handle = 0, tid = 0;
        CpuContext cpu; uint32_t fs_base = 0;  // the state at the blocking stub; fs_base is the thread's own TEB
        ThreadTeb teb{}; ThreadStack stack{};  // owned: unmapped when the thread finishes or is abandoned or terminated
        std::vector<Apc> apcs;
        uint32_t worker_idle_waits = 0, worker_sleep_polls = 0, worker_slept_ms = 0; uint64_t worker_last_sleep_insn = 0;
        uint32_t body_depth = 0;      // Cpu::depth below the body's own call() frame when it last parked
        uint32_t call_entry_esp = 0;  // that call()'s entry ESP: the bottom frame returns to the sentinel there
        WaitDescriptor wait;
        uint32_t resumes = 0, fruitless_resumes = 0; uint64_t last_resume_insns = 0;
        bool dormant = false, active_on_host_stack = false;
        Clock::time_point last_probe{};
    };
    static constexpr size_t kMaxParkedThreads = 32;
    // A worker resumed this many times in a row without running past its stub sleeps (dormant) until a signaling call
    // (SetEvent, ReleaseSemaphore, ReleaseMutex, CloseHandle, a thread ending) or a main-thread wait slice probes it.
    static constexpr uint32_t kMaxFruitlessResumes = 4;
    static constexpr unsigned kMaxSchedulerDepth = 4;  // nested resume passes (a resumed worker yielding again)
    static constexpr unsigned kNoWorkerBody = ~0u;
    std::vector<std::unique_ptr<GuestThread>> parked_workers;  // FIFO
    std::set<uint32_t> running_workers;  // handles of worker bodies on the host stack (first run or resumed)
    std::set<uint32_t> park_reported;    // parked workers whose park was reported once
    // Cpu::depth below the running body's call() frame; kNoWorkerBody outside it (attach/detach notifications).
    unsigned worker_body_depth = kNoWorkerBody, scheduler_depth = 0;
    std::optional<WaitDescriptor> pending_park;     // set by park_blocked_worker for the ThreadPark it throws
    std::optional<uint32_t> resume_slice_once;      // the first native slice of a probe resume (0: poll only)
    uint64_t nested_worker_insns = 0;               // instructions nested worker runs used inside the running one
    // Instructions the running worker executed itself, not counting worker runs nested inside it.
    struct OwnInsns {
        Guest& g; Cpu& c; uint64_t start, outer;
        OwnInsns(Guest& gg, Cpu& cc) : g(gg), c(cc), start(cc.executed), outer(std::exchange(gg.nested_worker_insns, 0)) {}
        uint64_t own() const { return c.executed - start - std::min(c.executed - start, g.nested_worker_insns); }
        ~OwnInsns() { g.nested_worker_insns = outer + (c.executed - start); }
    };
    struct RunningWorker {
        std::set<uint32_t>& running; uint32_t handle;
        RunningWorker(std::set<uint32_t>& r, uint32_t h) : running(r), handle(h) { running.insert(h); }
        ~RunningWorker() { running.erase(handle); }
    };
    std::vector<std::unique_ptr<GuestThread>>::iterator find_parked(uint32_t h) {
        return std::find_if(parked_workers.begin(), parked_workers.end(), [h](const auto& w) { return w->handle == h; });
    }
    // A thread handle is signaled once its thread ended: returned, ExitThread, TerminateThread or abandoned. A pending
    // body, a parked worker and a body on the host stack are alive.
    bool thread_alive(uint32_t h) const {
        if (thread_exit_codes.count(h)) return false;
        if (running_workers.count(h)) return true;
        for (const auto& w : parked_workers) if (w->handle == h) return true;
        for (const auto& t : pending_threads) if (std::get<0>(t) == h) return true;
        return false;
    }
    bool is_thread_handle(uint32_t h) const { return thread_ids.count(h) || thread_exit_codes.count(h); }
    // Every parked worker may try again: an object changed state or a thread ended.
    void wake_parked_waiters() { for (auto& w : parked_workers) { w->dormant = false; w->fruitless_resumes = 0; } }
    // Whether the running worker's blocking wait can park with its context kept. The body must be blocked directly in
    // the wait stub: no host->guest callback (WndProc, APC, DllMain, an SEH handler) between its call() frame and the
    // stub, whose C++ frames could not be resumed. Re-executing the stub must be safe, so only the plain wait entry
    // points qualify (each takes the resume token made for it, see ResumeToken), and the fixed sentinel the body's bottom
    // frame returns to must exist.
    bool resumable_park_allowed(const Cpu& c) const {
        if (!in_thread_body || !current_worker_handle || worker_body_depth == kNoWorkerBody) return false;
        if (c.depth != worker_body_depth + 1 || !c.thunks.capacity || parked_workers.size() >= kMaxParkedThreads) return false;
        for (const auto& f : c.seh_frames) if (f.depth > worker_body_depth) return false;
        const Thunk* t = c.thunks.at(c.eip);
        if (!t) return false;
        static const char* const allowed[] = {"waitforsingleobject", "waitforsingleobjectex", "waitformultipleobjects", "waitformultipleobjectsex",
                                              "sleep", "sleepex", "sleepconditionvariablesrw", "sleepconditionvariablecs",
                                              "getqueuedcompletionstatus", "suspendthread"};
        std::string name = t->name;
        for (char& ch : name) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        return std::any_of(std::begin(allowed), std::end(allowed), [&](const char* a) { return name == a; });
    }
    // Whether every waited handle is a thread or a live sync object; notes a native-backed event in `has_native`.
    bool handles_parkable(const std::vector<uint32_t>& handles, bool& has_native) const {
        has_native = false;
        for (uint32_t h : handles) {
            if (is_thread_handle(h)) continue;
            auto it = sync_handles.find(h);
            auto o = it == sync_handles.end() ? sync_objects.end() : sync_objects.find(it->second);
            if (o == sync_objects.end()) return false;
            if (o->second.kind == SyncKind::Event && o->second.native_event && native_event_backend_active()) has_native = true;
        }
        return true;
    }
    static constexpr const char* kInfiniteParkNote =
        "an INFINITE wait cannot be satisfied while its creator waits; the thread keeps its stack and resumes once the wait can complete";
    // Parks the running worker on `d` with its context kept (the caller checked resumable_park_allowed); the park is
    // reported once per worker.
    [[noreturn]] void park_resumable(const char* what, WaitDescriptor d, const char* note) {
        d.worker = current_worker_handle;
        pending_park = std::move(d);
        if (park_reported.insert(current_worker_handle).second)
            emit(2, std::string("x86: worker thread parked in ") + what + ": " + note + "\n");
        throw ThreadPark{};
    }
    // An INFINITE wait of a worker body that cannot complete now: parks the body resumably when allowed (see above),
    // otherwise abandons it (park_unsatisfiable_worker). Outside a body this returns and the caller keeps its own wait.
    void park_blocked_worker(const Cpu& c, const char* what, std::vector<uint32_t> handles, bool wait_all) {
        if (!in_thread_body) return;
        WaitDescriptor d = handle_wait(std::move(handles), wait_all);
        if (d.handles.empty() || !handles_parkable(d.handles, d.has_native) || !resumable_park_allowed(c)) park_unsatisfiable_worker(what);
        park_resumable(what, std::move(d), kInfiniteParkNote);
    }
    // A worker's finite wait that reached its idle threshold (wait_timed_out, the Sleep poll limit, a condition variable
    // or completion port wait): parks it resumably on `d` until the wait can complete or `timeout` ms pass. Returns when
    // that is not allowed; the caller then abandons the body as before.
    void park_timed_worker(const Cpu& c, const char* what, WaitDescriptor d, uint32_t timeout) {
        if (!in_thread_body || !resumable_park_allowed(c)) return;
        if (d.kind == WaitKind::Handles && !handles_parkable(d.handles, d.has_native)) return;
        if (timeout != 0xffffffffu) d.deadline = Clock::now() + std::chrono::milliseconds(timeout);
        park_resumable(what, std::move(d),
                       "repeated timed waits cannot be satisfied while its creator waits; the thread keeps its stack and resumes once the wait can complete or its timeout elapses");
    }
    // A worker that suspends itself parks resumably when allowed, until ResumeThread clears its parked_threads marker.
    void park_suspended_worker(const Cpu& c) {
        if (!in_thread_body || !current_worker_handle || !resumable_park_allowed(c)) return;
        emit(2, "x86: worker suspended itself in single-threaded cooperative mode; parked with its stack kept until ResumeThread\n");
        WaitDescriptor d; d.kind = WaitKind::Suspend; d.worker = current_worker_handle;
        pending_park = std::move(d);
        throw ThreadPark{};
    }
    enum class WaitReadiness { NotReady, Ready, Probe };
    // Non-consuming readiness of one waited handle for the thread `tid`. A closed handle is ready: the re-executed
    // wait fails with ERROR_INVALID_HANDLE. A native-backed event cannot be peeked without consuming an auto-reset
    // event, so it is only probed (the re-executed stub polls it).
    WaitReadiness handle_readiness(uint32_t h, uint32_t tid) const {
        if (is_thread_handle(h)) return thread_alive(h) ? WaitReadiness::NotReady : WaitReadiness::Ready;
        if (h == 0xFFFFFFFFu || process_handles.count(h)) return WaitReadiness::NotReady;
        auto it = sync_handles.find(h);
        auto o = it == sync_handles.end() ? sync_objects.end() : sync_objects.find(it->second);
        if (o == sync_objects.end()) return WaitReadiness::Ready;
        const SyncObject& s = o->second;
        switch (s.kind) {
            case SyncKind::Event:
                if (s.signaled) return WaitReadiness::Ready;
                return s.native_event && native_event_backend_active() ? WaitReadiness::Probe : WaitReadiness::NotReady;
            case SyncKind::Semaphore: return s.count ? WaitReadiness::Ready : WaitReadiness::NotReady;
            case SyncKind::Mutex: return !s.owner || s.owner == tid ? WaitReadiness::Ready : WaitReadiness::NotReady;
        }
        return WaitReadiness::NotReady;
    }
    bool handle_closed(uint32_t h) const {
        if (is_thread_handle(h) || h == 0xFFFFFFFFu || process_handles.count(h)) return false;
        auto it = sync_handles.find(h);
        return it == sync_handles.end() || !sync_objects.count(it->second);
    }
    // Whether a condition variable waiter could take its SRW lock back now (the CS variant has no lock to take).
    bool condvar_lock_free(const WaitDescriptor& d) const {
        if (d.kind != WaitKind::Condvar || !d.lock) return true;
        auto it = srw_locks.find(d.lock);
        return it == srw_locks.end() || (!it->second.writer && (d.shared || it->second.readers.empty()));
    }
    // Whether the parked wait's object side can complete, ignoring its deadline. Handles, any-mode: ready when one handle
    // is. Wait-all: ready when all are (or one was closed); a probe when every guest-only object is ready and only native
    // events remain. A condition variable: a wake is recorded and its lock is free. A completion port: a packet is queued
    // or the port was closed. A self-suspended worker: ResumeThread cleared its marker. Sleep has only its deadline.
    WaitReadiness object_readiness(const GuestThread& w) const {
        switch (w.wait.kind) {
            case WaitKind::Sleep: return WaitReadiness::NotReady;
            case WaitKind::Suspend: return parked_threads.count(w.handle) ? WaitReadiness::NotReady : WaitReadiness::Ready;
            case WaitKind::Iocp: {
                auto it = iocp_ports.find(w.wait.key);
                return it == iocp_ports.end() || !it->second.queue.empty() ? WaitReadiness::Ready : WaitReadiness::NotReady;
            }
            case WaitKind::Condvar: {
                return w.wait.woken && condvar_lock_free(w.wait) ? WaitReadiness::Ready : WaitReadiness::NotReady;
            }
            case WaitKind::Handles: break;
        }
        if (w.wait.handles.empty()) return WaitReadiness::NotReady;
        bool probe = false, all = true;
        for (uint32_t h : w.wait.handles) {
            if (handle_closed(h)) return WaitReadiness::Ready;
            const WaitReadiness r = handle_readiness(h, w.tid);
            if (r == WaitReadiness::Ready && !w.wait.wait_all) return WaitReadiness::Ready;
            if (r == WaitReadiness::Probe) probe = true;
            if (r == WaitReadiness::NotReady) all = false;
        }
        if (w.wait.wait_all) {
            if (!all) return WaitReadiness::NotReady;
            return probe ? WaitReadiness::Probe : WaitReadiness::Ready;
        }
        return probe ? WaitReadiness::Probe : WaitReadiness::NotReady;
    }
    // A finite parked wait whose deadline passed times out; a condition variable waiter still needs its lock back first.
    bool parked_timed_out(const GuestThread& w, Clock::time_point now) const {
        return w.wait.deadline && now >= *w.wait.deadline && condvar_lock_free(w.wait);
    }
    WaitReadiness parked_readiness(const GuestThread& w) const {
        const WaitReadiness r = object_readiness(w);
        return r != WaitReadiness::Ready && parked_timed_out(w, Clock::now()) ? WaitReadiness::Ready : r;
    }
    // Some parked finite wait times out by `by`: the main thread's INFINITE wait keeps pumping for it (main_pump_wait).
    bool timed_waiter_due_by(Clock::time_point by) const {
        return std::any_of(parked_workers.begin(), parked_workers.end(),
                           [by](const auto& w) { return w->wait.deadline && *w->wait.deadline <= by; });
    }
    // A parked condition variable waiter stays counted in its queue's waiters, so a wake reaches it (queue_wake); it leaves
    // the queue when it is resumed, abandoned or terminated. An emptied queue is dropped.
    void acquire_parked_wait(const WaitDescriptor& d) { if (d.kind == WaitKind::Condvar) ++condition_queues[d.key].waiters; }
    void release_parked_wait(const WaitDescriptor& d) {
        if (d.kind != WaitKind::Condvar) return;
        auto q = condition_queues.find(d.key);
        if (q == condition_queues.end()) return;
        if (q->second.waiters) --q->second.waiters;
        q->second.wakes = std::min(q->second.wakes, q->second.waiters - std::min(q->second.waiters, parked_condvar_waiters(d.key)));
        if (!q->second.waiters && !q->second.wakes) condition_queues.erase(q);
    }
    uint32_t parked_condvar_waiters(uint32_t key) const {
        return uint32_t(std::count_if(parked_workers.begin(), parked_workers.end(),
                                      [key](const auto& w) { return w->wait.kind == WaitKind::Condvar && w->wait.key == key; }));
    }
    // Readies a parked worker for its resume: the resume token its re-executed stub takes, if any. A condition variable
    // waiter leaves its queue (its wake, if any, was its own `woken`) and gets its SRW lock back, exclusive or shared, as its stub
    // would have taken it, so the re-executed stub sees the lock held as on entry and returns at once.
    std::optional<ResumeToken> prepare_resume(GuestThread& w, bool timed_out) {
        const WaitDescriptor& d = w.wait;
        ResumeToken t; t.kind = d.kind; t.timed_out = timed_out; t.esp = w.cpu.reg[ESP];
        switch (d.kind) {
            case WaitKind::Handles: return timed_out ? std::optional<ResumeToken>(t) : std::nullopt;
            case WaitKind::Sleep: t.timed_out = true; return t;
            case WaitKind::Suspend: return t;
            case WaitKind::Iocp:
                if (!iocp_ports.count(d.key)) { t.timed_out = false; t.abandoned = true; return t; }
                return timed_out ? std::optional<ResumeToken>(t) : std::nullopt;
            case WaitKind::Condvar:
                release_parked_wait(d);
                if (d.lock) {
                    SrwObject& lock = srw_locks[d.lock];
                    if (d.shared) ++lock.readers[w.tid]; else lock.writer = w.tid;
                    mem.w32(d.lock, 1);
                }
                return t;
        }
        return std::nullopt;
    }
    bool native_waiters_parked() const {
        return std::any_of(parked_workers.begin(), parked_workers.end(),
                           [this](const auto& w) { return parked_readiness(*w) == WaitReadiness::Probe; });
    }
    // The first native slice a worker's re-executed wait gets: 0 for a probe resume (a poll), otherwise the normal
    // Host::WORKER_PARK_SLICE_MS for host producers.
    uint32_t worker_slice_ms() {
        if (!resume_slice_once) return Host::WORKER_PARK_SLICE_MS;
        const uint32_t ms = *resume_slice_once; resume_slice_once.reset(); return ms;
    }
    // A thread whose body ended (returned, ExitThread, abandoned): every parked waiter may re-check, and it counts as
    // cooperative progress for the main thread's capped waits.
    void worker_ended(uint32_t handle, uint32_t tid) {
        abandon_mutexes(tid); park_reported.erase(handle); wake_parked_waiters(); ++coop_work_serial;
    }
    // Runs one parked worker from its blocking stub until it parks again, finishes, or is abandoned (a park that is no
    // longer resumable). The resumed body runs nested on this host stack with its own TEB, stack, APC queue and
    // counters; the yielding thread's full CPU state (registers, flags, x87, SSE, MXCSR) comes back afterwards.
    // Returns true when the worker made progress: it ran past its stub, or ended. `token` (prepare_resume) is how the
    // re-executed stub completes without waiting again. A resume after a timed-out wait that parks again counts as no
    // cooperative progress, so a daemon loop of timed waits cannot keep the main thread's capped waits alive forever.
    bool resume_worker(Cpu& c, std::unique_ptr<GuestThread> owned, std::optional<uint32_t> first_slice,
                       std::optional<ResumeToken> token = std::nullopt) {
        GuestThread& w = *owned;
        const bool timed_resume = token && token->timed_out;
        const std::optional<Clock::time_point> prev_deadline = w.wait.deadline;
        struct Nest { unsigned& d; explicit Nest(unsigned& x) : d(x) { ++d; } ~Nest() { --d; } } nest{scheduler_depth};
        ThreadStackMapping stack_mapping{c.mem, w.stack};
        ThreadTebMapping teb_mapping{c.mem, w.teb};
        RunningWorker running{running_workers, w.handle};
        bool finished = false, reparked = false;
        uint32_t code = 0;
        uint64_t own = 0;
        w.active_on_host_stack = true; ++w.resumes; w.last_resume_insns = c.executed;
        {
            ThreadScope scope(*this, c, w.teb.base, w.stack, kThreadBudget, w.handle);
            CpuContext caller; caller.save(c);
            apcs = std::move(w.apcs);
            worker_idle_waits = w.worker_idle_waits; worker_sleep_polls = w.worker_sleep_polls;
            worker_last_sleep_insn = w.worker_last_sleep_insn; worker_slept_ms = w.worker_slept_ms;
            w.cpu.load(c); c.fs_base = w.fs_base;
            pending_park.reset(); resume_slice_once = first_slice; resume_token = token;
            OwnInsns share(*this, c);
            try {
                worker_body_depth = c.depth;
                code = c.resume_call(w.call_entry_esp);
                finished = true;
            }
            catch (const ThreadExit&) { code = thread_exit_code; finished = true; }
            catch (const ThreadPark&) {
                if (pending_park && pending_park->worker == w.handle) {
                    w.cpu.save(c); w.fs_base = c.fs_base; w.body_depth = worker_body_depth;
                    w.wait = std::move(*pending_park);
                    w.apcs = std::move(apcs);
                    w.worker_idle_waits = worker_idle_waits; w.worker_sleep_polls = worker_sleep_polls;
                    w.worker_last_sleep_insn = worker_last_sleep_insn; w.worker_slept_ms = worker_slept_ms;
                    reparked = true;
                }
            }
            catch (...) {
                pending_park.reset(); w.active_on_host_stack = false;
                caller.load(c);
                if (scope.main_limit > c.limit && c.executed > c.limit) {
                    emit(2, "x86: thread body did not return within its instruction budget\n");
                    throw Fault(FaultKind::InstructionLimit, w.cpu.eip, w.cpu.eip, "thread body exceeded its instruction budget");
                }
                throw;
            }
            pending_park.reset(); resume_token.reset();
            own = share.own();
            worker_body_depth = kNoWorkerBody;
            if (!reparked) {
                // A body that ends in a park that cannot resume was abandoned (park_unsatisfiable_worker reported it):
                // it keeps no exit code, as on its first run.
                if (finished) thread_exit_codes[w.handle] = code;
                // DLL_THREAD_DETACH on the thread's own stack and TEB, before their memory goes.
                c.reg[ESP] = w.call_entry_esp;
                try { dll_thread_mains(c, 3); tls_callbacks_call(c, 3); }
                catch (const ThreadExit&) {}
                catch (const ThreadPark&) {}
            }
            caller.load(c);
        }
        w.active_on_host_stack = false;
        if (reparked) {
            stack_mapping.active = false; teb_mapping.active = false;
            const bool progressed = own > 1;  // more than the re-executed stub itself
            // The same stub parked again (a probe, or a wake another thread took first): its timeout still runs from the
            // first park, so repeated re-executions cannot postpone it.
            if (!progressed && prev_deadline && w.wait.deadline) w.wait.deadline = std::min(*prev_deadline, *w.wait.deadline);
            acquire_parked_wait(w.wait);
            if (progressed) { w.fruitless_resumes = 0; if (!timed_resume) ++coop_work_serial; }
            else if (++w.fruitless_resumes >= kMaxFruitlessResumes) w.dormant = true;
            parked_workers.push_back(std::move(owned));
            return progressed && !timed_resume;
        }
        worker_ended(w.handle, w.tid);
        return true;
    }
    // One scheduler pass: each parked worker whose wait can complete now is resumed once, in FIFO order, so two
    // workers handing off to each other cannot starve the thread that yielded. A worker blocked on a native event is
    // probed (a 0 ms poll of the re-executed stub) at most once per kMainWaitSliceMs; a dormant one only when
    // `probe_native` (a main-thread wait slice) asks. Returns true when a resumed worker made progress.
    bool resume_parked(Cpu& c, bool probe_native = false) {
        if (c.exited || parked_workers.empty() || scheduler_depth >= kMaxSchedulerDepth) return false;
        std::vector<uint32_t> order;
        for (const auto& w : parked_workers) order.push_back(w->handle);
        bool progressed = false;
        for (uint32_t h : order) {
            if (c.exited) break;
            auto it = find_parked(h);
            if (it == parked_workers.end() || (*it)->active_on_host_stack) continue;
            GuestThread& w = **it;
            const auto now = Clock::now();
            WaitReadiness r = object_readiness(w);
            // A wait that can complete resumes normally; otherwise one whose deadline passed resumes timed out, even dormant.
            const bool timed_out = r != WaitReadiness::Ready && parked_timed_out(w, now);
            if (timed_out) r = WaitReadiness::Ready;
            if (r == WaitReadiness::NotReady) continue;
            if (r == WaitReadiness::Probe) {
                if (w.dormant && !probe_native) continue;
                if (now - w.last_probe < std::chrono::milliseconds(kMainWaitSliceMs)) continue;
                w.last_probe = now;
            } else if (w.dormant && !timed_out) continue;
            std::unique_ptr<GuestThread> owned = std::move(*it);
            parked_workers.erase(it);
            const std::optional<uint32_t> slice = r == WaitReadiness::Probe ? std::optional<uint32_t>(0u) : std::nullopt;
            std::optional<ResumeToken> token = prepare_resume(*owned, timed_out);
            progressed |= resume_worker(c, std::move(owned), slice, token);
        }
        return progressed;
    }
    // Ends a parked worker that can never resume (the main thread joins it and nothing can wake it): DLL_THREAD_DETACH
    // runs on its own TEB and stack, its mutexes are abandoned and its stack and TEB unmapped. It keeps no exit code,
    // so GetExitCodeThread reports STILL_ACTIVE (259), and its handle is signaled so the join completes.
    void abandon_parked_worker(Cpu& c, uint32_t h, const char* why) {
        auto it = find_parked(h);
        if (it == parked_workers.end()) return;
        std::unique_ptr<GuestThread> w = std::move(*it);
        parked_workers.erase(it);
        release_parked_wait(w->wait);
        {
            ThreadStackMapping stack_mapping{c.mem, w->stack};
            ThreadTebMapping teb_mapping{c.mem, w->teb};
            RunningWorker running{running_workers, w->handle};
            ThreadScope scope(*this, c, w->teb.base, w->stack, kThreadBudget, w->handle);
            CpuContext caller; caller.save(c);
            c.reg[ESP] = w->call_entry_esp;
            try { dll_thread_mains(c, 3); tls_callbacks_call(c, 3); }
            catch (const ThreadExit&) {}
            catch (const ThreadPark&) {}
            catch (...) { caller.load(c); throw; }
            caller.load(c);
        }
        emit(2, std::string("x86: parked worker thread abandoned: ") + why + "; the thread body is abandoned\n");
        worker_ended(w->handle, w->tid);
    }
    // TerminateThread on a parked worker: no notifications (as on Windows), its mutexes are abandoned and its stack and
    // TEB unmapped. The caller records the exit code. False when `h` is not parked.
    bool terminate_parked_worker(Cpu& c, uint32_t h) {
        auto it = find_parked(h);
        if (it == parked_workers.end()) return false;
        std::unique_ptr<GuestThread> w = std::move(*it);
        parked_workers.erase(it);
        release_parked_wait(w->wait);
        parked_threads.erase(h);  // a terminated thread is no longer suspended
        { ThreadStackMapping stack_mapping{c.mem, w->stack}; ThreadTebMapping teb_mapping{c.mem, w->teb}; }
        worker_ended(w->handle, w->tid);
        return true;
    }
    // The main thread's INFINITE wait when nothing it waits on is ready: pumps the scheduler while workers make
    // progress. When none does, parked native-event waiters still get probes (each at most once per kMainWaitSliceMs),
    // and parked finite waits that time out within the cap get resumed, for up to main_infinite_wait_cap_ms. Returns
    // ready(); false means nothing can make it true.
    bool main_pump_wait(Cpu& c, const std::function<bool()>& ready) {
        auto idle_since = Clock::now();
        for (;;) {
            if (ready()) return true;
            if (c.exited) return false;
            const uint64_t before = coop_work_serial;
            run_pending_threads(c, true);
            if (ready()) return true;
            const auto now = Clock::now();
            if (coop_work_serial != before) { idle_since = now; continue; }
            const auto cap_end = idle_since + std::chrono::milliseconds(main_infinite_wait_cap_ms);
            if (now >= cap_end || (!native_waiters_parked() && !timed_waiter_due_by(cap_end))) return false;
            c.wait_heartbeat(0xffffffffu);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    // Timed main-thread joins (a polling shutdown loop) on a parked worker that nothing wakes: once such joins on the
    // same thread saw no cooperative progress for main_infinite_wait_cap_ms, the worker is abandoned as an INFINITE
    // join would abandon it, so the loop ends. True when it was abandoned.
    struct JoinStall { uint32_t handle = 0; uint64_t serial = 0; Clock::time_point since{}; } join_stall;
    bool abandon_stalled_join(Cpu& c, uint32_t h) {
        if (find_parked(h) == parked_workers.end()) return false;
        const auto now = Clock::now();
        if (join_stall.handle != h || join_stall.serial != coop_work_serial) { join_stall = {h, coop_work_serial, now}; return false; }
        if (now - join_stall.since < std::chrono::milliseconds(main_infinite_wait_cap_ms)) return false;
        join_stall = {};
        abandon_parked_worker(c, h, "its creator's timed joins stalled with nothing able to wake it");
        return true;
    }
    // WaitForSingleObject(Ex) on a thread handle. A worker's INFINITE wait on a live thread parks resumably; when it
    // cannot (see resumable_park_allowed) the handle counts as signaled, as it did before parking was resumable. The
    // main thread's INFINITE join pumps the scheduler and, when the thread is parked where nothing can wake it,
    // abandons it so the join (a shutdown join, typically) completes. A finite wait times out honestly.
    uint32_t wait_thread_handle(Cpu& c, uint32_t h, uint32_t timeout, Clock::time_point deadline) {
        if (!thread_alive(h)) return 0;
        if (in_thread_body) {
            if (!resumable_park_allowed(c)) return 0;
            if (timeout == 0xffffffffu) park_blocked_worker(c, "WaitForSingleObject", {h}, false);
            return wait_timed_out(timeout, "WaitForSingleObject", &c, handle_wait({h}));
        }
        if (timeout == 0xffffffffu) {
            if (!main_pump_wait(c, [&] { return !thread_alive(h); }))
                abandon_parked_worker(c, h, "its creator joins it with an INFINITE wait nothing else can satisfy");
            return 0;
        }
        for (;;) {
            if (!thread_alive(h)) return 0;
            const uint32_t rem = remaining_timeout(deadline, timeout);
            if (!rem) return abandon_stalled_join(c, h) ? 0u : 258u;
            std::this_thread::sleep_for(std::chrono::milliseconds(std::min<uint32_t>(rem, kMainWaitSliceMs)));
            run_pending_threads(c, true);
        }
    }
    // Order per thread: TLS callbacks and DllMain DLL_THREAD_ATTACH, the body,
    // then reverse-order DllMain and TLS DLL_THREAD_DETACH on the same TEB. The
    // worker's stack, its TEB and all blocks in its mapping are unmapped after notifications.
    // A body that parks resumably (park_blocked_worker) keeps its stack and TEB and skips the detach notifications
    // until it ends. After the new bodies, one resume pass runs the parked workers whose waits can complete; bodies
    // those queue run in the next round. `probe_native` marks a main-thread wait slice (see resume_parked).
    void run_pending_threads(Cpu& c, bool probe_native = false) {
        if (!in_thread_body && !default_thread_stack_size && c.mem.stack_top > c.mem.stack_reserve_base)
            default_thread_stack_size = c.mem.stack_top - c.mem.stack_reserve_base;
        fire_due_pool(c); run_pool_work(c);
        for (;;) {
            while (!pending_threads.empty() && !c.exited) run_new_thread(c);
            resume_parked(c, probe_native);
            if (pending_threads.empty() || c.exited) break;
        }
        run_pool_work(c);
    }
    void run_new_thread(Cpu& c) {
            auto t = pending_threads.front(); pending_threads.erase(pending_threads.begin()); ++coop_work_serial;
            const uint32_t handle = std::get<0>(t);
            auto id = thread_ids.find(handle);
            const uint32_t tid = id != thread_ids.end() ? id->second : 0;
            auto requested = thread_stack_sizes.find(handle);
            const uint32_t requested_stack = requested != thread_stack_sizes.end() ? requested->second : 0u;
            if (requested != thread_stack_sizes.end()) thread_stack_sizes.erase(requested);
            ThreadStack stack = map_thread_stack(c, requested_stack);
            ThreadStackMapping stack_mapping{c.mem, stack};
            ThreadTeb th = map_thread_teb(c, tid, stack.base, stack.top());
            ThreadTebMapping mapping{c.mem, th};
            RunningWorker running{running_workers, handle};
            std::unique_ptr<GuestThread> resumable;
            {
            ThreadScope scope(*this, c, th.base, stack, kThreadBudget, handle);
            // The creator's full CPU state comes back once, while the worker's stack and TEB are still mapped: a worker
            // never leaks DF or other flags, x87 or SSE state into the caller.
            CpuContext caller; caller.save(c);
            uint32_t code = 0;
            // The worker runs on its own stack, so the creator's frames below its ESP are never written.
            const uint32_t worker_esp = stack.top() - 16u;
            c.reg[ESP] = worker_esp;
            bool parked = false;
            OwnInsns share(*this, c);
            try {
                tls_callbacks_call(c, 2);  // DLL_THREAD_ATTACH
                dll_thread_mains(c, 2);
                pending_park.reset();
                worker_body_depth = c.depth;
                code = c.call(std::get<1>(t), {std::get<2>(t)});
            }
            catch (const ThreadExit&) {
                // Drop the body's frames. The body's exit code is what ExitThread was given (MSDN ExitThread).
                c.reg[ESP] = worker_esp;
                code = thread_exit_code;
            }
            catch (const ThreadPark&) {
                if (pending_park && pending_park->worker == handle) {
                    // Parked with its context kept: the CPU state at the blocking stub is the thread's.
                    resumable = std::make_unique<GuestThread>();
                    GuestThread& w = *resumable;
                    w.handle = handle; w.tid = tid; w.cpu.save(c); w.fs_base = c.fs_base;
                    w.teb = th; w.stack = stack; w.apcs = std::move(apcs);
                    w.worker_idle_waits = worker_idle_waits; w.worker_sleep_polls = worker_sleep_polls;
                    w.worker_last_sleep_insn = worker_last_sleep_insn; w.worker_slept_ms = worker_slept_ms;
                    w.body_depth = worker_body_depth; w.call_entry_esp = worker_esp;
                    w.wait = std::move(*pending_park);
                    acquire_parked_wait(w.wait);
                } else {
                    // Parked: the body's frames are dropped; the creator's registers come back after the detach notifications.
                    c.reg[ESP] = worker_esp;
                    parked = true;
                }
            }
            catch (...) {
                pending_park.reset();
                if (scope.main_limit > c.limit && c.executed > c.limit) {
                    emit(2, "x86: thread body did not return within its instruction budget\n");
                    throw Fault(FaultKind::InstructionLimit, c.eip, std::get<1>(t), "thread body exceeded its instruction budget");
                }
                throw;
            }
            pending_park.reset();
            worker_body_depth = kNoWorkerBody;
            if (!resumable) {
                // The exit code is the body's return value (EAX) or the ExitThread code:
                // a returned body is finished too, so GetExitCodeThread answers it, not
                // STILL_ACTIVE (MSDN GetExitCodeThread). Recorded under the HANDLE.
                // An abandoned body keeps no exit code, so GetExitCodeThread reports STILL_ACTIVE (259) for it, as for
                // a live thread. Its handle counts as signaled, so WaitForSingleObject returns WAIT_OBJECT_0 and a
                // shutdown join cannot hang on a body that will never finish.
                if (!parked) thread_exit_codes[handle] = code;
                // DLL_THREAD_DETACH on the thread's own stack and TEB, before their memory goes.
                c.reg[ESP] = worker_esp;
                try {
                    dll_thread_mains(c, 3);
                    tls_callbacks_call(c, 3);
                }
                catch (const ThreadExit&) {}
                catch (const ThreadPark&) {}
            }
            caller.load(c);
            }
            if (resumable) {
                stack_mapping.active = false; mapping.active = false;
                parked_workers.push_back(std::move(resumable));
                return;
            }
            abandon_mutexes(tid); park_reported.erase(handle); wake_parked_waiters();
    }
    // Thread pool model: a submitted work item, a due timer or a signaled wait
    // queues one run. run_pool_work executes queued runs on the calling thread's
    // TEB at each yield point (run_pending_threads, Sleep) and at every
    // WaitForThreadpool*Callbacks or Close call, so a callback runs after the call
    // that queued it and before any wait on it returns. Windows runs them on pool
    // threads; this single-threaded guest has no second thread to run them on.
    uint32_t create_pool(PoolKind kind, uint32_t callback, uint32_t context) {
        if (!callback) { set_last_error(87); return 0; }
        uint32_t h = 0x5C000000u + ++pool_serial;
        PoolObject o; o.kind = kind; o.callback = callback; o.context = context;
        pool_objects[h] = o;
        return h;
    }
    uint32_t queue_pool_run(uint32_t owner, uint32_t result) {
        uint32_t run = 0x58000000u + ++pool_run_serial;
        pool_runs[run] = PoolRun{owner, result, 0};
        pool_queue.push_back(run);
        return run;
    }
    void run_pool_work(Cpu& c) {
        while (!pool_queue.empty()) {
            uint32_t run = pool_queue.front(); pool_queue.erase(pool_queue.begin()); ++coop_work_serial;
            uint32_t owner = pool_runs[run].owner, result = pool_runs[run].result;
            PoolObject o = pool_objects[owner];
            // Callback signatures: (instance, context, object) for work and timers;
            // a wait callback also receives the WAIT_OBJECT_0 or WAIT_TIMEOUT result.
            if (o.kind == PoolKind::Wait) c.call(o.callback, {run, o.context, owner, result});
            else c.call(o.callback, {run, o.context, owner});
            uint32_t free_module = pool_runs[run].free_module;
            pool_runs.erase(run);
            if (free_module) free_library(c, free_module);
        }
    }
    // WaitForThreadpool*Callbacks and Close*: cancel drops this object's queued
    // runs (cancelPending); otherwise the queued runs run now. A run already on the
    // stack has finished by the time the calling code can ask.
    void wait_pool(Cpu& c, uint32_t owner, bool cancel) {
        if (!cancel) { run_pool_work(c); return; }
        for (auto it = pool_queue.begin(); it != pool_queue.end();) {
            if (pool_runs[*it].owner == owner) { pool_runs.erase(*it); it = pool_queue.erase(it); }
            else ++it;
        }
    }
    // Armed timers fire once their due tick passes (a period re-arms them); a wait
    // fires when its handle is signaled (consumed, as a wait would) or its timeout passes.
    void fire_due_pool(Cpu& c) {
        uint64_t now = tick_now();
        for (auto& kv : pool_objects) {
            PoolObject& o = kv.second;
            if (!o.armed) continue;
            if (o.kind == PoolKind::Timer && o.due <= now) {
                queue_pool_run(kv.first, 0);
                if (o.period) o.due = now + o.period; else o.armed = false;
            } else if (o.kind == PoolKind::Wait) {
                if (sync_wait(c, o.event, 0) == 0) { queue_pool_run(kv.first, 0); o.armed = false; }
                else if (o.has_due && o.due <= now) { queue_pool_run(kv.first, 258u); o.armed = false; }
            }
        }
    }
    uint64_t read_filetime(uint32_t p) const { return uint64_t(mem.r32(p)) | uint64_t(mem.r32(p + 4)) << 32; }
    // The tick a FILETIME-style time falls due at: a negative value is a relative
    // interval in 100 ns units, a positive one an absolute system time (1601 epoch).
    uint64_t due_tick(uint64_t ft) const {
        if (int64_t(ft) < 0) return tick_now() + uint64_t(-int64_t(ft) / 10000);
        uint64_t unix_ft = uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()) * 10000u + 116444736000000000ull;
        return tick_now() + (ft > unix_ft ? (ft - unix_ft) / 10000u : 0u);
    }
    // Blocks the single guest thread on a wait queue. The bodies run first, since
    // they are the only thing that can wake it; `done` (optional) ends the wait
    // without a wake. Returns false on timeout, and throws for an infinite wait
    // that nothing can end. The main thread's infinite wait first pumps the parked workers, which may wake it. With
    // `park` (a condition variable wait), a worker's wait that would otherwise abandon its body (an infinite one, or a
    // finite one at the idle threshold) parks it resumably when allowed, still counted as a waiter (see
    // acquire_parked_wait).
    bool queue_wait(Cpu& c, std::map<uint32_t, WakeQueue>& queues, uint32_t key, uint32_t timeout, const char* what, const std::function<bool()>& done,
                    const WaitDescriptor* park = nullptr) {
        Clock::time_point deadline{};
        if (timeout != 0xffffffffu) deadline = Clock::now() + std::chrono::milliseconds(timeout);
        WakeQueue& q = queues[key];  // never dropped while this waiter counts in it
        ++q.waiters;
        run_pending_threads(c);
        bool woken = done && done();
        if (!woken && q.wakes > 0) { --q.wakes; woken = true; }
        if (!woken && timeout == 0xffffffffu) {
            if (!in_thread_body && main_pump_wait(c, [&] { return (done && done()) || q.wakes > 0; })) {
                if (!(done && done())) --q.wakes;
                woken = true;
            } else {
                --q.waiters;
                if (park && in_thread_body && resumable_park_allowed(c)) park_resumable(what, *park, kInfiniteParkNote);
                park_unsatisfiable_worker(what);
                throw Fault(FaultKind::Unsupported, c.eip, key, std::string(what) + ": unsignaled infinite wait");
            }
        }
        if (!woken && !in_thread_body) sleep_until(deadline);  // a worker body never sleeps on a guest-only wait
        --q.waiters;
        if (woken) { if (in_thread_body) worker_idle_waits = 0; return true; }
        if (in_thread_body && timeout != 0u && timeout != 0xffffffffu && ++worker_idle_waits >= kMaxWorkerIdleWaits) {
            if (park) park_timed_worker(c, what, *park, timeout);
            park_unsatisfiable_worker(what, true);
        }
        return false;
    }
    // A wake reaches only the waiters present now: with none, it is lost. A condition variable wake goes to the parked
    // waiters first, oldest first, each marked `woken` (resume_parked runs it once its lock is free); the rest are
    // counted in `wakes` for the waiters still on a host stack.
    void queue_wake(std::map<uint32_t, WakeQueue>& queues, uint32_t key, bool all) {
        auto it = queues.find(key);
        if (it == queues.end()) return;
        uint32_t parked = 0;
        if (&queues == &condition_queues) {
            for (auto& w : parked_workers) {
                if (w->wait.kind != WaitKind::Condvar || w->wait.key != key) continue;
                ++parked;
                if (w->wait.woken) continue;
                w->wait.woken = true;
                if (!all) return;
            }
        }
        const uint32_t active = it->second.waiters - std::min(it->second.waiters, parked);
        if (active <= it->second.wakes) return;
        it->second.wakes = all ? active : it->second.wakes + 1;
    }
    // Guest DLL loading (stage 3). `run_dll_mains` runs each loaded DLL's
    // TLS callbacks and DllMain(DLL_PROCESS_ATTACH) in load order, like the
    // Windows loader, and is called by the runner after init_process. A DLL
    // without DllMain is skipped; a callback or DllMain fault propagates.
    void run_dll_mains(Cpu& c, uint32_t reason) {
        (void)reason;  // only DLL_PROCESS_ATTACH (1) is dispatched today
        for (size_t i = 0; i < dll_order.size(); ++i) {
            const std::string name = dll_order[i];
            if (attached[name]) continue;
            attached[name] = true;
            auto dll = dlls.find(name);
            if (dll == dlls.end()) continue;
            if (dll->second.image.tls.present) tls_callbacks_call_image(c, dll->second.image, 1 /*DLL_PROCESS_ATTACH*/);
            auto e = dll_entries.find(name);
            if (e == dll_entries.end()) continue;
            if (c.call(e->second, {dll->second.image.base, static_cast<uint32_t>(1 /*DLL_PROCESS_ATTACH*/), 0})) register_donor_if_needed(c, name);
        }
    }
    // LoadLibrary core: maps `file` as a guest DLL (or bumps the refcount of a
    // loaded one), binds imports recursively, records DllMain, and returns the
    // guest base, or 0 with ERROR_MOD_NOT_FOUND / ERROR_BAD_EXE_FORMAT. DllMain
    // runs here when the CPU is live (a LoadLibrary from guest code); the
    // loader path passes cpu == nullptr and defers to run_dll_mains.
    // Modules the OS surface itself serves (kernel32, msvcrt, ntdll) have no
    // image: LoadLibrary answers a pseudo-handle and GetProcAddress on it
    // binds the same host thunk the import binder would have, as Windows
    // answers for its own modules.
    std::map<std::string, uint32_t> os_modules;  // lowercase dll -> pseudo base
    std::map<std::pair<std::string, std::string>, uint32_t> os_export_addrs;
    static constexpr uint32_t kOsModuleBase = 0x68000000u, kOsModuleStride = 0x10000u;
    // kernelbase exports nothing here (the CRT probes it and falls back when
    // the lookup misses), but LoadLibrary must succeed, as on Windows.
    bool registry_serves(const std::string& dll) const {
        if (dll == "kernelbase.dll") return true;
        for (auto& kv : reg.map) if (kv.first.first == dll) return true;
        return false;
    }
    // Map a read-only PE32 image at each OS pseudo-handle. Its exports mirror
    // the route registry, so guest export walkers and GetProcAddress agree.
    void map_os_module_image(const std::string& dll, uint32_t base, ThunkTable& table) {
        struct Export { std::string name; uint32_t address; };
        std::vector<Export> exports;
        for (const auto& kv : reg.map) if (kv.first.first == dll)
            exports.push_back({kv.second.name, os_export_addr(table, dll, kv.first.second)});
        for (const auto& kv : reg.data) if (kv.first.first == dll)
            exports.push_back({kv.first.second, kv.second});
        std::sort(exports.begin(), exports.end(), [](const Export& a, const Export& b) { return a.name < b.name; });
        constexpr uint32_t image_size = kOsModuleStride, nt = 0x80, opt = nt + 24;
        constexpr uint32_t exp = 0x200, funcs = 0x240;
        uint32_t names = funcs + uint32_t(exports.size()) * 4;
        uint32_t ords = names + uint32_t(exports.size()) * 4;
        uint32_t strings = ords + uint32_t(exports.size()) * 2;
        mem.map(base, image_size, PROT_R | PROT_W);
        mem.w(base, 0x5A4D, 2); mem.w32(base + 0x3c, nt);
        mem.w32(base + nt, 0x00004550);
        mem.w(base + nt + 4, 0x014c, 2); mem.w(base + nt + 6, 0, 2);
        mem.w(base + nt + 20, 0x00e0, 2); mem.w(base + nt + 22, 0x2102, 2);
        mem.w(base + opt, 0x010b, 2); mem.w32(base + opt + 28, base);
        mem.w32(base + opt + 32, 0x1000); mem.w32(base + opt + 36, 0x200);
        mem.w32(base + opt + 56, image_size); mem.w32(base + opt + 60, 0x200);
        mem.w32(base + opt + 92, 16); mem.w32(base + opt + 96, exp);
        // IMAGE_EXPORT_DIRECTORY; arrays contain all route names in sorted order.
        mem.w32(base + exp + 12, strings);
        mem.w32(base + exp + 16, 1);
        mem.w32(base + exp + 20, uint32_t(exports.size()));
        mem.w32(base + exp + 24, uint32_t(exports.size()));
        mem.w32(base + exp + 28, funcs); mem.w32(base + exp + 32, names); mem.w32(base + exp + 36, ords);
        uint32_t cursor = strings;
        mem.write_bytes(base + cursor, dll.c_str(), uint32_t(dll.size() + 1));
        cursor += uint32_t(dll.size() + 1);
        for (uint32_t i = 0; i < exports.size(); ++i) {
            mem.w32(base + funcs + i * 4, exports[i].address - base);
            mem.w32(base + names + i * 4, cursor);
            mem.w(base + ords + i * 2, i, 2);
            mem.write_bytes(base + cursor, exports[i].name.c_str(), uint32_t(exports[i].name.size() + 1));
            cursor += uint32_t(exports[i].name.size() + 1);
        }
        mem.w32(base + opt + 100, cursor - exp);
        mem.protect(base, image_size, PROT_R);
    }
    // Modules every process has from its start, served without an image.
    bool os_served(const std::string& dll) const {
        return dll == "kernel32.dll" || dll == "ntdll.dll" || dll == "msvcrt.dll" || registry_serves(dll);
    }
    // PEB.Ldr: rebuilds the three module lists from the loader's tables. The
    // executable comes first, then the OS-served modules that have an image
    // (ordered by base address: ntdll.dll, kernel32.dll, then lazily mapped OS
    // modules), then guest DLLs in load order, so InInitializationOrder
    // (everything but the executable) lists a DLL after the DLLs it imports.
    // A harness that never ran init_process has no Ldr region and nothing is
    // written.
    Ldr ldr;
    void sync_ldr() {
        if (!mem.mapped(LDR_ADDR)) return;
        auto base_of = [](const std::string& path) {
            size_t sep = path.find_last_of("\\/");
            return sep == std::string::npos ? path : path.substr(sep + 1);
        };
        std::string dir = exe_path.substr(0, exe_path.size() - base_of(exe_path).size());
        std::vector<LdrModule> list;
        if (image_base) {
            LdrModule exe;
            exe.base_name = utf8_to_utf16(base_of(exe_path)); exe.full_name = utf8_to_utf16(exe_path);
            exe.base = image_base; exe.size = image_size; exe.entry = image_entry;
            exe.flags = LDRP_ENTRY_PROCESSED; exe.load_count = 0xFFFF; exe.init_rank = -1;
            list.push_back(std::move(exe));
        }
        std::vector<std::pair<uint32_t, std::string>> os;
        for (const auto& kv : os_modules) os.push_back({kv.second, kv.first});
        std::sort(os.begin(), os.end());
        int rank = 0;
        for (const auto& module : os) {
            LdrModule m;
            m.init_rank = rank++;
            m.base_name = utf8_to_utf16(module.second); m.full_name = utf8_to_utf16("C:\\Windows\\SysWOW64\\" + module.second);
            m.base = module.first; m.size = kOsModuleStride;
            m.flags = LDRP_IMAGE_DLL | LDRP_ENTRY_PROCESSED | LDRP_PROCESS_ATTACH_CALLED; m.load_count = 0xFFFF;
            list.push_back(std::move(m));
        }
        // Guest DLLs: dll_order is the init (DllMain) order, dependencies first;
        // the load order is the order load_dll mapped them in.
        std::vector<LdrModule> guest_dlls;
        std::vector<uint64_t> map_index;
        for (const auto& name : dll_order) {
            auto dll = dlls.find(name);
            if (dll == dlls.end()) continue;
            auto path = module_paths.find(name);
            LdrModule m;
            m.init_rank = rank++;
            m.base_name = utf8_to_utf16(base_of(name));
            m.full_name = utf8_to_utf16(path != module_paths.end() ? path->second : dir + name);
            m.base = dll->second.image.base; m.size = dll->second.image.size;
            m.entry = dll->second.image.entry_rva ? dll->second.image.entry : 0;
            m.flags = LDRP_IMAGE_DLL | LDRP_ENTRY_PROCESSED;
            auto attach = attached.find(name);
            if (attach != attached.end() && attach->second) m.flags |= LDRP_PROCESS_ATTACH_CALLED;
            m.load_count = uint16_t(std::min<unsigned>(dll->second.refs, 0xFFFFu));
            guest_dlls.push_back(std::move(m)); map_index.push_back(dll->second.map_index);
        }
        std::vector<size_t> by_map(guest_dlls.size());
        for (size_t i = 0; i < by_map.size(); ++i) by_map[i] = i;
        std::stable_sort(by_map.begin(), by_map.end(), [&](size_t a, size_t b) { return map_index[a] < map_index[b]; });
        for (size_t i : by_map) list.push_back(std::move(guest_dlls[i]));
        ldr.sync(mem, list);
    }
    uint32_t os_module_handle(const std::string& dll, ThunkTable& table) {
        auto it = os_modules.find(dll);
        if (it != os_modules.end()) return it->second;
        uint32_t h = kOsModuleBase + uint32_t(os_modules.size()) * kOsModuleStride;
        // A guest DLL that preferred this slot keeps it; the pseudo-module
        // takes the next free one instead of colliding with the image.
        while (!mem.free_range(h, kOsModuleStride)) {
            if (h >= 0xFFFF0000u - kOsModuleStride) throw std::runtime_error("x86 OS module address space exhausted");
            h += kOsModuleStride;
        }
        map_os_module_image(dll, h, table);
        os_modules[dll] = h;
        add_module(dll, h);  // GetModuleHandleA("ntdll.dll") answers it too
        sync_ldr();
        return h;
    }
    // Windows lists ntdll.dll and kernel32.dll right after the executable
    // (InLoadOrder indices 1 and 2) before any imported DLL maps. Startup
    // code walks the list and reads kernel32's export directory at index 2,
    // so the runner calls this before mapping the statically imported DLLs:
    // both pseudo-images then hold their bases, and a DLL preferring one of
    // those bases relocates.
    void preseed_os_modules(ThunkTable& table) {
        os_module_handle("ntdll.dll", table);
        os_module_handle("kernel32.dll", table);
    }
    // The GetModuleHandleA/W/ExW lookup (MSDN GetModuleHandleA): case-insensitive;
    // a name without an extension gets ".dll" appended, and a trailing "." means
    // the name has no extension. It answers a loaded image, the main module, or
    // an OS-served module (kernel32/ntdll/msvcrt/kernelbase are in the process
    // from its start, so they answer without LoadLibrary, with the same stable
    // handle LoadLibrary returns). A miss is NULL with ERROR_MOD_NOT_FOUND.
    // The one name rule GetModuleHandle and LoadLibrary share (module_key).
    static std::string module_key(std::string n) {
        size_t sep = n.find_last_of("\\/");  // a path names its file (host and guest modules alike)
        if (sep != std::string::npos) n = n.substr(sep + 1);
        for (auto& ch : n) ch = char(std::tolower((unsigned char)ch));
        if (!n.empty() && n.back() == '.') n.pop_back();
        else if (n.find('.') == std::string::npos) n += ".dll";
        return n;
    }
    // A path under the app root ("platforms\qwindows.dll", or that path made
    // absolute with the app root) keeps its sub-directory in the key
    // ("platforms/qwindows.dll"); the host sees the same key. An absolute path
    // outside it keys by its validated full path ("c:/temp/mrt1.tmp/foo.dll"),
    // unless its file name is one an app-local directory may never supply: that
    // keeps the file-name key. Empty = rejected.
    std::string dll_key(const std::string& requested) const {
        DllPath path = classify_dll_path(requested, host.app_root);
        if (path.kind == DllPath::Rejected) return {};
        if (path.kind == DllPath::Nested) return path.key;
        if (path.kind == DllPath::External) {
            const std::string key = external_dll_key(requested);
            if (key.empty()) return {};
            if (!is_app_local_dll_blocked(key.substr(key.rfind('/') + 1))) return key;
        }
        return module_key(requested);
    }
    // The bytes of an external DLL the guest file layer can read: the validated
    // key of an absolute path under %TEMP%, %TMP% or %LOCALAPPDATA% (so a name
    // without an extension reads its ".dll" file, as the key does). Every folder
    // below the allowed root (trusted, not checked) down to the leaf must exist and carry no
    // reparse point (a junction or symbolic link refuses the read), and the leaf
    // must be a file, not a folder. The leaf is opened read-only with
    // FILE_FLAG_OPEN_REPARSE_POINT, at most 64 MiB. Not detected: a hard link to a
    // file elsewhere, which needs a file-index check this layer does not make.
    // Empty when refused, absent, unreadable or out of range; the caller then
    // falls back to the file-name lookup.
    std::vector<uint8_t> read_external_dll(const std::string& requested) {
        constexpr uint64_t max_bytes = uint64_t(64) << 20;
        const std::string key = external_dll_key(requested);
        if (key.empty() || !host.file_call) return {};
        size_t root_len = 0;  // the shortest allowed root that holds the key: the checks below start under it
        for (const char* var : {"TEMP", "TMP", "LOCALAPPDATA"}) {
            const char* dir = std::getenv(var);
            const std::string root = dir ? external_dir_key(dir) : std::string();
            if (external_dll_under(key, root) && (root_len == 0 || root.size() < root_len)) root_len = root.size();
        }
        if (root_len == 0) return {};
        std::string win = key;  // same length: only the separators change
        for (auto& c : win) if (c == '/') c = '\\';
        // FILE_ATTRIBUTE_REPARSE_POINT (0x400) refuses; a folder on the way is a folder (0x10), the leaf is not.
        auto plain = [this](const std::string& path, bool folder) {
            Host::FileCall attributes(Host::FileCall::Kind::AttributesA);
            attributes.path_a = path;
            if (!call_file(attributes)) return false;
            const uint32_t bits = uint32_t(attributes.value);
            if (bits & 0x400u) return false;
            return ((bits & 0x10u) != 0) == folder;
        };
        for (size_t sep = win.find('\\', root_len + 1); sep != std::string::npos; sep = win.find('\\', sep + 1))
            if (!plain(win.substr(0, sep), true)) return {};
        if (!plain(win, false)) return {};
        std::u16string path;
        for (char c : win) path.push_back(char16_t((unsigned char)c));
        Host::FileCall create(Host::FileCall::Kind::CreateW);
        create.path_w = path;
        create.args[0] = 0x80000000u;  // GENERIC_READ
        create.args[1] = 0x1u;         // FILE_SHARE_READ
        create.args[2] = 3u;           // OPEN_EXISTING
        create.args[3] = 0x00200080u;  // FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT: a link is read as itself, never followed
        if (!call_file(create)) return {};
        std::vector<uint8_t> bytes;
        Host::FileCall size_query(Host::FileCall::Kind::Size);
        size_query.handle = create.value;
        size_query.args[0] = 1;  // also return the high dword
        if (call_file(size_query)) {
            const uint64_t length = (uint64_t(size_query.args[1]) << 32) | size_query.value;
            if (length > 0 && length <= max_bytes) {
                Host::FileCall read_query(Host::FileCall::Kind::Read);
                read_query.handle = create.value;
                read_query.args[0] = uint32_t(length);
                if (call_file(read_query) && read_query.data.size() == length) bytes = std::move(read_query.data);
            }
        }
        Host::FileCall close_query(Host::FileCall::Kind::Close);
        close_query.handle = create.value;
        call_file(close_query);
        return bytes;
    }
    // The loaded nested module a bare file name answers to: the earliest loaded
    // one whose file name is `name`, or dlls.end(). The loader hands a bare name
    // to the first module that carries it, so a freed alias passes to the next.
    std::map<std::string, Dll>::iterator nested_with_basename(const std::string& name) {
        auto best = dlls.end();
        for (auto d = dlls.begin(); d != dlls.end(); ++d) {
            const size_t slash = d->first.rfind('/');
            if (slash == std::string::npos || d->first.compare(slash + 1, std::string::npos, name) != 0) continue;
            if (best == dlls.end() || d->second.map_index < best->second.map_index) best = d;
        }
        return best;
    }
    uint32_t module_by_name(const std::string& name, ThunkTable& table) {
        std::string n = dll_key(name);
        if (n.empty()) { set_last_error(126); return 0; }
        // The running executable named by its full path answers its base outside the app root too, as load_guest_dll does.
        if (image_base && n.find(':') != std::string::npos && n == external_dll_key(exe_path)) return image_base;
        auto it = modules.find(n);
        if (it != modules.end()) return it->second;
        auto d = dlls.find(n);
        if (d != dlls.end()) return d->second.image.base;
        if (n.find('/') == std::string::npos) {
            auto nested = nested_with_basename(n);
            if (nested != dlls.end()) return nested->second.image.base;
        }
        if (os_served(n)) return os_module_handle(n, table);
        set_last_error(126);  // ERROR_MOD_NOT_FOUND
        return 0;
    }
    // Resolves an export of an OS-served module (kernel32/msvcrt/ntdll) that a
    // guest DLL's forwarding export names ("ntdll.memcpy"): a host thunk, or a
    // registered data export's address. The forwarder's module part carries no
    // ".dll" (Windows forward strings are "ntdll.memcpy", "NTDLL.memcpy"), so
    // the name is lowercased and suffixed before the registry lookup — the
    // registry's keys are lowercase full module names. An ordinal forward
    // ("ntdll.#123") is answered 0: the surface registers no ordinals, and
    // guessing one would bind a different function silently. Returns 0 when
    // the surface has none (the IAT slot stays an unresolved stub that faults
    // by name); resolution stays one hop, so no chain can recurse here.
    uint32_t os_export_addr(ThunkTable& table, const std::string& dll, const std::string& sym) {
        std::string l = dll; for (auto& ch : l) ch = char(std::tolower((unsigned char)ch));
        std::string s = sym; for (auto& ch : s) ch = char(std::tolower((unsigned char)ch));
        if (l.rfind(".dll") != l.size() - 4) l += ".dll";
        if (s.rfind("#", 0) == 0) return 0;  // ordinal forward: no ordinal surface
        auto it = reg.map.find({l, s});
        if (it != reg.map.end()) {
            auto key = std::make_pair(l, s);
            auto cached = os_export_addrs.find(key);
            if (cached != os_export_addrs.end()) return cached->second;
            uint32_t address = table.add(it->second);
            os_export_addrs[key] = address;
            return address;
        }
        auto dt = reg.data.find({l, s});
        if (dt != reg.data.end()) return dt->second;
        return 0;
    }
    // A DLL search directory as a lowercase '/'-separated path under the app root, or empty when it is the app root
    // itself, lies outside it, or has an unsafe component ("..", a reserved name, a stream).
    std::string app_relative_dir(std::string dir) const {
        auto norm = [](std::string s) {
            for (auto& ch : s) ch = ch == '\\' ? '/' : char(std::tolower((unsigned char)ch));
            while (!s.empty() && s.back() == '/') s.pop_back();
            return s;
        };
        dir = norm(dir);
        const std::string root = norm(host.app_root);
        if (dir.find(':') != std::string::npos) {
            if (root.empty() || dir.size() <= root.size() || dir.compare(0, root.size(), root) != 0 || dir[root.size()] != '/') return {};
            dir = dir.substr(root.size() + 1);
        } else if (dir.empty() || dir[0] == '/') return {};
        std::string rel;
        for (size_t at = 0; at <= dir.size();) {
            size_t end = dir.find('/', at); if (end == std::string::npos) end = dir.size();
            const std::string part = dir.substr(at, end - at); at = end + 1;
            if (part.empty() || part == ".") continue;
            if (!is_safe_dll_component(part)) return {};
            rel += (rel.empty() ? "" : "/") + part;
        }
        return rel;
    }
    // A bare DLL name that the app root lacks is looked up in the SetDllDirectory directory, then in each PATH entry
    // of the guest environment, only where that directory is inside the app root. On a hit `lower` becomes the nested key.
    std::vector<uint8_t> search_dll_dirs(std::string& lower) {
        std::vector<std::string> dirs;
        if (!dll_directory.empty()) dirs.push_back(dll_directory);
        auto path = guest_environment.find("path");
        if (path != guest_environment.end())
            for (size_t at = 0; at <= path->second.size();) {
                size_t end = path->second.find(';', at); if (end == std::string::npos) end = path->second.size();
                dirs.push_back(path->second.substr(at, end - at)); at = end + 1;
            }
        for (const auto& dir : dirs) {
            const std::string rel = app_relative_dir(dir);
            if (rel.empty()) continue;
            std::vector<uint8_t> bytes = dll_source(rel + "/" + lower);
            if (!bytes.empty()) { lower = rel + "/" + lower; return bytes; }
        }
        return {};
    }
    uint32_t load_guest_dll(Cpu* cpu, const std::string& requested, ThunkTable& table) {
        std::string lower = dll_key(requested);
        if (lower.empty()) { set_last_error(126); return 0; }  // ERROR_MOD_NOT_FOUND
        if (host.route_trace) host.route_trace("LoadLibrary " + lower);
        // The running executable named by its full path answers its base, as its file name does.
        if (image_base && lower.find(':') != std::string::npos && lower == external_dll_key(exe_path)) return image_base;
        // An external module (its key carries a drive) loads from its own file when the guest file layer reads it from
        // an allowed folder; otherwise the name falls back to the file-name lookup below, as before.
        std::vector<uint8_t> external;
        if (lower.find(':') != std::string::npos && dlls.find(lower) == dlls.end()) {
            external = read_external_dll(requested);
            if (external.empty()) lower = module_key(requested);
        }
        // The running executable is already mapped: answer its base, never map it a second time.
        if (image_base) { auto exe = modules.find(lower); if (exe != modules.end() && exe->second == image_base) return image_base; }
        auto it = dlls.find(lower);
        // A bare name answers to a loaded nested module of that file name, as on Windows:
        // same base, one more reference, no second read from the host.
        if (it == dlls.end() && lower.find('/') == std::string::npos) it = nested_with_basename(lower);
        if (it != dlls.end()) { it->second.refs++; sync_ldr(); return it->second.image.base; }
        if (os_served(lower)) return os_module_handle(lower, table);
        if (external.empty() && !dll_source) { set_last_error(126); return 0; }  // ERROR_MOD_NOT_FOUND
        std::vector<uint8_t> bytes = external.empty() ? dll_source(lower) : std::move(external);
        if (bytes.empty() && lower.find_first_of("/:") == std::string::npos) bytes = search_dll_dirs(lower);
        if (bytes.empty()) { set_last_error(126); return 0; }
        const size_t first_new = dll_order.size();  // load_dll appends the dependencies it maps past this point
        try {
            load_dll(mem, table, reg, bytes, dll_source, dlls, 0, &dll_order,
                     [this, &table](const std::string& dll, const std::string& sym) {
                         return os_export_addr(table, dll, sym);
                     },
                     lower, nullptr, [this](const std::string& p) { return read_external_dll(p); });
        } catch (const std::exception&) {
            // A malformed image (garbage file, PE64) is a failed load, not a
            // crash: LoadLibrary answers 0 with ERROR_BAD_EXE_FORMAT (193),
            // as LoadLibraryA documents (Bugbot 4559267311).
            set_last_error(193);
            return 0;
        }
        // load_dll reserved and completed the slot in `dlls` itself (cycles
        // reuse it): read the base from the table instead of copying the Dll.
        uint32_t base = dlls[lower].image.base;
        // The requested module follows its dependencies in dll_order (post-order);
        // a cycle back edge may already have recorded it.
        if (std::find(dll_order.begin(), dll_order.end(), lower) == dll_order.end()) dll_order.push_back(lower);
        // Every module this call mapped (dependencies included) gets the same
        // registration, so run_new_dll_mains reaches each entry point.
        for (size_t i = first_new; i < dll_order.size(); ++i) {
            const std::string name = dll_order[i];
            auto mapped = dlls.find(name);
            if (mapped == dlls.end()) continue;
            const uint32_t mod_base = mapped->second.image.base;
            add_module(name, mod_base);  // GetModuleHandleW must find LoadLibrary'd DLLs
            size_t slash = name.rfind('/');
            if (slash != std::string::npos) {  // a nested module also answers to its file name, as on Windows
                modules.emplace(name.substr(slash + 1), mod_base);
                if (!host.app_root.empty()) {
                    std::string full = name.find(':') != std::string::npos ? name : host.app_root + "\\" + name;  // an external module is its own full path
                    std::replace(full.begin(), full.end(), '/', '\\');
                    module_paths[name] = full;
                }
            }
            // AddressOfEntryPoint == 0 means no entry point (a resource-only or
            // data DLL): `entry` is absolute (base + RVA) and always nonzero, so
            // the decision tests the RVA (Bugbot 4559749424). An image without
            // IMAGE_FILE_DLL (an executable) has no DllMain, whatever its entry point.
            if (mapped->second.image.entry_rva && mapped->second.image.is_dll) dll_entries[name] = mapped->second.image.entry;  // absolute
        }
        // The module lists name the new modules before any DllMain runs, so an
        // attach routine that walks PEB.Ldr finds its own module.
        sync_ldr();
        // DllMain(DLL_PROCESS_ATTACH) for every module this call newly mapped,
        // dependencies first (load_dll pushed them onto dll_order in that
        // order), then the requested module — as the Windows loader attaches
        // each module as it maps it (Bugbot 4559267301).
        if (cpu) { run_new_dll_mains(*cpu); sync_ldr(); }
        return base;
    }
    // LoadLibraryEx: the data-file flags (LOAD_LIBRARY_AS_DATAFILE 0x2, AS_IMAGE_RESOURCE 0x20,
    // AS_DATAFILE_EXCLUSIVE 0x40) map the file for resource lookup only, with no imports bound and no
    // entry point run. The handle carries base | 1 (data file) and/or | 2 (image resource).
    uint32_t load_guest_library_ex(Cpu& c, const std::string& requested, uint32_t flags) {
        if (!(flags & 0x62u)) return load_guest_dll(&c, requested, c.thunks);
        std::string lower = dll_key(requested);
        if (lower.empty()) { set_last_error(126); return 0; }  // ERROR_MOD_NOT_FOUND
        if (host.route_trace) host.route_trace("LoadLibraryEx data " + lower);
        if (image_base) { auto exe = modules.find(lower); if (exe != modules.end() && exe->second == image_base) return image_base; }
        if (os_served(lower)) return os_module_handle(lower, c.thunks);
        std::vector<uint8_t> bytes = dll_source ? dll_source(lower) : std::vector<uint8_t>{};
        if (bytes.empty()) { set_last_error(126); return 0; }
        Dll view;
        try { view = load_dll_data(mem, bytes); }
        catch (const std::exception& e) {
            set_last_error(std::string(e.what()).find("no free base") != std::string::npos ? 8u : 193u);
            return 0;
        }
        view.host_name = lower;
        const uint32_t base = view.image.base;
        data_modules[base] = std::move(view);
        return base | ((flags & 0x42u) ? 1u : 0u) | ((flags & 0x20u) ? 2u : 0u);
    }
    uint32_t resolve_delay_loaded(Cpu& c) {
        const uint32_t base=c.arg(0), descriptor=c.arg(1), thunk=c.arg(4);
        const Image* owner=nullptr;
        for(const auto& entry:dlls)if(entry.second.image.base==base){owner=&entry.second.image;break;}
        // The offset is checked before any subtraction, so a wild address cannot wrap into the image.
        auto inside=[&](uint32_t address,uint32_t size) {
            if(!owner||address<owner->base)return false;
            const uint32_t offset=address-owner->base;
            return offset<=owner->size&&size<=owner->size-offset;
        };
        if(!inside(descriptor,32)||!inside(thunk,4))return 0;
        // grAttrs bit 0 set: the addresses are RVAs. Clear: they are VAs, relocated with the image, so they
        // are guest addresses as stored.
        const bool rva=mem.r32(descriptor)&1;
        auto address=[&](uint32_t field) { return rva?base+field:field; };
        const uint32_t name_field=mem.r32(descriptor+4),iat_field=mem.r32(descriptor+12),int_field=mem.r32(descriptor+16);
        if(!iat_field||!int_field)return 0;
        const uint32_t name_addr=address(name_field),iat_addr=address(iat_field),int_addr=address(int_field);
        if(!inside(name_addr,1)||!inside(iat_addr,4)||!inside(int_addr,4)||thunk<iat_addr)return 0;
        const uint32_t index=(thunk-iat_addr)/4;
        const uint32_t entry=int_addr+index*4;
        if(!inside(entry,4))return 0;
        const uint32_t imported=mem.r32(entry);
        const bool by_ordinal=imported&0x80000000u;
        // A by-name thunk points at IMAGE_IMPORT_BY_NAME: an RVA, or a VA in VA form.
        const uint32_t hint_addr=by_ordinal?0:address(imported);
        if(!by_ordinal&&!inside(hint_addr,3))return 0;
        const std::string delayed_name=by_ordinal?"#"+std::to_string(imported&0xffffu):str(hint_addr+2);
        if(host.route_trace)host.route_trace("ResolveDelayLoadedAPI module="+str(name_addr)+"!"+delayed_name);
        uint32_t module=load_guest_dll(&c,str(name_addr),c.thunks);
        if(!module)return 0;
        const uint32_t proc=get_proc_address(module,by_ordinal?imported&0xffffu:hint_addr+2,c.thunks);
        if(proc&&mem.range_accessible(thunk,4,PROT_W))mem.w32(thunk,proc);  // later calls through the IAT slot skip the helper
        return proc;
    }
    // Runs DllMain(DLL_PROCESS_ATTACH) for every module of `dll_order` that has
    // an entry and has not been attached yet, in load order (dependencies
    // first). `attached` marks the dispatch so a later LoadLibrary of a
    // dependency does not re-attach it (a module attaches exactly once per
    // process, as the Windows loader guarantees).
    std::map<std::string, bool> attached;
    // A DLL mapped after process start has no slot in the TLS array the loader
    // built. It takes the next index, its AddressOfIndex word gets that index,
    // and the running thread (and the main thread) get a fresh array holding the
    // old blocks plus this DLL's template copy. Threads made later pick it up in
    // map_thread_teb.
    void attach_dll_tls(Image& image) {
        if (std::find(tls_images.begin(), tls_images.end(), &image) != tls_images.end()) return;
        const uint32_t index = uint32_t(tls_images.size());
        const uint32_t raw = image.tls.end - image.tls.start;
        const uint64_t total = uint64_t(raw) + image.tls.zero_fill;
        if (total > 16u * 1024u * 1024u) throw std::runtime_error("PE32 TLS template exceeds 16 MiB");
        tls_images.push_back(&image);
        mem.w32(image.tls.index_ptr, index);
        const uint32_t tebs[2] = {uint32_t(TEB_ADDR), cur_teb};
        for (size_t t = 0; t < (cur_teb == TEB_ADDR ? 1u : 2u); ++t) {
            const uint32_t teb = tebs[t];
            const uint32_t old_slots = mem.r32(teb + 0x2C);
            const uint32_t slots = heap.alloc((index + 1) * sizeof(uint32_t));
            for (uint32_t i = 0; i < index; ++i) mem.w32(slots + i * 4, old_slots ? mem.r32(old_slots + i * 4) : 0);
            const uint32_t block = heap.alloc(uint32_t(total ? total : 1));
            for (uint32_t n = 0; n < raw; ++n) mem.w8(block + n, mem.r8(image.tls.start + n));
            for (uint32_t n = raw; n < total; ++n) mem.w8(block + n, 0);
            mem.w32(slots + index * 4, block);
            mem.w32(teb + 0x2C, slots);
        }
    }
    void run_new_dll_mains(Cpu& c) {
        for (size_t i = 0; i < dll_order.size(); ++i) {
            const std::string name = dll_order[i];
            if (attached[name]) continue;
            attached[name] = true;
            // A runtime LoadLibrary gets the same TLS-callback-then-DllMain
            // order as the loader path (run_dll_mains).
            auto dll = dlls.find(name);
            if (dll != dlls.end() && dll->second.image.tls.present) {
                attach_dll_tls(dll->second.image);
                tls_callbacks_call_image(c, dll->second.image, 1 /*DLL_PROCESS_ATTACH*/);
            }
            auto e = dll_entries.find(name);
            if (e == dll_entries.end()) continue;
            uint32_t base = dlls[name].image.base;
            if (c.call(e->second, {base, static_cast<uint32_t>(1 /*DLL_PROCESS_ATTACH*/), 0})) register_donor_if_needed(c, name);
        }
    }
    bool free_library(Cpu& c, uint32_t h) {
        if (h == image_base) return true;
        auto view = (h & 3u) ? data_modules.find(h & ~3u) : data_modules.end();  // a data-file handle carries flag bits
        if (view != data_modules.end()) {
            for (auto res = resource_handles.begin(); res != resource_handles.end();)
                res = res->second.module == view->first ? resource_handles.erase(res) : std::next(res);
            mem.unmap(view->first, view->second.image.size);
            data_modules.erase(view);
            return true;
        }
        for (auto it = dlls.begin(); it != dlls.end(); ++it) if (it->second.image.base == h) {
            if (it->second.refs > 1) { --it->second.refs; sync_ldr(); return true; }
            uint32_t base = it->second.image.base, size = it->second.image.size;
            auto entry = dll_entries.find(it->first);
            if (entry != dll_entries.end()) c.call(entry->second, {base, static_cast<uint32_t>(0 /*DLL_PROCESS_DETACH*/), 0});
            if (invalidate_dbt) invalidate_dbt(base, size);
            mem.unmap(base, size);
            // Keep slot indices stable; a NULL entry means the DLL is gone.
            std::replace(tls_images.begin(), tls_images.end(), &it->second.image, static_cast<Image*>(nullptr));
            std::vector<std::string> bare_names;  // bare names this module answered to (its file name, or a nested basename)
            for (auto module = modules.begin(); module != modules.end();) {
                if (module->second == base) {
                    if (module->first.find('/') == std::string::npos) bare_names.push_back(module->first);
                    module = modules.erase(module);
                } else ++module;
            }
            dll_entries.erase(it->first);
            attached.erase(it->first);
            dll_order.erase(std::remove(dll_order.begin(), dll_order.end(), it->first), dll_order.end());
            dlls.erase(it);
            // A bare name the freed module carried passes to the next loaded module of that file name.
            for (const auto& name : bare_names) {
                auto heir = nested_with_basename(name);
                if (heir != dlls.end()) modules[name] = heir->second.image.base;
            }
            sync_ldr();
            return true;
        }
        for (const auto& m : modules) if (m.second == h) return true;
        set_last_error(126);
        return false;
    }
    // GetProcAddress core: `name_ptr` is a string pointer or an ordinal in the
    // MAKEINTRESOURCE form (a value below 65536 is an ordinal, as Windows
    // answers). Returns the guest address, or 0 with ERROR_PROC_NOT_FOUND.
    uint32_t get_proc_address(uint32_t module, uint32_t name_ptr, ThunkTable& table) {
        const std::string requested = name_ptr < 0x10000u ? "#" + std::to_string(name_ptr) : str(name_ptr);
        auto trace = [this, &requested](const std::string& dll, uint32_t address) {
            if (host.route_trace) host.route_trace("GetProcAddress " + dll + "!" + requested +
                " -> " + (address ? "resolved" : "missing"));
        };
        for (auto& kv : dlls) {
            if (kv.second.image.base != module) continue;
            uint32_t a = 0;
            if (name_ptr < 0x10000u) {  // ordinal form: the export address table by index
                // An ordinal's EAT RVA can be a forwarder string (inside the
                // export directory range): resolve it like a name does, never
                // rebase ASCII (Bugbot 4559267308).
                auto fo = kv.second.image.forwarded_by_ord.find(name_ptr);
                if (fo != kv.second.image.forwarded_by_ord.end()) {
                    size_t dot = fo->second.find('.');
                    if (dot != std::string::npos) {
                        std::string target = forward_module_key(fo->second.substr(0, dot)), tsym = fo->second.substr(dot + 1);
                        auto m = dlls.find(target);
                        if (m != dlls.end()) a = dll_export_addr(m->second, tsym, dlls,
                                                [this, &table](const std::string& dll, const std::string& s) {
                                                    return os_export_addr(table, dll, s);
                                                });
                        else a = os_export_addr(table, target, tsym);
                    }
                } else for (auto& o : kv.second.image.ordinals)
                    if (o.first == name_ptr) { a = kv.second.image.base + o.second; break; }
            } else {
                std::string sym = str(name_ptr);
                for (auto& ch : sym) ch = char(std::tolower((unsigned char)ch));
                a = dll_export_addr(kv.second, sym, dlls,
                                    [this, &table](const std::string& dll, const std::string& s) {
                                        return os_export_addr(table, dll, s);
                                    });
            }
            if (!a) set_last_error(127);  // ERROR_PROC_NOT_FOUND
            trace(kv.first, a);
            return a;
        }
        // An OS-served module: the export is a host thunk, added on demand —
        // the same stub the import binder installs for it. A data export
        // (msvcrt's __initenv and friends) answers the variable's address.
        for (auto& kv : os_modules) {
            if (kv.second != module) continue;
            if (name_ptr < 0x10000u) {
                auto ordinal = reg.ordinals.find({kv.first, uint16_t(name_ptr)});
                if (ordinal != reg.ordinals.end()) {
                    uint32_t address = os_export_addr(table, kv.first, ordinal->second);
                    trace(kv.first, address); return address;
                }
            } else {
                std::string sym = Registry::key_sym(str(name_ptr));
                auto it = reg.map.find({kv.first, sym});
                if (it != reg.map.end()) {
                    uint32_t address = os_export_addr(table, kv.first, sym);
                    trace(kv.first, address); return address;
                }
                auto dt = reg.data.find({kv.first, sym});
                if (dt != reg.data.end()) { trace(kv.first, dt->second); return dt->second; }
                // Also answer the undecorated stdcall name for a decorated
                // registry entry (a game may ask either form).
                std::string dec = sym + "@";
                for (auto& e : reg.map)
                    if (e.first.first == kv.first && e.first.second.rfind(dec, 0) == 0) {
                        uint32_t address = os_export_addr(table, kv.first, e.first.second);
                        trace(kv.first, address); return address;
                    }
            }
            set_last_error(127);  // ERROR_PROC_NOT_FOUND
            return 0;
        }
        set_last_error(126);  // ERROR_MOD_NOT_FOUND: not a module we track
        return 0;
    }
};

// ---- number formatting shared by the printf family ----
namespace guest_fmt {
inline std::string pad(const std::string& body, int width, bool left, char fill) {
    if (width <= int(body.size())) return body;
    std::string p(size_t(width - int(body.size())), fill);
    return left ? body + p : p + body;
}
inline std::string int_to(uint64_t v, int base, bool upper, bool neg) {
    const char* d = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    std::string s;
    do { s.push_back(d[v % uint64_t(base)]); v /= uint64_t(base); } while (v);
    if (neg) s.push_back('-');
    return std::string(s.rbegin(), s.rend());
}
inline std::string uint_to(uint64_t v, int base, bool upper) {
    const char* d = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    std::string s;
    do { s.push_back(d[v % uint64_t(base)]); v /= uint64_t(base); } while (v);
    return std::string(s.rbegin(), s.rend());
}
}

inline std::string Guest::format(FmtArgs a, const std::string& fmt) {
    auto& next = a.next;
    std::string out;
    size_t i = 0;
    while (i < fmt.size()) {
        char ch = fmt[i++];
        if (ch != '%') { out.push_back(ch); continue; }
        if (i < fmt.size() && fmt[i] == '%') { out.push_back('%'); ++i; continue; }
        bool left = false, plus = false, space = false, alt = false, zero = false;
        for (;;) {
            if (i >= fmt.size()) break;
            char f = fmt[i];
            if (f == '-') left = true; else if (f == '+') plus = true; else if (f == ' ') space = true;
            else if (f == '#') alt = true; else if (f == '0') zero = true; else break;
            ++i;
        }
        int width = 0;
        if (i < fmt.size() && fmt[i] == '*') { width = int(next()); if (width < 0) { left = true; width = -width; } ++i; }
        else while (i < fmt.size() && fmt[i] >= '0' && fmt[i] <= '9') width = width * 10 + (fmt[i++] - '0');
        int prec = -1;
        if (i < fmt.size() && fmt[i] == '.') {
            ++i; prec = 0;
            if (i < fmt.size() && fmt[i] == '*') { prec = int(next()); ++i; if (prec < 0) prec = -1; }
            else while (i < fmt.size() && fmt[i] >= '0' && fmt[i] <= '9') prec = prec * 10 + (fmt[i++] - '0');
        }
        enum { LEN_NONE, LEN_H, LEN_HH, LEN_L, LEN_LL, LEN_LDBL, LEN_Z, LEN_I64 } len = LEN_NONE;
        if (i < fmt.size()) {
            char l = fmt[i];
            if (l == 'h') { ++i; if (i < fmt.size() && fmt[i] == 'h') { ++i; len = LEN_HH; } else len = LEN_H; }
            else if (l == 'l') { ++i; if (i < fmt.size() && fmt[i] == 'l') { ++i; len = LEN_LL; } else len = LEN_L; }
            else if (l == 'L') { ++i; len = LEN_LDBL; }
            else if (l == 'z') { ++i; len = LEN_Z; }
            else if (l == 'I') {
                ++i;
                if (i + 1 < fmt.size() && fmt[i] == '6' && fmt[i + 1] == '4') { i += 2; len = LEN_I64; }
                else if (i + 1 < fmt.size() && fmt[i] == '3' && fmt[i + 1] == '2') { i += 2; len = LEN_NONE; }
                else if (i < fmt.size() && fmt[i] == 'd') { len = LEN_Z; }  // %Id
            }
        }
        if (i >= fmt.size()) break;
        char conv = fmt[i++];
        switch (conv) {
        case 'd': case 'i': case 'u': case 'o': case 'x': case 'X': {
            // On Win32 `long` is 32 bits, so %l is one slot; %ll and %I64 are
            // two (low dword first). %z is size_t, 32 bits on i386.
            uint64_t v = next();
            bool wide = len == LEN_LL || len == LEN_I64;
            if (wide) v |= uint64_t(next()) << 32;
            else v &= 0xffffffffu;
            if (len == LEN_H) v &= 0xffffu;
            if (len == LEN_HH) v &= 0xffu;
            bool neg = false; std::string body;
            if (conv == 'd' || conv == 'i') {
                int64_t s = wide ? int64_t(v) : int64_t(int32_t(uint32_t(v)));
                if (len == LEN_H) s = int16_t(v);
                if (len == LEN_HH) s = int8_t(v);
                neg = s < 0;
                body = guest_fmt::uint_to(neg ? uint64_t(0) - uint64_t(s) : uint64_t(s), 10, false);
            } else body = guest_fmt::uint_to(v, conv == 'o' ? 8 : conv == 'u' ? 10 : 16, conv == 'X');
            if (prec >= 0 && int(body.size()) < prec) body = std::string(size_t(prec - int(body.size())), '0') + body;
            if (alt) {
                if (conv == 'x') body = "0x" + body;
                else if (conv == 'X') body = "0X" + body;
                else if (conv == 'o' && (body.empty() || body[0] != '0')) body = "0" + body;
            }
            if (neg) body = "-" + body;
            else if (plus && (conv == 'd' || conv == 'i')) body = "+" + body;
            else if (space && (conv == 'd' || conv == 'i')) body = " " + body;
            if (zero && !left && prec < 0 && width > int(body.size())) {
                size_t prefix = !body.empty() && (body[0] == '-' || body[0] == '+' || body[0] == ' ') ? 1 : 0;
                if (body.size() >= prefix + 2 && body[prefix] == '0' && (body[prefix + 1] == 'x' || body[prefix + 1] == 'X')) prefix += 2;
                body.insert(prefix, size_t(width - int(body.size())), '0');
            }
            out += guest_fmt::pad(body, width, left, ' ');
            break; }
        case 'c': { char v = char(next()); out += guest_fmt::pad(std::string(1, v), width, left, ' '); break; }
        case 's': {
            uint32_t p = next(); std::string s = p ? str(p) : std::string("(null)");
            if (prec >= 0 && int(s.size()) > prec) s.resize(size_t(prec));
            out += guest_fmt::pad(s, width, left, ' ');
            break; }
        case 'p': {
            uint32_t p = next();
            std::string body = "00000000" + guest_fmt::uint_to(p, 16, false);
            out += "0x" + body.substr(body.size() - 8);
            break; }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': {
            // A double vararg occupies two 32-bit stack slots (little-endian: low
            // dword first) with no alignment padding on i386. long double is 12
            // bytes on i386, but no CRT printf path in a game passes one without
            // an explicit cast, and MSVC's %Lf is not used by the fixtures; treat
            // it as double and say so.
            double v;
            uint32_t lo = next(), hi = next(); uint64_t bits = uint64_t(hi) << 32 | lo; std::memcpy(&v, &bits, 8);
            char spec[32]; int k = 0;
            spec[k++] = '%';
            if (left) spec[k++] = '-';
            if (plus) spec[k++] = '+';
            if (space) spec[k++] = ' ';
            if (alt) spec[k++] = '#';
            if (zero) spec[k++] = '0';
            if (width) k += std::snprintf(spec + k, sizeof spec - size_t(k), "%d", width);
            if (prec >= 0) k += std::snprintf(spec + k, sizeof spec - size_t(k), ".%d", prec);
            spec[k++] = conv; if (conv == 'F') spec[k - 1] = 'f'; if (conv == 'E') spec[k - 1] = 'e'; if (conv == 'G') spec[k - 1] = 'g';
            spec[k] = 0;
            char buf[512];
            int n = std::snprintf(buf, sizeof buf, spec, v);
            if (n < 0) n = 0;
            if (size_t(n) >= sizeof buf) n = int(sizeof buf) - 1;
            out.append(buf, size_t(n));
            break; }
        case 'n': { uint32_t p = next(); if (p) mem.w32(p, uint32_t(out.size())); break; }
        default: out.push_back('%'); out.push_back(conv); break;
        }
    }
    return out;
}

inline int Guest::store(const std::string& s, uint32_t out_ptr, int cap, bool append_nul) {
    int n = int(s.size());
    if (cap != 0) {
        // cap < 0 is an unbounded buffer: every byte fits, plus the terminator.
        int room = cap < 0 ? n : (append_nul ? cap - 1 : cap);
        if (room < 0) room = 0;
        int put = n < room ? n : room;
        if (put > 0) mem.write_bytes(out_ptr, s.data(), uint32_t(put));
        if (append_nul) mem.w8(out_ptr + uint32_t(put), 0);
    }
    return n;
}

inline void Guest::run_atexit(Cpu& c) {
    while (!atexit_fns.empty()) {
        uint32_t fn = atexit_fns.back(); atexit_fns.pop_back();
        if (fn) c.call(fn, {});
    }
}
inline void Guest::do_exit(Cpu& c, uint32_t code) {
    try { run_atexit(c); } catch (...) { c.exited = true; c.exit_code = code; throw; }
    c.exited = true; c.exit_code = code;
}

// ---- registration ----
inline void register_owned_win32(Guest& g);  // x86_owned_win32.h
inline void register_qt_and_misc_routes(Guest& g);  // x86_qt_and_misc_routes.h
inline void register_k32_tail(Guest& g);  // x86_k32_tail.h
inline void register_u32_tail(Guest& g);  // x86_u32_tail.h
inline void register_dialog_headless(Guest& g);  // x86_dialog_headless.h
inline void register_d3dx_gaps(Guest& g);  // x86_d3dx_gaps.h
inline void register_atl_registrar(Guest& g);  // x86_atl_registrar.h
inline void register_sweep3_routes(Guest& g);  // x86_sweep3_routes.h
inline void register_wave4_routes(Guest& g);  // x86_wave4_routes.h
inline void register_msvcrt_ext_routes(Guest& g);  // x86_msvcrt_ext.h
namespace qtmisc { inline void record_jump(const Guest& g, uint32_t buf, uint32_t esp, uint32_t eip, size_t depth); }
inline void register_wave5_routes(Guest& g);  // x86_wave5_routes.h
inline void register_msvcrt_ext2_routes(Guest& g);  // x86_msvcrt_ext2.h
inline std::optional<int32_t> msvcrt_ext2_read(Guest& g, Cpu& c, int32_t fd, uint32_t buf, uint32_t count);  // x86_msvcrt_ext2.h
inline std::optional<int32_t> msvcrt_ext2_write(Guest& g, Cpu& c, int32_t fd, uint32_t buf, uint32_t count);  // x86_msvcrt_ext2.h
inline std::optional<int32_t> msvcrt_ext2_close(Guest& g, Cpu& c, int32_t fd);  // x86_msvcrt_ext2.h
inline std::optional<int64_t> msvcrt_ext2_filelength(Guest& g, int32_t fd);  // x86_msvcrt_ext2.h
inline void register_iocp_desktop_routes(Guest& g);  // x86_iocp_desktop.h
inline void register_wave6_routes(Guest& g);  // x86_wave6_routes.h
inline void register_wave6_media_routes(Guest& g);  // x86_wave6_media_routes.h
inline void register_msvcrt_ext3_routes(Guest& g);  // x86_msvcrt_ext3.h
inline void register_msvcrt_ext4_routes(Guest& g);  // x86_msvcrt_ext4.h
inline void register_wave8_routes(Guest& g);  // x86_wave8_routes.h
inline void register_wave9_routes(Guest& g);  // x86_wave9_routes.h
inline void register_ddraw_routes(Guest& g);  // x86_ddraw.h
inline void register_wave10_routes(Guest& g);  // x86_wave10_routes.h
inline void register_wave11_routes(Guest& g);  // x86_wave11_routes.h
inline void register_steam2_routes(Guest& g);  // x86_steam2_routes.h
inline void register_wave12_routes(Guest& g);  // x86_wave12_routes.h
inline void register_wave13_routes(Guest& g);  // x86_wave13_routes.h
inline void register_donor_deps_routes(Guest& g);  // x86_donor_deps_routes.h
inline void register_wave14_routes(Guest& g);  // x86_wave14_routes.h
inline void register_wave15_routes(Guest& g);  // x86_wave15_routes.h
inline void register_wave16_routes(Guest& g);  // x86_wave16_routes.h
inline void register_ui_shell_routes(Guest& g);  // x86_ui_shell_routes.h
inline void register_dep_nt_routes(Guest& g);  // x86_dep_nt_routes.h

inline void Guest::register_all() {
    reg.map.clear();
    reg.ordinals.clear();
    register_win32(reg, host);  // the stage-1 allowlist stays the base surface
    host.sync_wait_multiple_fn = [this](Cpu& c, uint32_t count, uint32_t handles, bool wait_all, uint32_t timeout, bool allow_empty) {
        return sync_wait_multiple(c, count, handles, wait_all, timeout, allow_empty);
    };
    host.park_worker_fn = [this](const char* what) { park_unsatisfiable_worker(what); };
    host.drain_apcs_fn = [this](Cpu& c) { return drain_apcs(c); };
    host.sync_validate_handles_fn = [this](Cpu& c, uint32_t count, uint32_t handles, bool wait_all) {
        return sync_wait_multiple(c, count, handles, wait_all, 0, true, true);
    };
    host.thread_exists = [this](uint32_t id) { for (const auto& t : thread_ids) if (t.second == id) return true; return false; };  // PostThreadMessage targets
    register_xinput(reg, host);
    register_dinput8(reg, host);
    register_gl(reg, host);
    register_d3d9(reg, host);
    register_d3d8(reg, host);
    register_d3d11(reg, host);
    host.dsound_event=[this](uint32_t token)->uintptr_t {
        auto handle=sync_handles.find(token);if(handle==sync_handles.end())return 0;
        auto object=sync_objects.find(handle->second);if(object==sync_objects.end()||object->second.kind!=SyncKind::Event)return 0;
        return object->second.native_event;
    };
    register_dsound(reg, host);
    register_x3daudio(reg);
    xact::register_engine_com(host.com);
    dxdiag::register_com(host.com, [this](uint32_t bytes) { return heap.try_alloc(bytes); });  // DxDiag stand-in, see x86_dxdiag.h
    xaudio2::register_com(host.com);
    register_ws2(reg, host);
    register_castle_and_sys(*this);
    // GDI handles are guest tokens, never native pointers. DIB pixels live in
    // interpreter memory; blits, DIB transfers and text draw only into a memory
    // DC's bitmap. Window DC presentation has no host backend and fails closed.
    auto gdi_handle = [this]() { return 0x72000000u + ++gdi_serial; };
    // The stock objects a DC starts with (1x1 bitmap, white brush, black pen, system font).
    auto stock_gdi = [this]() {
        if(!gdi_objects.count(0x73000001u)){uint32_t bits=heap.alloc(4);mem.w32(bits,0);gdi_objects[0x73000001u]=GdiObject{1,1,1,bits,32,0,true,true};}
        if(!gdi_objects.count(0x73001000u))gdi_objects[0x73001000u]=GdiObject{2,0,0,0,0,0x00ffffffu,true,true};
        if(!gdi_objects.count(0x7300100du))gdi_objects[0x7300100du]=GdiObject{3,0,0,0,0,0,true,true};
        if(!gdi_objects.count(0x73001007u))gdi_objects[0x73001007u]=GdiObject{4,0,0,0,0,0,true,true};
    };
    auto make_bitmap = [this, gdi_handle](uint32_t w, uint32_t h, uint32_t bpp, bool top_down) -> uint32_t {
        // Rows are DWORD aligned, ((w * bpp + 31) / 32) * 4 bytes, as CreateDIBSection and GetObject report them.
        if (!w || !h || w > 16384 || h > 16384 || !(bpp == 1 || bpp == 4 || bpp == 8 || bpp == 16 || bpp == 24 || bpp == 32)) { set_last_error(87); return 0; }
        const uint32_t pitch = uint32_t(((uint64_t(w) * bpp + 31) / 32) * 4);
        if (uint64_t(pitch) * h > 0x4000000u) { set_last_error(87); return 0; }
        uint32_t handle = gdi_handle(), bits = heap.alloc(pitch * h);
        std::vector<uint8_t> zero(size_t(pitch) * h, 0); mem.write_bytes(bits, zero.data(), uint32_t(zero.size()));
        gdi_objects[handle] = GdiObject{1, w, h, bits, bpp, 0, top_down, false, pitch}; return handle;
    };
    reg.add("gdi32.dll", "GetDeviceCaps", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        if(!gdi_dcs.count(c.arg(0))&&!host.dc_handles.count(c.arg(0))){set_last_error(6);return 0;}
        int index=int32_t(c.arg(1)), value=0;
        if(index==8||index==10) { if(host.system_metrics&&host.system_metrics(index==8?0:1,value))return uint32_t(value); set_last_error(120);return 0; }
        switch(index) { case 12:return 32; case 14:return 1; case 88: case 90:return 96; case 116:return 60; case 38:return 0; default:set_last_error(120);return 0; }
    });
    reg.add("gdi32.dll", "CreateCompatibleDC", Conv::Stdcall, 1, [this,gdi_handle,stock_gdi](Cpu& c) -> uint32_t { if(c.arg(0)&&!gdi_dcs.count(c.arg(0))&&!host.dc_handles.count(c.arg(0))){set_last_error(6);return 0;}uint32_t h=gdi_handle();stock_gdi();GdiDc dc{};dc.bitmap=0x73000001u;dc.brush=0x73001000u;dc.pen=0x73001007u;dc.font=0x7300100du;gdi_dcs[h]=dc;return h; });
    reg.add("gdi32.dll", "DeleteDC", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t { auto d=gdi_dcs.find(c.arg(0));if(d!=gdi_dcs.end()&&d->second.window){set_last_error(6);return 0;}return gdi_dcs.erase(c.arg(0))?1u:(set_last_error(6),0u); });
    reg.add("gdi32.dll", "CreateCompatibleBitmap", Conv::Stdcall, 3, [this,make_bitmap](Cpu& c) -> uint32_t { return make_bitmap(c.arg(1),c.arg(2),32,true); });
    reg.add("gdi32.dll", "CreateBitmap", Conv::Stdcall, 5, [this,gdi_handle](Cpu& c) -> uint32_t {
        uint32_t w=c.arg(0), h=c.arg(1), planes=c.arg(2), bpp=c.arg(3);
        if (!w || !h || w>16384 || h>16384 || planes!=1 || !(bpp==1 || bpp==4 || bpp==8 || bpp==16 || bpp==24 || bpp==32) || uint64_t(w)*bpp>0x7ffffff0u) { set_last_error(87); return 0; }
        uint32_t pitch=uint32_t(((uint64_t(w)*bpp+15)/16)*2);  // CreateBitmap scanlines are WORD aligned
        if (uint64_t(pitch)*h>0x4000000u) { set_last_error(87); return 0; }
        uint32_t handle=gdi_handle(), bits=heap.alloc(pitch*h);
        std::vector<uint8_t> zero(size_t(pitch)*h,0); mem.write_bytes(bits,zero.data(),uint32_t(zero.size()));
        if (c.arg(4)) mem.write_bytes(bits,c.mem.read_bytes(c.arg(4),uint32_t(zero.size())).data(),uint32_t(zero.size()));
        gdi_objects[handle]=GdiObject{1,w,h,bits,bpp,0,false,false,pitch}; return handle;
    });
    reg.add("gdi32.dll", "CreateDIBSection", Conv::Stdcall, 6, [this,make_bitmap](Cpu& c) -> uint32_t {
        uint32_t info=c.arg(1); if(!info||c.arg(2)>1||c.arg(4)){set_last_error(c.arg(4)?50:87);return 0;}
        uint32_t w=c.mem.r32(info+4), raw_h=c.mem.r32(info+8), planes=c.mem.r(info+12,2), bpp=c.mem.r(info+14,2), compression=c.mem.r32(info+16);
        int32_t signed_h=int32_t(raw_h);if(!planes||(compression!=0&&compression!=3)||!(bpp==1||bpp==4||bpp==8||bpp==16||bpp==24||bpp==32)){set_last_error(87);return 0;}
        // BI_BITFIELDS: 32bpp takes the 888 masks; 16bpp takes its own, each contiguous, within 16 bits and
        // disjoint, as parse_dib checks them. The masks are stored on the object after it is made.
        uint32_t masks[3]={0, 0, 0};
        if (compression==3) {
            for (uint32_t k=0;k<3;++k) masks[k]=c.mem.r32(info+40+4*k);
            auto contiguous=[](uint32_t m)->bool { if(!m) return false; while(!(m&1u)) m>>=1; return (m&(m+1u))==0; };
            const bool valid = bpp==32 ? (masks[0]==0x00ff0000u && masks[1]==0x0000ff00u && masks[2]==0x000000ffu)
                : (bpp==16 && !((masks[0]|masks[1]|masks[2])&~0xffffu) && contiguous(masks[0]) && contiguous(masks[1]) && contiguous(masks[2]) &&
                   !(masks[0]&masks[1]) && !(masks[0]&masks[2]) && !(masks[1]&masks[2]));
            if (!valid) { set_last_error(87); return 0; }
        }
        // <=8bpp: the color table follows the header. biClrUsed above 1 << bpp is clamped to it, as Wine 11 does;
        // 0 also means 1 << bpp. DIB_PAL_COLORS entries are 16-bit palette indices. The table must be readable.
        if (bpp <= 8) {
            const uint32_t header_size = c.mem.r32(info), max_entries = 1u << bpp, used = c.mem.r32(info+32), entries = used && used < max_entries ? used : max_entries, entry_size = c.arg(2) ? 2u : 4u;
            if (header_size < 40 || uint64_t(info) + header_size + uint64_t(entries) * entry_size > 0x100000000ull || !c.mem.range_accessible(info+header_size, entries*entry_size, PROT_R)) { set_last_error(87); return 0; }
        }
        uint32_t h=make_bitmap(w,uint32_t(signed_h<0?-int64_t(signed_h):signed_h),bpp,signed_h<0);
        if (h && compression==3) for (uint32_t k=0;k<3;++k) gdi_objects[h].masks[k]=masks[k];
        if(h&&c.arg(3)) c.mem.w32(c.arg(3),gdi_objects[h].bits);
        return h;
    });
    reg.add("gdi32.dll", "DeleteObject", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t { auto i=gdi_objects.find(c.arg(0));if(i==gdi_objects.end()){set_last_error(6);return 0;}if(i->second.stock)return 1;for(auto& d:gdi_dcs)if(d.second.bitmap==c.arg(0)||d.second.brush==c.arg(0)||d.second.pen==c.arg(0)||d.second.font==c.arg(0)){set_last_error(170);return 0;}if(i->second.bits)heap.release(i->second.bits);gdi_objects.erase(i);return 1; });
    reg.add("gdi32.dll", "SelectObject", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t { auto d=gdi_dcs.find(c.arg(0));auto o=gdi_objects.find(c.arg(1));if(d==gdi_dcs.end()||o==gdi_objects.end()){set_last_error(6);return 0;}if(o->second.kind==1&&d->second.window){set_last_error(6);return 0;}if(o->second.kind==1){uint32_t old=d->second.bitmap;d->second.bitmap=c.arg(1);return old;}if(o->second.kind==2){uint32_t old=d->second.brush;d->second.brush=c.arg(1);return old;}if(o->second.kind==4){uint32_t old=d->second.pen;d->second.pen=c.arg(1);return old;}if(o->second.kind==3){uint32_t old=d->second.font;d->second.font=c.arg(1);return old;}set_last_error(6);return 0; });
    // A font cell is height x width pixels; 0 (and the stock fonts) fall back to a 16 pixel, half-width, normal weight "System" font.
    auto resolve_font=[](GdiObject f)->GdiObject {
        if(!f.height){f.height=16;}
        if(!f.width){f.width=std::max(1u,f.height/2);}
        if(!f.weight){f.weight=400;}
        if(!f.lf_height){f.lf_height=int32_t(f.height);}
        if(f.face.empty()){f.face=u"System";}
        return f;
    };
    auto get_object=[this,resolve_font](Cpu& c,bool wide)->uint32_t {
        auto i=gdi_objects.find(c.arg(0));if(i==gdi_objects.end())return 0;
        auto& o=i->second;uint32_t size=o.kind==1?24u:o.kind==2?12u:o.kind==3?(wide?92u:60u):0u;
        if(!size)return 0;
        uint32_t p=c.arg(2);if(!p)return size;
        int32_t req=int32_t(c.arg(1));if(req<=0)return 0;
        uint32_t copy_n=o.kind==3?std::min<uint32_t>(uint32_t(req),size):size;
        if(o.kind!=3&&uint32_t(req)<size)return 0;
        if(uint64_t(p)+copy_n>0x100000000ull||!c.mem.range_accessible(p,copy_n,PROT_W)){set_last_error(87);return 0;}
        if(o.kind==1){
            c.mem.w32(p,0);c.mem.w32(p+4,o.width);c.mem.w32(p+8,o.height);c.mem.w32(p+12,o.pitch?o.pitch:o.width*4);c.mem.w(p+16,1,2);c.mem.w(p+18,uint16_t(o.bpp),2);c.mem.w32(p+20,o.bits);
        }else if(o.kind==3){
            GdiObject f=o.stock?resolve_font(o):o;
            uint8_t buf[92]{};
            auto w32=[&](size_t off,uint32_t v){std::memcpy(buf+off,&v,4);};
            auto w16=[&](size_t off,uint16_t v){std::memcpy(buf+off,&v,2);};
            w32(0,uint32_t(f.lf_height));w32(4,uint32_t(o.stock?int32_t(f.width):f.lf_width));w32(8,uint32_t(f.escapement));w32(12,uint32_t(f.orientation));w32(16,f.weight);
            buf[20]=f.italic?1:0;buf[21]=f.underline?1:0;buf[22]=f.strikeout?1:0;buf[23]=uint8_t(f.charset);
            buf[24]=uint8_t(f.out_precision);buf[25]=uint8_t(f.clip_precision);buf[26]=uint8_t(f.quality);buf[27]=uint8_t(f.pitch_family);
            for(size_t k=0;k<f.face.size()&&k<31;++k){if(wide)w16(28+k*2,uint16_t(f.face[k]));else buf[28+k]=f.face[k]<0x100?uint8_t(f.face[k]):uint8_t('?');}
            c.mem.write_bytes(p,buf,copy_n);
        }else{
            c.mem.w32(p,0);c.mem.w32(p+4,o.color);c.mem.w32(p+8,0);
        }
        return copy_n;
    };
    reg.add("gdi32.dll", "GetObjectA", Conv::Stdcall, 3, [get_object](Cpu& c){return get_object(c,false);});
    reg.add("gdi32.dll", "GetObjectW", Conv::Stdcall, 3, [get_object](Cpu& c){return get_object(c,true);});
    reg.add("gdi32.dll", "GetDIBits", Conv::Stdcall, 7, [this](Cpu& c) -> uint32_t {
        auto i=gdi_objects.find(c.arg(1)); uint32_t info=c.arg(5), bits=c.arg(4), start=c.arg(2), lines=c.arg(3);
        if (i==gdi_objects.end() || i->second.kind!=1 || !info || c.arg(6)>1 || start>i->second.height) { set_last_error(87); return 0; }
        auto& o=i->second; if (start+lines>o.height) lines=o.height-start;
        uint32_t requested_bpp=c.mem.r(info+14,2), requested_compression=c.mem.r32(info+16);
        // biBitCount 0 asks for the object's own format: 16 and 32bpp report BI_BITFIELDS, the rest BI_RGB.
        // An explicit BI_BITFIELDS requery keeps the masks.
        const bool bitfields=requested_bpp ? requested_compression==3 : (o.bpp==16||o.bpp==32);
        c.mem.w32(info+4,o.width); c.mem.w32(info+8,o.top_down?-int32_t(o.height):int32_t(o.height)); c.mem.w(info+12,1,2); c.mem.w(info+14,uint16_t(requested_bpp?requested_bpp:o.bpp),2); c.mem.w32(info+16,bitfields?3:0);
        if (!bits || !lines) {
            if (bitfields && (o.bpp==16||o.bpp==32)) {  // 32bpp is always 888; 16bpp reports the object's masks
                const uint32_t fixed32[3]={0x00ff0000u,0x0000ff00u,0x000000ffu};
                for (uint32_t k=0;k<3;++k) c.mem.w32(info+40+4*k, o.bpp==16 ? o.masks[k] : fixed32[k]);
            }
            return lines;
        }
        if (o.bpp!=32 || requested_bpp!=32) { set_last_error(87); return 0; }
        for (uint32_t y=0;y<lines;++y) { uint32_t src=o.bits+(o.top_down?start+y:o.height-1-start-y)*o.pitch; c.mem.write_bytes(bits+y*o.width*4,c.mem.read_bytes(src,o.width*4).data(),o.width*4); }
        return lines;
    });
    reg.add("user32.dll", "CreateIconIndirect", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        uint32_t info=c.arg(0); if (!info) { set_last_error(87); return 0; }
        uint32_t mask=c.mem.r32(info+12), color=c.mem.r32(info+16);
        if (!gdi_objects.count(mask) || !gdi_objects.count(color)) { set_last_error(87); return 0; }
        return 0x74000000u+(++gdi_serial);
    });
    reg.add("user32.dll", "CopyImage", Conv::Stdcall, 5, [this](Cpu& c) -> uint32_t {
        if (!c.arg(0) || (c.arg(1)!=1 && c.arg(1)!=2)) { set_last_error(87); return 0; }
        return 0x74000000u+(++gdi_serial);
    });
    reg.add("user32.dll", "DestroyIcon", Conv::Stdcall, 1, [](Cpu& c) -> uint32_t { return c.arg(0)?1u:0u; });
    reg.add("user32.dll", "SystemParametersInfoW", Conv::Stdcall, 4, [this](Cpu& c) -> uint32_t {
        if (c.arg(0)!=0x30 || !c.arg(2)) { set_last_error(120); return 0; }
        c.mem.w32(c.arg(2),0); c.mem.w32(c.arg(2)+4,0); c.mem.w32(c.arg(2)+8,1280); c.mem.w32(c.arg(2)+12,720); return 1;
    });
    reg.add("user32.dll", "RegisterWindowMessageA", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        std::string name=str(c.arg(0)); uint32_t hash=2166136261u;
        for (unsigned char ch:name) hash=(hash^ch)*16777619u;
        return 0xc000u+(hash&0x3fffu);
    });
    reg.add("kernel32.dll", "SetThreadExecutionState", Conv::Stdcall, 1, [](Cpu& c) -> uint32_t { return c.arg(0); });
    reg.add("user32.dll", "ToUnicode", Conv::Stdcall, 6, [](Cpu&) -> uint32_t { return 0; });
    reg.add("kernel32.dll", "VerSetConditionMask", Conv::Stdcall, 4, [](Cpu& c) -> uint32_t {
        uint64_t mask=uint64_t(c.arg(0))|(uint64_t(c.arg(1))<<32); uint32_t types=c.arg(2); uint8_t condition=uint8_t(c.arg(3))&7;
        for (unsigned bit=0;bit<22;++bit) if (types&(1u<<bit)) {
            uint64_t field=uint64_t(7)<<(bit*3);
            mask=(mask&~field)|(uint64_t(condition)<<(bit*3));
        }
        c.reg[EDX]=uint32_t(mask>>32); return uint32_t(mask);
    });
    auto verify_version_info=[this](Cpu& c)->uint32_t {
        uint32_t p=c.arg(0),types=c.arg(1);
        uint64_t conditions=uint64_t(c.arg(2))|(uint64_t(c.arg(3))<<32);
        if(!p || !types){set_last_error(87);return 0;}
        uint32_t size=mem.r32(p);
        bool wide=size>=284;
        if(!wide && size<156){set_last_error(87);return 0;}
        auto check=[&](unsigned bit,uint32_t actual,uint32_t requested,bool flags=false)->bool {
            if(!(types&(1u<<bit)))return true;
            uint32_t condition=uint32_t((conditions>>(bit*3))&7);
            switch(condition){
            case 1:return actual==requested;
            case 2:return actual>requested;
            case 3:return actual>=requested;
            case 4:return actual<requested;
            case 5:return actual<=requested;
            case 6:return flags?(actual&requested)==requested:false;
            case 7:return flags?(actual&requested)!=0:false;
            default:return false;
            }
        };
        uint32_t major=mem.r32(p+4),minor=mem.r32(p+8),build=mem.r32(p+12),platform=mem.r32(p+16);
        uint32_t spminor=mem.r(p+(wide?278:150),2),spmajor=mem.r(p+(wide?276:148),2);
        uint32_t suite=mem.r(p+(wide?280:152),2),product=mem.r8(p+(wide?282:154));
        bool matches=check(0,0,minor)&&check(1,10,major)&&check(2,19045,build)&&check(3,2,platform)&&
            check(4,0,spminor)&&check(5,0,spmajor)&&check(6,0,suite,true)&&
            check(7,1,product)&&check(8,0,mem.r8(p+(wide?283:155)));
        if(!matches){set_last_error(1150);return 0;}
        return 1;
    };
    reg.add("kernel32.dll", "VerifyVersionInfoA", Conv::Stdcall, 4, verify_version_info);
    reg.add("kernel32.dll", "VerifyVersionInfoW", Conv::Stdcall, 4, verify_version_info);
    reg.add("gdi32.dll", "GetStockObject", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t { int32_t n=int32_t(c.arg(0));if(!(n>=0&&n<=8)&&!(n>=10&&n<=14)&&n!=16&&n!=17)return 0;uint32_t h=0x73001000u+uint32_t(n);if(!gdi_objects.count(h)){uint32_t kind=n<=5?2u:n<=8?4u:3u,color=n==0?0x00ffffffu:n==4||n==7?0u:0u;gdi_objects[h]=GdiObject{kind,0,0,0,0,color,true,true};}return h; });
    reg.add("gdi32.dll", "CreateSolidBrush", Conv::Stdcall, 1, [this,gdi_handle](Cpu& c) -> uint32_t { uint32_t h=gdi_handle();gdi_objects[h]=GdiObject{2,0,0,0,0,c.arg(0),true};return h; });
    reg.add("gdi32.dll", "CreatePen", Conv::Stdcall, 3, [this,gdi_handle](Cpu& c) -> uint32_t { uint32_t h=gdi_handle();gdi_objects[h]=GdiObject{4,0,0,0,0,c.arg(2),true};return h; });
    reg.add("gdi32.dll", "SetBkMode", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t { auto d=gdi_dcs.find(c.arg(0));if(d==gdi_dcs.end()){set_last_error(6);return 0;}int old=d->second.bk_mode;d->second.bk_mode=int32_t(c.arg(1));return uint32_t(old); });
    reg.add("gdi32.dll", "SetTextColor", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t { auto d=gdi_dcs.find(c.arg(0));if(d==gdi_dcs.end()){set_last_error(6);return 0xffffffffu;}uint32_t old=d->second.text_color;d->second.text_color=c.arg(1);return old; });
    reg.add("gdi32.dll", "SetBkColor", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t { auto d=gdi_dcs.find(c.arg(0));if(d==gdi_dcs.end()){set_last_error(6);return 0xffffffffu;}uint32_t old=d->second.bk_color;d->second.bk_color=c.arg(1);return old; });
    reg.add("gdi32.dll", "GdiFlush", Conv::Stdcall, 0, [](Cpu&) -> uint32_t { return 1; });
    // A window DC from GetDC takes the same GDI state calls as a memory DC: it gets a gdi_dcs
    // entry with the stock brush, pen and font, and no bitmap, so a blit into it still fails
    // closed (120). ReleaseDC erases the entry. BeginPaint is GetDC plus a PAINTSTRUCT and EndPaint is ReleaseDC of its hdc.
    {
        auto& getdc=reg.map.at({"user32.dll","getdc"});
        getdc.fn=[this,stock_gdi,inner=getdc.fn](Cpu& c)->uint32_t{uint32_t dc=inner(c);if(dc){stock_gdi();GdiDc window{};window.brush=0x73001000u;window.pen=0x73001007u;window.font=0x7300100du;window.hwnd=c.arg(0);window.window=true;gdi_dcs[dc]=window;}return dc;};
        auto& releasedc=reg.map.at({"user32.dll","releasedc"});
        releasedc.fn=[this,inner=releasedc.fn](Cpu& c)->uint32_t{uint32_t dc=c.arg(1);uint32_t ok=inner(c);if(ok)gdi_dcs.erase(dc);return ok;};
        if(auto dw=reg.map.find({"user32.dll","destroywindow"});dw!=reg.map.end()){
            dw->second.fn=[this,inner=dw->second.fn](Cpu& c)->uint32_t{
                uint32_t hwnd=c.arg(0); uint32_t ok=inner(c);
                if(ok){
                    for(auto it=gdi_dcs.begin();it!=gdi_dcs.end();){
                        if(it->second.window&&it->second.hwnd==hwnd){host.dc_handles.erase(it->first);it=gdi_dcs.erase(it);}
                        else ++it;
                    }
                }
                return ok;
            };
        }
        reg.add("user32.dll", "BeginPaint", Conv::Stdcall, 2, [this,get_window_dc=getdc.fn](Cpu& c) -> uint32_t {
            const uint32_t ps=c.arg(1); auto w=host.window_handles.find(c.arg(0));
            if(w==host.window_handles.end()){set_last_error(1400);return 0;}
            if(!ps||uint64_t(ps)+64>0x100000000ull||!c.mem.range_accessible(ps,64,PROT_W)){set_last_error(87);return 0;}
            Host::WindowCall q{}; q.name="GetClientRect"; q.args[0]=w->second; q.output.resize(16); if(host.window_call)host.window_call(q);
            if(!q.supported||!q.result||q.output.size()<16){set_last_error(!q.supported?120:1400);return 0;}
            int32_t rect[4]; std::memcpy(rect,q.output.data(),16);
            const uint32_t dc=get_window_dc(c); if(!dc)return 0;
            c.mem.write_bytes(ps,std::vector<uint8_t>(64,0).data(),64);
            c.mem.w32(ps,dc);c.mem.w32(ps+4,1);c.mem.w32(ps+16,uint32_t(rect[2]-rect[0]));c.mem.w32(ps+20,uint32_t(rect[3]-rect[1]));  // fErase; rcPaint = client area at 0,0
            return dc;
        });
        reg.add("user32.dll", "EndPaint", Conv::Stdcall, 2, [this,release_window_dc=releasedc.fn](Cpu& c) -> uint32_t {
            const uint32_t ps=c.arg(1);
            if(!host.window_handles.count(c.arg(0))){set_last_error(1400);return 0;}
            if(!ps||uint64_t(ps)+4>0x100000000ull||!c.mem.range_accessible(ps,4,PROT_R)){set_last_error(87);return 0;}
            const uint32_t dc=c.mem.r32(ps); auto d=gdi_dcs.find(dc);
            if(d==gdi_dcs.end()||!d->second.window||d->second.hwnd!=c.arg(0)){set_last_error(6);return 0;}
            const uint32_t slot=c.reg[ESP]+8,saved=c.mem.r32(slot); c.mem.w32(slot,dc);  // ReleaseDC(hwnd, hdc) reads its DC from argument 1
            const uint32_t ok=release_window_dc(c); c.mem.w32(slot,saved);
            return ok?1u:0u;
        });
    }
    auto blit=[this](Cpu& c,bool stretch)->uint32_t { uint32_t dst=c.arg(0),src=c.arg(5);auto d=gdi_dcs.find(dst),s=gdi_dcs.find(src);if(d==gdi_dcs.end()||s==gdi_dcs.end()||!d->second.bitmap||!s->second.bitmap||c.arg(stretch?10:8)!=0x00cc0020u){set_last_error(120);return 0;}auto& db=gdi_objects[d->second.bitmap];auto& sb=gdi_objects[s->second.bitmap];if(db.bpp!=32||sb.bpp!=32){set_last_error(120);return 0;}int32_t x=int32_t(c.arg(1)),y=int32_t(c.arg(2)),w=int32_t(c.arg(3)),h=int32_t(c.arg(4)),sx=int32_t(c.arg(6)),sy=int32_t(c.arg(7)),sw=stretch?int32_t(c.arg(8)):w,sh=stretch?int32_t(c.arg(9)):h;if(w<=0||h<=0||sw<=0||sh<=0||w>16384||h>16384||sw>16384||sh>16384){set_last_error(87);return 0;}std::vector<std::pair<uint32_t,uint32_t>> writes;writes.reserve(size_t(w)*h);for(int32_t yy=0;yy<h;++yy)for(int32_t xx=0;xx<w;++xx){int32_t dx=x+xx,dy=y+yy,px=sx+xx*sw/w,py=sy+yy*sh/h;if(dx<0||dy<0||px<0||py<0||uint32_t(dx)>=db.width||uint32_t(dy)>=db.height||uint32_t(px)>=sb.width||uint32_t(py)>=sb.height)continue;uint32_t dr=db.bits+((db.top_down?uint32_t(dy):db.height-1-uint32_t(dy))*db.width+uint32_t(dx))*4,sr=sb.bits+((sb.top_down?uint32_t(py):sb.height-1-uint32_t(py))*sb.width+uint32_t(px))*4;writes.push_back({dr,c.mem.r32(sr)});}for(auto& wr:writes)c.mem.w32(wr.first,wr.second);  /* GDI copies are memmove-like: read every source pixel before writing */return 1;};
    reg.add("gdi32.dll", "BitBlt", Conv::Stdcall, 9, [blit](Cpu& c){return blit(c,false);});
    reg.add("gdi32.dll", "StretchBlt", Conv::Stdcall, 11, [blit](Cpu& c){return blit(c,true);});
    // DIB transfer: a guest BITMAPINFO plus bits into the 32bpp bitmap selected in a memory DC (a window DC
    // has no surface and fails closed with 120). 32bpp BI_RGB pixels copy raw; other depths convert to 0x00RRGGBB.
    struct Dib { uint32_t w=0,h=0,bpp=0,stride=0,colors=0,palette=0,masks[3]{0,0,0}; bool top_down=false,bitfields=false; };
    auto parse_dib=[this](Cpu& c,uint32_t info,uint32_t usage,Dib& d)->bool {
        if(!info||usage>2||uint64_t(info)+40>0x100000000ull||!c.mem.range_accessible(info,40,PROT_R)){set_last_error(87);return false;}
        uint32_t size=c.mem.r32(info),comp=c.mem.r32(info+16),used=c.mem.r32(info+32),bpp=c.mem.r(info+14,2);
        int64_t w=int32_t(c.mem.r32(info+4)),h=int32_t(c.mem.r32(info+8));
        if(size<40||size>0x10000u||c.mem.r(info+12,2)!=1||(comp!=0&&comp!=3)||w<=0||w>16384||h==0||h>16384||h<-16384||
           !(bpp==8||bpp==16||bpp==24||bpp==32)||(comp==3&&bpp!=16&&bpp!=32)||uint64_t(info)+size>0x100000000ull||!c.mem.range_accessible(info,size,PROT_R)){set_last_error(87);return false;}
        d.w=uint32_t(w);d.h=uint32_t(h<0?-h:h);d.top_down=h<0;d.bpp=bpp;d.bitfields=comp==3;d.stride=uint32_t(((uint64_t(d.w)*bpp+31)/32)*4);
        if(d.bitfields){
            if(uint64_t(info)+52>0x100000000ull||!c.mem.range_accessible(info+40,12,PROT_R)){set_last_error(87);return false;}
            const uint32_t depth_mask=bpp==16?0xffffu:0xffffffffu;
            for(uint32_t k=0;k<3;++k)d.masks[k]=c.mem.r32(info+40+4*k);
            auto valid_mask=[&](uint32_t m)->bool {
                if(!m)return true;
                if(m&~depth_mask)return false;
                uint64_t shifted=m; while(!(shifted&1u))shifted>>=1;
                return (shifted&(shifted+1u))==0;
            };
            if(!(d.masks[0]|d.masks[1]|d.masks[2])||(d.masks[0]&d.masks[1])||(d.masks[0]&d.masks[2])||(d.masks[1]&d.masks[2])||
               !valid_mask(d.masks[0])||!valid_mask(d.masks[1])||!valid_mask(d.masks[2])){set_last_error(87);return false;}
        }else{
            const uint32_t plain16[3]={0x7c00u,0x03e0u,0x001fu},plain32[3]={0x00ff0000u,0x0000ff00u,0x000000ffu};
            for(uint32_t k=0;k<3;++k)d.masks[k]=bpp==16?plain16[k]:plain32[k];
        }
        if(bpp==8){
            if(usage!=0){set_last_error(120);return false;}  // DIB_PAL_COLORS needs a palette this surface does not model
            d.colors=used?used:256;
            const uint64_t pal_start=uint64_t(info)+size,pal_bytes=uint64_t(d.colors)*4;
            if(d.colors>256||pal_start+pal_bytes>0x100000000ull||!c.mem.range_accessible(uint32_t(pal_start),uint32_t(pal_bytes),PROT_R)){set_last_error(87);return false;}
            d.palette=uint32_t(pal_start);
        }
        return true;
    };
    auto dib_pixel=[](Cpu& c,const Dib& d,uint32_t row,uint32_t x)->uint32_t {
        if(d.bpp==8){uint32_t i=c.mem.r8(row+x);return i<d.colors?c.mem.r32(d.palette+i*4)&0x00ffffffu:0u;}
        if(d.bpp==24){uint32_t a=row+x*3;return (uint32_t(c.mem.r8(a+2))<<16)|(uint32_t(c.mem.r8(a+1))<<8)|c.mem.r8(a);}
        uint32_t px=d.bpp==16?c.mem.r(row+x*2,2):c.mem.r32(row+x*4);
        if(d.bpp==32&&!d.bitfields)return px;
        auto chan=[](uint32_t v,uint32_t mask)->uint32_t{
            if(!mask){return 0;}
            unsigned s=0; while(!((mask>>s)&1u))++s;
            uint64_t top=mask>>s; return uint32_t((uint64_t((v&mask)>>s)*255+top/2)/top);
        };
        return (chan(px,d.masks[0])<<16)|(chan(px,d.masks[1])<<8)|chan(px,d.masks[2]);
    };
    auto dib_target=[this](uint32_t dc)->GdiObject* {
        auto d=gdi_dcs.find(dc); if(d==gdi_dcs.end()){set_last_error(6);return nullptr;}
        auto o=gdi_objects.find(d->second.bitmap);
        if(o==gdi_objects.end()||o->second.kind!=1||!o->second.bits||o->second.bpp!=32){set_last_error(120);return nullptr;}
        return &o->second;
    };
    auto put_pixel=[](Cpu& c,const GdiObject& o,int64_t x,int64_t y,uint32_t px){
        uint32_t row=o.top_down?uint32_t(y):o.height-1-uint32_t(y);
        c.mem.w32(o.bits+row*(o.pitch?o.pitch:o.width*4)+uint32_t(x)*4,px);
    };
    // The source rectangle is in DIB scan coordinates: scan 0 is the bottom row of a bottom-up DIB and the top row of a top-down one.
    reg.add("gdi32.dll", "SetDIBitsToDevice", Conv::Stdcall, 12, [this,parse_dib,dib_pixel,dib_target,put_pixel](Cpu& c) -> uint32_t {
        GdiObject* t=dib_target(c.arg(0)); if(!t)return 0;
        const uint32_t bits=c.arg(9); if(!bits){set_last_error(87);return 0;}
        Dib d; if(!parse_dib(c,c.arg(10),c.arg(11),d))return 0;
        const int64_t xd=int32_t(c.arg(1)),yd=int32_t(c.arg(2)),cx=int32_t(c.arg(3)),cy=int32_t(c.arg(4)),xs=int32_t(c.arg(5)),ys=int32_t(c.arg(6));
        const uint32_t start=c.arg(7); uint32_t lines=c.arg(8);
        if(cx<0||cy<0||xs<0||ys<0||start>=d.h){set_last_error(87);return 0;}
        lines=std::min(lines,d.h-start); if(!lines)return 0;
        const uint64_t bits_bytes=uint64_t(lines)*d.stride;
        if(uint64_t(bits)+bits_bytes>0x100000000ull||!c.mem.range_accessible(bits,uint32_t(bits_bytes),PROT_R)){set_last_error(87);return 0;}
        const int64_t x0=std::max<int64_t>(0,-xd),x1=std::min<int64_t>(cx,int64_t(t->width)-xd),y0=std::max<int64_t>(0,-yd),y1=std::min<int64_t>(cy,int64_t(t->height)-yd);
        uint32_t copied=0;
        for(int64_t r=y0;r<y1;++r){
            const int64_t s=d.top_down?ys+r:ys+cy-1-r; if(s<start||s>=int64_t(start)+lines)continue;
            const uint32_t row=bits+uint32_t(s-start)*d.stride;
            bool wrote=false;
            for(int64_t x=x0;x<x1&&xs+x<d.w;++x){put_pixel(c,*t,xd+x,yd+r,dib_pixel(c,d,row,uint32_t(xs+x)));wrote=true;}
            if(wrote)++copied;
        }
        return copied;
    });
    // SRCCOPY, BLACKNESS and WHITENESS only; nearest-neighbour scaling, no mirrored (negative extent) copies.
    reg.add("gdi32.dll", "StretchDIBits", Conv::Stdcall, 13, [this,parse_dib,dib_pixel,dib_target,put_pixel](Cpu& c) -> uint32_t {
        GdiObject* t=dib_target(c.arg(0)); if(!t)return 0;
        const uint32_t rop=c.arg(12),bits=c.arg(9);
        if(rop!=0x00cc0020u&&rop!=0x00000042u&&rop!=0x00ff0062u){set_last_error(120);return 0xffffffffu;}
        if(!bits){set_last_error(87);return 0;}
        Dib d; if(!parse_dib(c,c.arg(10),c.arg(11),d))return 0;
        const int64_t xd=int32_t(c.arg(1)),yd=int32_t(c.arg(2)),wd=int32_t(c.arg(3)),hd=int32_t(c.arg(4)),xs=int32_t(c.arg(5)),ys=int32_t(c.arg(6)),ws=int32_t(c.arg(7)),hs=int32_t(c.arg(8));
        if(wd<0||hd<0||ws<0||hs<0){set_last_error(120);return 0xffffffffu;}
        const uint64_t bits_bytes=uint64_t(d.stride)*d.h;
        if(!wd||!hd||!ws||!hs||xs<0||ys<0||uint64_t(bits)+bits_bytes>0x100000000ull||!c.mem.range_accessible(bits,uint32_t(bits_bytes),PROT_R)){set_last_error(87);return 0;}
        const int64_t x0=std::max<int64_t>(0,-xd),x1=std::min<int64_t>(wd,int64_t(t->width)-xd),y0=std::max<int64_t>(0,-yd),y1=std::min<int64_t>(hd,int64_t(t->height)-yd);
        bool drew=false;
        for(int64_t r=y0;r<y1;++r){
            const int64_t off=r*hs/hd,s=d.top_down?ys+off:ys+hs-1-off;
            for(int64_t x=x0;x<x1;++x){
                if(rop!=0x00cc0020u){put_pixel(c,*t,xd+x,yd+r,rop==0x00ff0062u?0x00ffffffu:0u);drew=true;continue;}
                const int64_t sx=xs+x*ws/wd; if(s>=d.h||sx>=d.w)continue;
                put_pixel(c,*t,xd+x,yd+r,dib_pixel(c,d,bits+uint32_t(s)*d.stride,uint32_t(sx)));drew=true;
            }
        }
        return drew?uint32_t(hs):0u;
    });
    // Fonts are guest-token objects (kind 3) that remember the LOGFONT fields; text is drawn with the embedded 8x8 glyphs.
    auto read_face=[](Cpu& c,uint32_t p,bool wide,std::u16string& out)->bool {
        out.clear(); if(!p)return true; const uint32_t unit=wide?2:1;
        for(uint32_t i=0;i<31;++i){
            if(uint64_t(p)+uint64_t(i+1)*unit>0x100000000ull||!c.mem.range_accessible(p+i*unit,unit,PROT_R))return false;
            uint32_t ch=wide?c.mem.r(p+i*2,2):c.mem.r8(p+i); if(!ch)return true; out.push_back(char16_t(ch));
        }
        return true;
    };
    auto make_font=[this,gdi_handle](int32_t lf_height,int32_t lf_width,int32_t esc,int32_t orient,uint32_t weight,bool italic,bool underline,bool strikeout,uint32_t charset,uint32_t out_prec,uint32_t clip_prec,uint32_t qual,uint32_t pitch,const std::u16string& face)->uint32_t {
        GdiObject f{}; f.kind=3; f.stock=false; f.lf_height=lf_height; f.lf_width=lf_width; f.escapement=esc; f.orientation=orient; f.weight=weight;
        f.italic=italic; f.underline=underline; f.strikeout=strikeout; f.charset=charset&0xffu; f.out_precision=out_prec&0xffu; f.clip_precision=clip_prec&0xffu; f.quality=qual&0xffu; f.pitch_family=pitch&0xffu; f.face=face;
        f.height=uint32_t(lf_height<0?-int64_t(lf_height):int64_t(lf_height)); f.width=uint32_t(lf_width<0?-int64_t(lf_width):int64_t(lf_width));
        uint32_t h=gdi_handle(); gdi_objects[h]=std::move(f); return h;
    };
    auto create_font=[this,read_face,make_font](Cpu& c,bool wide)->uint32_t {
        std::u16string face; if(!read_face(c,c.arg(13),wide,face)){set_last_error(87);return 0;}
        return make_font(int32_t(c.arg(0)),int32_t(c.arg(1)),int32_t(c.arg(2)),int32_t(c.arg(3)),c.arg(4),c.arg(5)!=0,c.arg(6)!=0,c.arg(7)!=0,c.arg(8),c.arg(9),c.arg(10),c.arg(11),c.arg(12),face);
    };
    auto create_font_indirect=[this,read_face,make_font](Cpu& c,bool wide)->uint32_t {
        const uint32_t p=c.arg(0); const uint32_t bytes=wide?92u:60u; std::u16string face;
        if(!p||uint64_t(p)+bytes>0x100000000ull||!c.mem.range_accessible(p,bytes,PROT_R)||!read_face(c,p+28,wide,face)){set_last_error(87);return 0;}
        return make_font(int32_t(c.mem.r32(p)),int32_t(c.mem.r32(p+4)),int32_t(c.mem.r32(p+8)),int32_t(c.mem.r32(p+12)),c.mem.r32(p+16),c.mem.r8(p+20)!=0,c.mem.r8(p+21)!=0,c.mem.r8(p+22)!=0,c.mem.r8(p+23),c.mem.r8(p+24),c.mem.r8(p+25),c.mem.r8(p+26),c.mem.r8(p+27),face);
    };
    reg.add("gdi32.dll", "CreateFontA", Conv::Stdcall, 14, [create_font](Cpu& c){return create_font(c,false);});
    reg.add("gdi32.dll", "CreateFontW", Conv::Stdcall, 14, [create_font](Cpu& c){return create_font(c,true);});
    reg.add("gdi32.dll", "CreateFontIndirectA", Conv::Stdcall, 1, [create_font_indirect](Cpu& c){return create_font_indirect(c,false);});
    reg.add("gdi32.dll", "CreateFontIndirectW", Conv::Stdcall, 1, [create_font_indirect](Cpu& c){return create_font_indirect(c,true);});
    auto dc_font=[this,resolve_font](uint32_t dc,GdiObject& f)->bool {
        auto d=gdi_dcs.find(dc); if(d==gdi_dcs.end()){set_last_error(6);return false;}
        auto o=gdi_objects.find(d->second.font); f=resolve_font(o!=gdi_objects.end()&&o->second.kind==3?o->second:GdiObject{}); return true;
    };
    auto text_metrics=[this,dc_font](Cpu& c,bool wide)->uint32_t {
        GdiObject f; if(!dc_font(c.arg(0),f))return 0;
        const uint32_t size=wide?60u:56u,p=c.arg(1);
        if(!p||!c.mem.range_accessible(p,size,PROT_W)){set_last_error(87);return 0;}
        const uint32_t ascent=f.height-f.height/4,tail=wide?52u:48u;
        c.mem.write_bytes(p,std::vector<uint8_t>(size,0).data(),size);
        c.mem.w32(p,f.height);c.mem.w32(p+4,ascent);c.mem.w32(p+8,f.height-ascent);c.mem.w32(p+20,f.width);c.mem.w32(p+24,f.width);c.mem.w32(p+28,f.weight);c.mem.w32(p+36,96);c.mem.w32(p+40,96);
        if(wide){c.mem.w(p+44,0x20,2);c.mem.w(p+46,0x7e,2);c.mem.w(p+48,'?',2);c.mem.w(p+50,0x20,2);}
        else{c.mem.w8(p+44,0x20);c.mem.w8(p+45,0x7e);c.mem.w8(p+46,'?');c.mem.w8(p+47,0x20);}
        c.mem.w8(p+tail,f.italic?1:0);c.mem.w8(p+tail+3,uint8_t(f.pitch_family));c.mem.w8(p+tail+4,uint8_t(f.charset));
        return 1;
    };
    reg.add("gdi32.dll", "GetTextMetricsA", Conv::Stdcall, 2, [text_metrics](Cpu& c){return text_metrics(c,false);});
    reg.add("gdi32.dll", "GetTextMetricsW", Conv::Stdcall, 2, [text_metrics](Cpu& c){return text_metrics(c,true);});
    auto text_extent=[this,dc_font](Cpu& c,bool wide)->uint32_t {
        GdiObject f; if(!dc_font(c.arg(0),f))return 0;
        const int32_t n=int32_t(c.arg(2)); const uint32_t s=c.arg(1),out=c.arg(3),unit=wide?2:1;
        if(n<0||!out||!c.mem.range_accessible(out,8,PROT_W)||(n>0&&(!s||uint64_t(n)*unit>0xffffffffu||!c.mem.range_accessible(s,uint32_t(n)*unit,PROT_R)))){set_last_error(87);return 0;}
        const uint64_t cx=uint64_t(n)*f.width; if(cx>0x7fffffffu||f.height>0x7fffffffu){set_last_error(87);return 0;}
        c.mem.w32(out,uint32_t(cx));c.mem.w32(out+4,f.height);return 1;
    };
    reg.add("gdi32.dll", "GetTextExtentPoint32A", Conv::Stdcall, 4, [text_extent](Cpu& c){return text_extent(c,false);});
    reg.add("gdi32.dll", "GetTextExtentPoint32W", Conv::Stdcall, 4, [text_extent](Cpu& c){return text_extent(c,true);});
    // The fixed-cell rasterizer serves metrics and monochrome bitmaps with an identity transform.
    auto glyph_outline=[this,dc_font](Cpu& c,bool wide)->uint32_t {
        constexpr uint32_t gdi_error=0xffffffffu;
        const uint32_t ch=c.arg(1),format=c.arg(2),gm=c.arg(3),cb=c.arg(4),buffer=c.arg(5),mat=c.arg(6);
        if(!mat)return gdi_error;
        GdiObject f; if(!dc_font(c.arg(0),f))return gdi_error;
        if((gm&&!c.mem.range_accessible(gm,20,PROT_W))||!c.mem.range_accessible(mat,16,PROT_R)){set_last_error(87);return gdi_error;}
        if((format&~0x187u)||(format&7u)==7u){set_last_error(87);return gdi_error;}
        const uint32_t kind=format&7u;
        if((format&0x180u)||(kind!=0&&kind!=1)){set_last_error(50);return gdi_error;}
        const bool identity=c.mem.r32(mat)==0x10000u&&c.mem.r32(mat+4)==0&&c.mem.r32(mat+8)==0&&c.mem.r32(mat+12)==0x10000u;
        if(ch>(wide?0xffffu:0xffu)||!identity||!f.width||!f.height){set_last_error(120);return gdi_error;}
        if(f.width>32767u){set_last_error(87);return gdi_error;}
        const uint32_t W=f.width,H=f.height,pitch=(W+31)/32*4;const bool empty=ch<=0x20u;
        const uint64_t size=empty?0:uint64_t(pitch)*H;
        if(kind==1){
            if(size>(1u<<24)){set_last_error(87);return gdi_error;}
            if(cb&&buffer){
                if(!size){set_last_error(87);return gdi_error;}
                if(cb<size){set_last_error(122);return gdi_error;}
                if(!c.mem.range_accessible(buffer,uint32_t(size),PROT_W)){set_last_error(87);return gdi_error;}
            }
        }
        if(gm){c.mem.w32(gm,W);c.mem.w32(gm+4,H);c.mem.w32(gm+8,0);c.mem.w32(gm+12,H-H/4);c.mem.w(gm+16,W,2);c.mem.w(gm+18,0,2);}
        if(kind==0)return 1;
        if(!cb||!buffer)return uint32_t(size);
        std::vector<uint8_t> bits(size_t(size),0);
        const int glyph=ch<=0x7e?int(ch-0x20):int('?'-0x20);
        for(uint32_t y=0;y<H;++y)for(uint32_t x=0;x<W;++x)if((gdi_glyphs[glyph][uint64_t(y)*8/H]>>(uint64_t(x)*8/W))&1u)bits[size_t(y)*pitch+x/8]|=uint8_t(0x80u>>(x%8));
        c.mem.write_bytes(buffer,bits.data(),uint32_t(size));
        return uint32_t(size);
    };
    reg.add("gdi32.dll", "GetGlyphOutlineA", Conv::Stdcall, 7, [glyph_outline](Cpu& c){return glyph_outline(c,false);});
    reg.add("gdi32.dll", "GetGlyphOutlineW", Conv::Stdcall, 7, [glyph_outline](Cpu& c){return glyph_outline(c,true);});
    // Each character fills one width x height cell: glyph pixels in the text color, the rest in the
    // background color when the DC is OPAQUE. Only a 32bpp DIB selected into the DC can be drawn on.
    auto text_out=[this,dc_font,put_pixel](Cpu& c,bool wide)->uint32_t {
        GdiObject f; if(!dc_font(c.arg(0),f))return 0;
        const int32_t n=int32_t(c.arg(4)); const uint32_t s=c.arg(3),unit=wide?2:1; const int64_t x=int32_t(c.arg(1)),y=int32_t(c.arg(2));
        if(n<0||(n>0&&(!s||uint64_t(n)*unit>0xffffffffu||!c.mem.range_accessible(s,uint32_t(n)*unit,PROT_R)))){set_last_error(87);return 0;}
        const GdiDc& dc=gdi_dcs[c.arg(0)]; auto b=gdi_objects.find(dc.bitmap);
        if(b==gdi_objects.end()||b->second.kind!=1||!b->second.bits||b->second.bpp!=32){set_last_error(120);return 0;}
        const GdiObject& o=b->second;
        auto pixel=[](uint32_t ref){return ((ref&0xffu)<<16)|(ref&0xff00u)|((ref>>16)&0xffu);};  // COLORREF 0x00BBGGRR -> 0x00RRGGBB
        const uint32_t fg=pixel(dc.text_color),bg=pixel(dc.bk_color); const bool opaque=dc.bk_mode==2;
        const int64_t W=f.width,H=f.height,y0=std::max<int64_t>(0,-y),y1=std::min<int64_t>(H,int64_t(o.height)-y);
        const int64_t i0=x<0?(-x)/W:0,i1=int64_t(o.width)-x<=0?0:std::min<int64_t>(n,(int64_t(o.width)-x+W-1)/W);
        for(int64_t i=i0;i<i1;++i){
            const uint32_t ch=wide?c.mem.r(s+uint32_t(i)*2,2):c.mem.r8(s+uint32_t(i));
            const int glyph=ch<0x20?-1:(ch<=0x7e?int(ch-0x20):int('?'-0x20));
            const int64_t cell=x+i*W;
            for(int64_t cy=y0;cy<y1;++cy)for(int64_t cx=std::max<int64_t>(0,-cell);cx<W&&cell+cx<o.width;++cx){
                if(glyph>=0&&((gdi_glyphs[glyph][cy*8/H]>>(cx*8/W))&1u))put_pixel(c,o,cell+cx,y+cy,fg);
                else if(opaque)put_pixel(c,o,cell+cx,y+cy,bg);
            }
        }
        return 1;
    };
    reg.add("gdi32.dll", "TextOutA", Conv::Stdcall, 5, [text_out](Cpu& c){return text_out(c,false);});
    reg.add("gdi32.dll", "TextOutW", Conv::Stdcall, 5, [text_out](Cpu& c){return text_out(c,true);});
    // Fixed guest structures: three FILE structs for stdin/stdout/stderr.
    mem.map(iob_addr, 4096, PROT_R | PROT_W);
    iob.assign(3 * 32, 0);
    mem.write_bytes(iob_addr, iob.data(), uint32_t(iob.size()));
    for (int i = 0; i < 3; ++i) mem.w32(iob_addr + uint32_t(i * 32), 0xFFFFFFFFu);  // _file = -1
    initenv = heap.alloc(16); commode = heap.alloc(16); fmode = heap.alloc(16);
    mb_cur_max = heap.alloc(16); errno_ptr = heap.alloc(16);
    mem.w32(commode, 0); mem.w32(fmode, 0); mem.w32(mb_cur_max, 1); mem.w32(errno_ptr, 0);
    startupinfo = heap.alloc(68); mem.write_bytes(startupinfo, std::vector<uint8_t>(68, 0).data(), 68);
    mem.w32(startupinfo, 68);  // cb
    cmdline_ptr = put_str(cmdline.empty() ? exe_path : cmdline);
    seed_nt_environment();
    rebuild_environment();
    module_name_ptr = put_str(exe_path);
    // Data imports (mingw's win32-threaded CRT startup references msvcrt's
    // variables directly instead of through the __p__ accessors): the IAT slot
    // holds the variable's guest address. __initenv starts NULL and the CRT
    // startup writes it through __getmainargs' env out-param; __mb_cur_max is 1.
    reg.data.clear();
    reg.add_data("msvcrt.dll", "__initenv", initenv);
    reg.add_data("msvcrt.dll", "__winitenv", initenv);
    reg.add_data("msvcrt.dll", "__mb_cur_max", mb_cur_max);
    // Legacy msvcrt locale variables: DATA exports that the CRT reads, writes
    // and Interlocked-updates in place, so each needs a zeroed writable cell
    // (a function thunk lands in RX memory). __lc_handle is LC_MAX + 1 handles.
    for (const char* lc_name : {"__lc_codepage", "__setlc_active", "__unguarded_readlc_active", "__lc_collate_cp"}) {
        const uint32_t cell = heap.alloc(16); mem.w32(cell, 0);
        reg.add_data("msvcrt.dll", lc_name, cell);
    }
    {
        const uint32_t handles = heap.alloc(32);
        for (uint32_t i = 0; i < 6; ++i) mem.w32(handles + i * 4, 0);
        reg.add_data("msvcrt.dll", "__lc_handle", handles);
    }
    reg.add_data("msvcrt.dll", "_iob", iob_addr);
    // __iob_func is a FUNCTION (FILE* __iob_func(void), stdio.h): its IAT slot
    // must hold a callable thunk, not the table address — a data binding makes
    // a call through it jump into the iob bytes. It returns the table pointer.
    reg.add("msvcrt.dll", "__iob_func", Conv::Cdecl, 0, [this](Cpu&) -> uint32_t { return iob_addr; });
    // MSVC 11's CRT uses this startup helper from its own DLL name. Honor the
    // STARTUPINFO flag and value rather than treating the zeroed block as a
    // request to hide the window.
    reg.add("msvcr110.dll", "__crtGetShowWindowMode", Conv::Cdecl, 0, [this](Cpu&) -> uint32_t {
        return (mem.r32(startupinfo + 44) & 1u) ? uint16_t(mem.r(startupinfo + 48, 2)) : 10u;
    });
    auto C = [](const char* n) { return n; };
    (void)C;
    auto steam_reg_value=[this](std::string name,bool wide,uint32_t& type,std::vector<uint8_t>& bytes) {
        for(char& ch:name){if(wide&&ch>='A'&&ch<='Z')ch=char(ch+32);else if(!wide&&ch>='A'&&ch<='Z')ch=char(ch+32);}
        auto dword=[&](uint32_t value){type=4;bytes.resize(4);memcpy(bytes.data(),&value,4);};
        auto text=[&](const std::string& value){type=1;if(wide){bytes.resize(value.size()*2+2,0);for(size_t i=0;i<value.size();++i){bytes[i*2]=uint8_t(value[i]);bytes[i*2+1]=0;}}else{bytes.assign(value.begin(),value.end());bytes.push_back(0);}};
        if(name=="pid")dword(0x1000);
        else if(name=="activeuser")dword(steam_registry.account);
        else if(name=="steamclientdll")text(steam_registry.client);
        else if(name=="universe")text("Public");
        else return false;
        return true;
    };
    auto registry_name=[this](Cpu& c,uint32_t p,bool wide)->std::u16string {
        (void)c;
        if(wide)return wstr(p);
        std::u16string s;for(unsigned char ch:str(p))s.push_back(char16_t(ch));return s;
    };
    auto registry_host=[this](Host::RegistryCall& q)->uint32_t {
        if(!host.registry_call)return 120;
        host.registry_call(q);
        return q.status;
    };
    auto registry_handle=[this](uint32_t h)->uintptr_t {auto it=registry_handles.find(h);return it==registry_handles.end()?0:it->second;};
    auto registry_open=[this,registry_name,registry_host,registry_handle](Cpu& c,bool wide,bool create)->uint32_t {
        uint32_t out=create?c.arg(7):c.arg(4);if(!out)return 87;
        Host::RegistryCall q{};q.kind=create?Host::RegistryCall::Kind::Create:Host::RegistryCall::Kind::Open;
        uint32_t root=c.arg(0);q.root=root>=0x80000000u&&root<=0x80000003u?root:uint32_t(registry_handle(root));
        if(root<0x80000000u&&!registry_handle(root))return 6;
        q.subkey=registry_name(c,c.arg(1),wide);q.ansi=!wide;
        if(create){if(c.arg(2)||c.arg(6))return c.arg(2)?87u:50u;q.options=c.arg(4);q.access=c.arg(5);}else{if(c.arg(2))return 87;q.options=c.arg(2);q.access=c.arg(3);}
        uint32_t status=registry_host(q);
        if(status){
            if(!create&&c.arg(0)==0x80000001u&&q.subkey==u"Software\\Valve\\Steam\\ActiveProcess"&&!steam_registry.client.empty()){
                uint32_t key=0x71000000u+(++steam_registry_serial);steam_registry_keys[key]=true;mem.w32(out,key);return 0;
            }
            return status;
        }
        uint32_t key=0x72000000u+(++registry_serial);registry_handles[key]=q.result_handle;mem.w32(out,key);
        if(create&&c.arg(8))mem.w32(c.arg(8),q.disposition);
        return 0;
    };
    auto registry_query=[this,registry_name,registry_handle,registry_host,steam_reg_value](Cpu& c,bool wide)->uint32_t {
        uint32_t h=c.arg(0),cap_ptr=c.arg(5);if(c.arg(2)||!cap_ptr)return 87;
        if(steam_registry_keys.count(h)){
            std::string name;for(char16_t ch:registry_name(c,c.arg(1),wide))name.push_back(char(ch));
            uint32_t type=0;std::vector<uint8_t> bytes;if(!steam_reg_value(name,wide,type,bytes))return 2;
            if(c.arg(3))mem.w32(c.arg(3),type);
            uint32_t cap=mem.r32(cap_ptr);mem.w32(cap_ptr,uint32_t(bytes.size()));
            if(!c.arg(4))return 0;
            if(cap<bytes.size())return 234;
            mem.write_bytes(c.arg(4),bytes.data(),uint32_t(bytes.size()));return 0;
        }
        uintptr_t native=registry_handle(h);if(!native)return 6;
        Host::RegistryCall q{};q.kind=Host::RegistryCall::Kind::Query;q.handle=native;q.name=registry_name(c,c.arg(1),wide);q.ansi=!wide;
        uint32_t status=registry_host(q);if(status)return status;
        if(c.arg(3))mem.w32(c.arg(3),q.type);
        uint32_t cap=mem.r32(cap_ptr);mem.w32(cap_ptr,uint32_t(q.data.size()));
        if(!c.arg(4))return 0;
        if(cap<q.data.size())return 234;
        if(!q.data.empty())mem.write_bytes(c.arg(4),q.data.data(),uint32_t(q.data.size()));
        return 0;
    };
    auto reg_open_a=[registry_open](Cpu& c){return registry_open(c,false,false);};
    auto reg_open_w=[registry_open](Cpu& c){return registry_open(c,true,false);};
    auto reg_create_a=[registry_open](Cpu& c){return registry_open(c,false,true);};
    auto reg_create_w=[registry_open](Cpu& c){return registry_open(c,true,true);};
    reg.add("advapi32.dll","RegOpenKeyExA",Conv::Stdcall,5,[reg_open_a](Cpu& c){return reg_open_a(c);});
    reg.add("advapi32.dll","RegOpenKeyExW",Conv::Stdcall,5,[reg_open_w](Cpu& c){return reg_open_w(c);});
    reg.add("advapi32.dll","RegCreateKeyExA",Conv::Stdcall,9,[reg_create_a](Cpu& c){return reg_create_a(c);});
    reg.add("advapi32.dll","RegCreateKeyExW",Conv::Stdcall,9,[reg_create_w](Cpu& c){return reg_create_w(c);});
    reg.add("advapi32.dll","RegQueryValueExA",Conv::Stdcall,6,[registry_query](Cpu& c){return registry_query(c,false);});
    reg.add("advapi32.dll","RegQueryValueExW",Conv::Stdcall,6,[registry_query](Cpu& c){return registry_query(c,true);});
    auto registry_set=[registry_name,registry_handle,registry_host](Cpu& c,bool wide)->uint32_t {
        uintptr_t native=registry_handle(c.arg(0));if(!native)return 6;if(c.arg(2))return 87;
        uint32_t size=c.arg(5);if(size>(1u<<24)||(!c.arg(4)&&size))return 87;
        Host::RegistryCall q{};q.kind=Host::RegistryCall::Kind::Set;q.handle=native;q.name=registry_name(c,c.arg(1),wide);q.type=c.arg(3);q.ansi=!wide;
        if(size)q.data=c.mem.read_bytes(c.arg(4),size);
        return registry_host(q);
    };
    reg.add("advapi32.dll","RegSetValueExA",Conv::Stdcall,6,[registry_set](Cpu& c){return registry_set(c,false);});
    reg.add("advapi32.dll","RegSetValueExW",Conv::Stdcall,6,[registry_set](Cpu& c){return registry_set(c,true);});
    auto registry_delete=[registry_name,registry_handle,registry_host](Cpu& c,bool wide,bool key)->uint32_t {
        uintptr_t native=registry_handle(c.arg(0));if(!native)return 6;Host::RegistryCall q{};q.kind=key?Host::RegistryCall::Kind::DeleteKey:Host::RegistryCall::Kind::DeleteValue;
        q.handle=native;q.subkey=registry_name(c,c.arg(1),wide);q.name=q.subkey;q.ansi=!wide;return registry_host(q);
    };
    reg.add("advapi32.dll","RegDeleteValueA",Conv::Stdcall,2,[registry_delete](Cpu& c){return registry_delete(c,false,false);});
    reg.add("advapi32.dll","RegDeleteValueW",Conv::Stdcall,2,[registry_delete](Cpu& c){return registry_delete(c,true,false);});
    reg.add("advapi32.dll","RegDeleteKeyA",Conv::Stdcall,2,[registry_delete](Cpu& c){return registry_delete(c,false,true);});
    reg.add("advapi32.dll","RegDeleteKeyW",Conv::Stdcall,2,[registry_delete](Cpu& c){return registry_delete(c,true,true);});
    auto registry_enum=[this,registry_handle,registry_host](Cpu& c,bool wide,bool value)->uint32_t {
        uintptr_t native=registry_handle(c.arg(0));if(!native)return 6;uint32_t namep=c.arg(2),lenp=c.arg(3);if(!lenp)return 87;
        if(c.arg(4))return 87;
        Host::RegistryCall q{};q.kind=value?Host::RegistryCall::Kind::EnumValue:Host::RegistryCall::Kind::EnumKey;q.handle=native;q.index=c.arg(1);q.ansi=!wide;
        uint32_t status=registry_host(q);if(status)return status;
        uint32_t required=uint32_t(q.name.size());uint32_t cap=mem.r32(lenp);
        if(namep&&cap<required+1){mem.w32(lenp,required+1);return 234;}
        if(namep){if(wide){for(uint32_t i=0;i<required;++i)mem.w(namep+i*2,q.name[i],2);mem.w(namep+required*2,0,2);}else{for(uint32_t i=0;i<required;++i)mem.w8(namep+i,uint8_t(q.name[i]));mem.w8(namep+required,0);}}
        mem.w32(lenp,required);if(c.arg(5))mem.w32(c.arg(5),q.type);
        if(!value){if(c.arg(6))mem.w32(c.arg(6),0);if(c.arg(7))mem.w32(c.arg(7),0);return 0;}
        if(c.arg(6)&&!c.arg(7))return 87;
        if(c.arg(7)){uint32_t data_cap=mem.r32(c.arg(7));mem.w32(c.arg(7),uint32_t(q.data.size()));if(c.arg(6)){if(data_cap<q.data.size())return 234;if(!q.data.empty())mem.write_bytes(c.arg(6),q.data.data(),uint32_t(q.data.size()));}}
        return 0;
    };
    reg.add("advapi32.dll","RegEnumKeyExA",Conv::Stdcall,8,[registry_enum](Cpu& c){return registry_enum(c,false,false);});
    reg.add("advapi32.dll","RegEnumKeyExW",Conv::Stdcall,8,[registry_enum](Cpu& c){return registry_enum(c,true,false);});
    reg.add("advapi32.dll","RegEnumValueA",Conv::Stdcall,8,[registry_enum](Cpu& c){return registry_enum(c,false,true);});
    reg.add("advapi32.dll","RegEnumValueW",Conv::Stdcall,8,[registry_enum](Cpu& c){return registry_enum(c,true,true);});
    reg.add("advapi32.dll","RegCloseKey",Conv::Stdcall,1,[this,registry_host](Cpu& c)->uint32_t {
        uint32_t h=c.arg(0);if(steam_registry_keys.erase(h))return 0;auto it=registry_handles.find(h);if(it==registry_handles.end())return 6;
        Host::RegistryCall q{};q.kind=Host::RegistryCall::Kind::Close;q.handle=it->second;uint32_t status=registry_host(q);if(!status)registry_handles.erase(it);return status;
    });
    auto get_user_name=[this](Cpu& c,bool wide)->uint32_t {
        uint32_t out=c.arg(0),sizep=c.arg(1);if(!out||!sizep){set_last_error(87);return 0;}
        uint32_t required=wide?7u:7u,cap=mem.r32(sizep);if(cap<required){mem.w32(sizep,required);set_last_error(122);return 0;}
        if(wide){const char16_t player[]=u"Player";for(uint32_t i=0;i<7;++i)mem.w(out+i*2,player[i],2);}
        else mem.write_bytes(out,"Player",7);
        mem.w32(sizep,required);return 1;
    };
    reg.add("advapi32.dll","GetUserNameA",Conv::Stdcall,2,[get_user_name](Cpu& c){return get_user_name(c,false);});
    reg.add("advapi32.dll","GetUserNameW",Conv::Stdcall,2,[get_user_name](Cpu& c){return get_user_name(c,true);});
    auto crypt_acquire=[this](Cpu& c,bool wide)->uint32_t {
        uint32_t out=c.arg(0),provider_type=c.arg(3),flags=c.arg(4);if(!out){set_last_error(87);return 0;}
        if((flags&0xF0000000u)!=0xF0000000u||provider_type!=1u){set_last_error(87);return 0;}
        (void)wide;uint32_t handle=0x73000000u+(++crypto_serial);crypto_contexts[handle]=true;mem.w32(out,handle);return 1;
    };
    reg.add("advapi32.dll","CryptAcquireContextA",Conv::Stdcall,5,[crypt_acquire](Cpu& c){return crypt_acquire(c,false);});
    reg.add("advapi32.dll","CryptAcquireContextW",Conv::Stdcall,5,[crypt_acquire](Cpu& c){return crypt_acquire(c,true);});
    reg.add("advapi32.dll","CryptGenRandom",Conv::Stdcall,3,[this](Cpu& c)->uint32_t {
        uint32_t handle=c.arg(0),size=c.arg(1),out=c.arg(2);if(!crypto_contexts.count(handle)){set_last_error(0x80090001u);return 0;}
        if(size>(1u<<20)||(!out&&size)){set_last_error(87);return 0;}std::vector<uint8_t> bytes(size);
        if(size&&(!host.random_bytes||!host.random_bytes(bytes.data(),size))){set_last_error(host.random_bytes?31u:120u);return 0;}
        if(size)mem.write_bytes(out,bytes.data(),size);
        return 1;
    });
    reg.add("advapi32.dll","CryptReleaseContext",Conv::Stdcall,2,[this](Cpu& c)->uint32_t {
        if(c.arg(1)){set_last_error(87);return 0;}if(!crypto_contexts.erase(c.arg(0))){set_last_error(0x80090001u);return 0;}return 1;
    });
    reg.add("shell32.dll", "SHGetFolderPathW", Conv::Stdcall, 5, [this](Cpu& c) -> uint32_t {
#if defined(_WIN32)
        using Fn = HRESULT (WINAPI*)(HWND, int, HANDLE, DWORD, LPWSTR);
        static HMODULE shell = LoadLibraryExW(L"shell32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto fn = shell ? reinterpret_cast<Fn>(GetProcAddress(shell, "SHGetFolderPathW")) : nullptr;
        if (!fn || c.arg(2)) return 0x80004001u;  // E_NOTIMPL: unavailable on this partition/token
        std::vector<wchar_t> path(260);
        HRESULT hr = fn(nullptr, int(c.arg(1)), nullptr, c.arg(3), path.data());
        if (SUCCEEDED(hr)) {
            size_t length = 0;
            while (length < path.size() && path[length]) {
                mem.w(c.arg(4) + uint32_t(length * 2), uint16_t(path[length]), 2);
                ++length;
            }
            if (length < path.size()) mem.w(c.arg(4) + uint32_t(length * 2), 0, 2);
        }
        return uint32_t(hr);
#else
        (void)c;
        return 0x80004001u;  // E_NOTIMPL: no native Shell API on the off-device host
#endif
    });
    auto shell_path_w=[this](Cpu& c)->uint32_t {
#if defined(_WIN32)
        if(!c.arg(1))return 0;static HMODULE shell=LoadLibraryExW(L"shell32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);auto fn=shell?GetProcAddress(shell,"SHGetSpecialFolderPathW"):nullptr;if(!fn)return 0;
        using Fn=BOOL(WINAPI*)(HWND,LPWSTR,int,BOOL);std::vector<wchar_t> path(260);if(!reinterpret_cast<Fn>(fn)(nullptr,path.data(),int(c.arg(2)),c.arg(3)))return 0;size_t n=0;while(n<path.size()&&path[n])++n;for(size_t i=0;i<n;++i)mem.w(c.arg(1)+uint32_t(i*2),uint16_t(path[i]),2);mem.w(c.arg(1)+uint32_t(n*2),0,2);return 1;
#else
        (void)c;return 0;
#endif
    };
    reg.add("shell32.dll","SHGetSpecialFolderPathW",Conv::Stdcall,4,[shell_path_w](Cpu& c)->uint32_t { return shell_path_w(c); });
    reg.add("shell32.dll","SHGetSpecialFolderPathA",Conv::Stdcall,4,[this](Cpu& c)->uint32_t {
#if defined(_WIN32)
        if(!c.arg(1))return 0;static HMODULE shell=LoadLibraryExW(L"shell32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);auto fn=shell?GetProcAddress(shell,"SHGetSpecialFolderPathA"):nullptr;if(!fn)return 0;
        using Fn=BOOL(WINAPI*)(HWND,LPSTR,int,BOOL);char path[260]{};if(!reinterpret_cast<Fn>(fn)(nullptr,path,int(c.arg(2)),c.arg(3)))return 0;mem.write_bytes(c.arg(1),path,uint32_t(std::strlen(path)+1));return 1;
#else
        (void)c;return 0;
#endif
    });
    reg.add("shell32.dll","SHGetFolderPathA",Conv::Stdcall,5,[this](Cpu& c)->uint32_t {
#if defined(_WIN32)
        if(!c.arg(4)||c.arg(2))return 0x80004003u;static HMODULE shell=LoadLibraryExW(L"shell32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);auto fn=shell?GetProcAddress(shell,"SHGetFolderPathA"):nullptr;if(!fn)return 0x80004001u;using Fn=HRESULT(WINAPI*)(HWND,int,HANDLE,DWORD,LPSTR);char path[260]{};HRESULT hr=reinterpret_cast<Fn>(fn)(nullptr,int(c.arg(1)),nullptr,c.arg(3),path);if(SUCCEEDED(hr))mem.write_bytes(c.arg(4),path,uint32_t(std::strlen(path)+1));return uint32_t(hr);
#else
        (void)c;return 0x80004001u;
#endif
    });
    // shfolder.dll exports the same SHGetFolderPath pair as shell32.dll: alias the
    // shell32 thunks so LoadLibrary("SHFOLDER.DLL") and GetProcAddress resolve.
    for (const char* symbol : {"SHGetFolderPathA", "SHGetFolderPathW"}) {
        Thunk alias = reg.map.at({"shell32.dll", Registry::key_sym(symbol)});
        alias.dll = "shfolder.dll";
        reg.map[{"shfolder.dll", Registry::key_sym(symbol)}] = alias;
    }
    reg.add("shell32.dll","SHGetKnownFolderPath",Conv::Stdcall,4,[this](Cpu& c)->uint32_t {
        if(!c.arg(3)){set_last_error(87);return 0x80004003u;}mem.w32(c.arg(3),0);
#if defined(_WIN32)
        if(!c.arg(0))return 0x80070057u;GUID id{};auto bytes=mem.read_bytes(c.arg(0),16);std::memcpy(&id,bytes.data(),16);static HMODULE shell=LoadLibraryExW(L"shell32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);auto fn=shell?GetProcAddress(shell,"SHGetKnownFolderPath"):nullptr;static HMODULE ole=LoadLibraryExW(L"ole32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);auto free_fn=ole?GetProcAddress(ole,"CoTaskMemFree"):nullptr;if(!fn||!free_fn)return 0x80004001u;using Fn=HRESULT(WINAPI*)(const GUID&,DWORD,HANDLE,LPWSTR*);using FreeFn=void(WINAPI*)(LPVOID);LPWSTR path=nullptr;HRESULT hr=reinterpret_cast<Fn>(fn)(id,c.arg(1),nullptr,reinterpret_cast<LPWSTR*>(&path));if(FAILED(hr)||!path)return uint32_t(hr);std::u16string value;for(size_t i=0;path[i];++i)value.push_back(char16_t(path[i]));uint32_t guest=put_wstr(value);reinterpret_cast<FreeFn>(free_fn)(path);mem.w32(c.arg(3),guest);return uint32_t(hr);
#else
        (void)c;return 0x80004001u;
#endif
    });
    auto shell_create_directory=[this](Cpu& c,bool wide)->uint32_t {
        if(!c.arg(1)){set_last_error(87);return 87;}
        std::u16string path=wide?wstr(c.arg(1)):std::u16string();std::string narrow=wide?std::string():str(c.arg(1));std::u16string guard_path=path;if(!wide)for(unsigned char ch:narrow)guard_path.push_back(char16_t(ch));if(!host.destructive_file_guard||!host.destructive_file_guard("SHCreateDirectoryEx",guard_path)){set_last_error(5);return 5;}
        if(!host.file_call){set_last_error(120);return 120;}
        // SHCreateDirectoryEx creates missing intermediate folders too; only the final folder's result is returned.
        auto ch=[&](size_t i)->char16_t{return wide?path[i]:char16_t(static_cast<unsigned char>(narrow[i]));};
        auto make=[&](size_t len){Host::FileCall q{wide?Host::FileCall::Kind::CreateDirectoryW:Host::FileCall::Kind::AttributesA};if(wide)q.path_w=path.substr(0,len);else{q.operation=Host::FileCall::Operation::CreateDirectoryA;q.path_a=narrow.substr(0,len);}host.file_call(q);return q;};
        const size_t n=wide?path.size():narrow.size();
        for(size_t i=1;i<n;++i)if((ch(i)==u'\\'||ch(i)==u'/')&&ch(i-1)!=u':')make(i);
        Host::FileCall q=make(n);if(!q.succeeded){set_last_error(q.error?q.error:120);return q.error?q.error:120;}return q.error;
    };
    reg.add("shell32.dll","SHCreateDirectoryExA",Conv::Stdcall,3,[shell_create_directory](Cpu& c){return shell_create_directory(c,false);});
    reg.add("shell32.dll","SHCreateDirectoryExW",Conv::Stdcall,3,[shell_create_directory](Cpu& c){return shell_create_directory(c,true);});
    auto shell_execute=[this](Cpu& c,bool wide)->uint32_t { if(!c.arg(2))return 0; (void)wide;return 31; };
    reg.add("shell32.dll","ShellExecuteA",Conv::Stdcall,6,[shell_execute](Cpu& c){return shell_execute(c,false);});
    reg.add("shell32.dll","ShellExecuteW",Conv::Stdcall,6,[shell_execute](Cpu& c){return shell_execute(c,true);});
    reg.add("shell32.dll","CommandLineToArgvW",Conv::Stdcall,2,[this](Cpu& c)->uint32_t {
        if(!c.arg(0)||!c.arg(1)){set_last_error(87);return 0;}std::u16string input=wstr(c.arg(0));std::vector<std::u16string> args;size_t i=0;
        // argv[0]: a leading quote runs to the next quote; otherwise to the first space or tab, quotes literal; leading whitespace gives "".
        std::u16string program;
        if(!input.empty()&&input[0]==u'"'){i=1;while(i<input.size()&&input[i]!=u'"')program.push_back(input[i++]);if(i<input.size())++i;}
        else while(i<input.size()&&input[i]!=u' '&&input[i]!=u'\t')program.push_back(input[i++]);
        args.push_back(program);
        while(i<input.size()){while(i<input.size()&&(input[i]==u' '||input[i]==u'\t'))++i;if(i==input.size())break;std::u16string arg;bool quoted=false;
            while(i<input.size()){if(input[i]==u'\\'){size_t start=i;while(i<input.size()&&input[i]==u'\\')++i;size_t slashes=i-start;if(i<input.size()&&input[i]==u'"'){arg.append(slashes/2,u'\\');if(slashes%2){arg.push_back(u'"');++i;}else quoted=!quoted,++i;}else arg.append(slashes,u'\\');continue;}if(input[i]==u'"'){if(quoted&&i+1<input.size()&&input[i+1]==u'"'){arg.push_back(u'"');i+=2;continue;}quoted=!quoted;++i;continue;}if(!quoted&&(input[i]==u' '||input[i]==u'\t'))break;arg.push_back(input[i++]);}args.push_back(std::move(arg));while(i<input.size()&&(input[i]==u' '||input[i]==u'\t'))++i;
        }
        uint64_t bytes=uint64_t(args.size()+1)*4;for(const auto& arg:args)bytes+=uint64_t(arg.size()+1)*2;if(bytes>0x7fffffffu){set_last_error(8);return 0;}uint32_t base=heap.alloc(uint32_t(bytes?bytes:4)),strings=base+uint32_t((args.size()+1)*4);for(size_t n=0;n<args.size();++n){uint32_t p=strings;for(size_t j=0;j<n;++j)p+=uint32_t((args[j].size()+1)*2);mem.w32(base+uint32_t(n*4),p);for(size_t j=0;j<args[n].size();++j)mem.w(p+uint32_t(j*2),args[n][j],2);mem.w(p+uint32_t(args[n].size()*2),0,2);}mem.w32(base+uint32_t(args.size()*4),0);mem.w32(c.arg(1),uint32_t(args.size()));return base;
    });
    auto shell_file_operation=[this](Cpu& c,bool wide)->uint32_t {
        uint32_t op=c.arg(0);if(!op){set_last_error(87);return 87;}uint32_t func=mem.r32(op+4),from=mem.r32(op+8),to=mem.r32(op+12);if(!from){set_last_error(87);return 87;}if(func<1||func>4){set_last_error(120);return 120;}mem.w32(op+18,0);
        auto check_list=[&](uint32_t p)->bool {
            uint32_t cursor=p;
            for(unsigned item=0;item<4096;++item){
                std::u16string value;
                if(wide){
                    for(unsigned i=0;i<1u<<20;++i){uint16_t ch=uint16_t(mem.r(cursor+i*2,2));if(!ch)break;value.push_back(char16_t(ch));}
                    cursor+=uint32_t((value.size()+1)*2);
                }else{
                    for(unsigned i=0;i<1u<<20;++i){uint8_t ch=mem.r8(cursor+i);if(!ch)break;value.push_back(char16_t(ch));}
                    cursor+=uint32_t(value.size()+1);
                }
                if(value.empty())return true;
                if(!host.destructive_file_guard||!host.destructive_file_guard("SHFileOperation",value))return false;
            }
            return false;
        };
        if(!check_list(from)||(to&&!check_list(to))){mem.w32(op+18,1);set_last_error(5);return 5;}set_last_error(120);return 120;
    };
    reg.add("shell32.dll","SHFileOperationA",Conv::Stdcall,1,[shell_file_operation](Cpu& c){return shell_file_operation(c,false);});
    reg.add("shell32.dll","SHFileOperationW",Conv::Stdcall,1,[shell_file_operation](Cpu& c){return shell_file_operation(c,true);});

    // kernel32: process, error, memory, sync, TLS
    reg.add("kernel32.dll", "GetLastError", Conv::Stdcall, 0, [this](Cpu&) -> uint32_t { return last_error(); });
    reg.add("kernel32.dll", "SetLastError", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t { set_last_error(c.arg(0)); return 0; });
    reg.add("kernel32.dll", "GetCurrentProcess", Conv::Stdcall, 0, [](Cpu&) -> uint32_t { return 0xFFFFFFFFu; });
    reg.add("kernel32.dll", "GetCurrentProcessId", Conv::Stdcall, 0, [](Cpu&) -> uint32_t { return process_id; });
    // Only this process exists in the guest: its id yields a closable handle, any other id is not a process (ERROR_INVALID_PARAMETER).
    reg.add("kernel32.dll", "OpenProcess", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t {
        if (c.arg(2) != process_id) { set_last_error(87); return 0; }
        const uint32_t h = 0x78000000u + (++process_handle_serial); process_handles.insert(h); set_last_error(0); return h; });
    // Guest calls are serialized by the interpreter, so there are no buffered writes to flush.
    reg.add("kernel32.dll", "FlushProcessWriteBuffers", Conv::Stdcall, 0, [](Cpu&) -> uint32_t { return 0; });
    reg.add("kernel32.dll", "GetCurrentThread", Conv::Stdcall, 0, [](Cpu&) -> uint32_t { return 0xFFFFFFFEu; });
    // The thread id lives in the running thread's TEB (ClientId.UniqueThread).
    reg.add("kernel32.dll", "GetCurrentThreadId", Conv::Stdcall, 0, [](Cpu& c) -> uint32_t { return c.mem.r32(c.fs_base + 0x24); });
    // Kernel synchronization contracts: CreateEventA, CreateMutexA, CreateSemaphoreA,
    // Set/Reset/PulseEvent, ReleaseMutex, ReleaseSemaphore, WaitForSingleObject, CloseHandle.
    // https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-createeventa
    // https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-createmutexa
    // https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-createsemaphorea
    // https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-openeventa
    // https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-setevent
    // https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-resetevent
    // https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-pulseevent
    // https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-releasemutex
    // https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-releasesemaphore
    // https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-waitforsingleobject
    // https://learn.microsoft.com/en-us/windows/win32/api/handleapi/nf-handleapi-closehandle
    // Named objects are process-local; session namespaces and ACL enforcement are outside this model.
    // lpSecurityAttributes is accepted and ignored for this single-user guest process.
    // PulseEvent is documented as unreliable; with no queued waiters, set-then-reset leaves it nonsignaled.
    auto sync_current_thread = [](Cpu& c) { uint32_t id=c.fs_base?c.mem.r32(c.fs_base+0x24):0; return id?id:1u; };
    reg.add("kernel32.dll","CreateEventA",Conv::Stdcall,4,[this](Cpu& c)->uint32_t{return create_sync(SyncKind::Event,c.arg(3),false,c.arg(1)!=0,c.arg(2)!=0,0,0,0);});
    reg.add("kernel32.dll","CreateEventW",Conv::Stdcall,4,[this](Cpu& c)->uint32_t{return create_sync(SyncKind::Event,c.arg(3),true,c.arg(1)!=0,c.arg(2)!=0,0,0,0);});
    reg.add("kernel32.dll","CreateMutexA",Conv::Stdcall,3,[this,sync_current_thread](Cpu& c)->uint32_t{return create_sync(SyncKind::Mutex,c.arg(2),false,false,false,0,0,c.arg(1)?sync_current_thread(c):0);});
    reg.add("kernel32.dll","CreateSemaphoreA",Conv::Stdcall,4,[this](Cpu& c)->uint32_t{int32_t initial=int32_t(c.arg(1)),maximum=int32_t(c.arg(2));if(initial<0||maximum<=0||initial>maximum){set_last_error(87);return 0;}return create_sync(SyncKind::Semaphore,c.arg(3),false,false,false,initial,maximum,0);});
    // CreateEventExW(attributes, name, flags, access): CREATE_EVENT_MANUAL_RESET 1, CREATE_EVENT_INITIAL_SET 2.
    reg.add("kernel32.dll","CreateEventExW",Conv::Stdcall,4,[this](Cpu& c)->uint32_t{return create_sync(SyncKind::Event,c.arg(1),true,(c.arg(2)&1u)!=0,(c.arg(2)&2u)!=0,0,0,0);});
    // CreateSemaphoreExW(attributes, initial, maximum, name, flags, access): the flags are reserved and must be zero.
    reg.add("kernel32.dll","CreateSemaphoreExW",Conv::Stdcall,6,[this](Cpu& c)->uint32_t{int32_t initial=int32_t(c.arg(1)),maximum=int32_t(c.arg(2));if(c.arg(4)||initial<0||maximum<=0||initial>maximum){set_last_error(87);return 0;}return create_sync(SyncKind::Semaphore,c.arg(3),true,false,false,initial,maximum,0);});
    reg.add("kernel32.dll","SetEvent",Conv::Stdcall,1,[this](Cpu& c)->uint32_t{auto h=sync_handles.find(c.arg(0));if(h==sync_handles.end()||sync_objects[h->second].kind!=SyncKind::Event){set_last_error(6);return 0;}auto& o=sync_objects[h->second];o.signaled=true;
        if(o.native_event)native_event_set(o.native_event);
        wake_parked_waiters();
        return 1;});
    reg.add("kernel32.dll","ResetEvent",Conv::Stdcall,1,[this](Cpu& c)->uint32_t{auto h=sync_handles.find(c.arg(0));if(h==sync_handles.end()||sync_objects[h->second].kind!=SyncKind::Event){set_last_error(6);return 0;}auto& o=sync_objects[h->second];o.signaled=false;
        if(o.native_event)native_event_reset(o.native_event);
        return 1;});
    reg.add("kernel32.dll","PulseEvent",Conv::Stdcall,1,[this](Cpu& c)->uint32_t{auto h=sync_handles.find(c.arg(0));if(h==sync_handles.end()||sync_objects[h->second].kind!=SyncKind::Event){set_last_error(6);return 0;}auto& o=sync_objects[h->second];o.signaled=false;
        if(o.native_event)native_event_pulse(o.native_event);
        wake_parked_waiters();
        return 1;});
    reg.add("kernel32.dll","ReleaseMutex",Conv::Stdcall,1,[this,sync_current_thread](Cpu& c)->uint32_t{auto h=sync_handles.find(c.arg(0));if(h==sync_handles.end()||sync_objects[h->second].kind!=SyncKind::Mutex){set_last_error(6);return 0;}auto& o=sync_objects[h->second];if(o.owner!=sync_current_thread(c)||!o.recursion){set_last_error(288);return 0;}if(!--o.recursion){o.owner=0;wake_parked_waiters();}return 1;});
    reg.add("kernel32.dll","ReleaseSemaphore",Conv::Stdcall,3,[this](Cpu& c)->uint32_t{auto h=sync_handles.find(c.arg(0));int32_t n=int32_t(c.arg(1));if(h==sync_handles.end()||sync_objects[h->second].kind!=SyncKind::Semaphore){set_last_error(6);return 0;}auto& o=sync_objects[h->second];if(n<=0){set_last_error(87);return 0;}if(uint32_t(n)>o.maximum-o.count){set_last_error(298);return 0;}if(c.arg(2))mem.w32(c.arg(2),o.count);o.count+=uint32_t(n);wake_parked_waiters();return 1;});
    reg.add("kernel32.dll","GetCommandLineA", Conv::Stdcall, 0, [this](Cpu&) -> uint32_t { return cmdline_ptr; });
    reg.add("kernel32.dll", "GetCommandLineW", Conv::Stdcall, 0, [this](Cpu&) -> uint32_t { return put_wstr(u"x"); });
    reg.add("kernel32.dll", "GetStartupInfoA", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        auto b = mem.read_bytes(startupinfo, 68); copy_out(c.arg(0), b.data(), 68); return 0; });
    // GetStartupInfoW (processthreadsapi.h): the same 68-byte block. Its string
    // members are NULL here, so the ANSI and wide layouts agree byte for byte.
    reg.add("kernel32.dll", "GetStartupInfoW", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        auto b = mem.read_bytes(startupinfo, 68); copy_out(c.arg(0), b.data(), 68); return 0; });
    reg.add("kernel32.dll", "GetEnvironmentStringsA", Conv::Stdcall, 0, [this](Cpu&) -> uint32_t { return env_ptr; });
    reg.add("kernel32.dll", "GetEnvironmentStrings", Conv::Stdcall, 0, [this](Cpu&) -> uint32_t { return env_ptr; });
    reg.add("kernel32.dll", "GetEnvironmentStringsW", Conv::Stdcall, 0, [this](Cpu&) -> uint32_t { return env_w_ptr; });
    reg.add("kernel32.dll", "FreeEnvironmentStringsA", Conv::Stdcall, 1, [](Cpu&) -> uint32_t { return 1; });
    reg.add("kernel32.dll", "FreeEnvironmentStringsW", Conv::Stdcall, 1, [](Cpu&) -> uint32_t { return 1; });
    auto get_env=[this](Cpu& c,bool wide)->uint32_t { std::string name;if(wide){auto w=wstr(c.arg(0));for(char16_t ch:w)name.push_back(char(ch));}else name=str(c.arg(0));auto it=guest_environment.find(env_key(name));if(it==guest_environment.end()){set_last_error(203);return 0;}uint32_t cap=c.arg(2),dst=c.arg(1);if(wide){std::u16string value(it->second.begin(),it->second.end());if(!dst||!cap)return uint32_t(value.size()+1);if(cap<=value.size()){set_last_error(122);return uint32_t(value.size()+1);}for(size_t i=0;i<value.size();++i)mem.w(dst+uint32_t(i*2),value[i],2);mem.w(dst+uint32_t(value.size()*2),0,2);set_last_error(0);return uint32_t(value.size());}const auto& value=it->second;if(!dst||!cap)return uint32_t(value.size()+1);if(cap<=value.size()){set_last_error(122);return uint32_t(value.size()+1);}mem.write_bytes(dst,value.c_str(),uint32_t(value.size()+1));set_last_error(0);return uint32_t(value.size());};
    reg.add("kernel32.dll","GetEnvironmentVariableA",Conv::Stdcall,3,[get_env](Cpu& c){return get_env(c,false);});
    reg.add("kernel32.dll","GetEnvironmentVariableW",Conv::Stdcall,3,[get_env](Cpu& c){return get_env(c,true);});
    auto set_env=[this](Cpu& c,bool wide)->uint32_t {std::string name,value;if(wide){auto wn=wstr(c.arg(0));for(char16_t ch:wn)name.push_back(char(ch));}else name=str(c.arg(0));if(name.empty()||name=="="||name.find('=',1)!=std::string::npos){set_last_error(87);return 0;}std::string key=env_key(name);if(!c.arg(1)){guest_environment.erase(key);guest_environment_names.erase(key);}else {if(wide){auto wv=wstr(c.arg(1));for(char16_t ch:wv)value.push_back(char(ch));}else value=str(c.arg(1));if(!guest_environment.count(key))guest_environment_names[key]=name;guest_environment[key]=value;}rebuild_environment();set_last_error(0);return 1;};
    reg.add("kernel32.dll","SetEnvironmentVariableA",Conv::Stdcall,2,[set_env](Cpu& c){return set_env(c,false);});
    reg.add("kernel32.dll","SetEnvironmentVariableW",Conv::Stdcall,2,[set_env](Cpu& c){return set_env(c,true);});
    reg.add("kernel32.dll", "GetModuleHandleA", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        std::string n = str(c.arg(0)); if (n.empty()) return image_base;
        return module_by_name(n, c.thunks); });
    reg.add("kernel32.dll", "DisableThreadLibraryCalls", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        uint32_t module = c.arg(0);
        if (module == image_base) return 1;
        for (auto& dll : dlls) {
            if (dll.second.image.base == module) {
                dll.second.disable_thread_library_calls = true;
                return 1;
            }
        }
        if (modules.end() != std::find_if(modules.begin(), modules.end(), [module](const auto& entry) { return entry.second == module; })) return 1;
        set_last_error(6); return 0;
    });
    // FreeLibrary decrements a guest DLL's loader reference count. When the
    // count reaches zero, drop the image mapping and invalidate DBT blocks whose
    // guest code may have pointed into the unloaded image.
    reg.add("kernel32.dll", "FreeLibrary", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        return free_library(c, c.arg(0)) ? 1u : 0u;
    });
    reg.add("kernel32.dll", "FreeLibraryAndExitThread", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        if(!in_thread_body)throw Fault(FaultKind::Unsupported,c.eip,c.arg(0),"FreeLibraryAndExitThread: only guest worker-thread exit is modeled");
        free_library(c, c.arg(0));
        thread_exit_code=c.arg(1);throw ThreadExit{};
    });
    reg.add("kernel32.dll", "DebugBreak", Conv::Stdcall, 0, [](Cpu& c) -> uint32_t {
        throw Fault(FaultKind::Unsupported,c.eip,c.eip,"DebugBreak: guest debugger/breakpoint delivery is unavailable");
    });
    // IsDBCSLeadByteEx: the code pages this surface answers (1252, 437, 65001)
    // are all single-byte or UTF-8, so no byte is a lead byte.
    reg.add("kernel32.dll", "IsDBCSLeadByteEx", Conv::Stdcall, 2, [](Cpu&) -> uint32_t { return 0; });
    reg.add("kernel32.dll", "IsDBCSLeadByte", Conv::Stdcall, 1, [](Cpu&) -> uint32_t { return 0; });
    // (hModule, lpFilename, nSize): arg(0) is the module handle, not the buffer.
    // The main module (NULL or the exe base) is the exe name; a staged Steam DLL
    // reports its full staged path; a guest DLL reports its file under the exe's directory (the rule the
    // loader list uses). Any other module keeps the exe answer.
    auto module_file_name = [this](uint32_t module) -> std::string {
        module = resource_module(module);  // a data-file handle carries flag bits; NULL is the executable
        if (module && module != image_base) {
            for (const auto& view : data_modules)
                if (view.first == module) {
                    std::string full = exe_path.substr(0, exe_path.find_last_of("\\/") + 1) + view.second.host_name;
                    std::replace(full.begin(), full.end(), '/', '\\');
                    return full;
                }
            for (const auto& kv : modules) {
                if (kv.second != module) continue;
                auto path = module_paths.find(kv.first);
                if (path != module_paths.end()) return path->second;
            }
            for (const auto& d : dlls)
                if (d.second.image.base == module) {
                    std::string full = exe_path.substr(0, exe_path.find_last_of("\\/") + 1) + d.first;
                    std::replace(full.begin(), full.end(), '/', '\\');
                    return full;
                }
        }
        return exe_path;
    };
    reg.add("kernel32.dll", "GetModuleFileNameA", Conv::Stdcall, 3, [this,module_file_name](Cpu& c) -> uint32_t {
        uint32_t buf = c.arg(1), n = c.arg(2); if (!buf) return 0;
        if (!n) { set_last_error(122); return 0; }  // ERROR_INSUFFICIENT_BUFFER
        const std::string file = module_file_name(c.arg(0));
        bool fits = uint32_t(file.size()) < n;
        uint32_t put = fits ? uint32_t(file.size()) : n - 1;
        mem.write_bytes(buf, file.data(), put); mem.w8(buf + put, 0);
        set_last_error(fits ? 0 : 122);
        return fits ? put : n; });  // truncated: n, with the buffer terminated
    reg.add("kernel32.dll", "GetModuleFileNameW", Conv::Stdcall, 3, [this,module_file_name](Cpu& c) -> uint32_t {
        uint32_t buf = c.arg(1), n = c.arg(2); if (!buf) return 0;
        if (!n) { set_last_error(122); return 0; }  // ERROR_INSUFFICIENT_BUFFER
        std::u16string w = utf8_to_utf16(module_file_name(c.arg(0)));
        bool fits = uint32_t(w.size()) < n;
        uint32_t put = fits ? uint32_t(w.size()) : n - 1;
        for (uint32_t i = 0; i < put; ++i) { mem.w8(buf + i * 2, uint8_t(w[i])); mem.w8(buf + i * 2 + 1, uint8_t(w[i] >> 8)); }
        mem.w8(buf + put * 2, 0); mem.w8(buf + put * 2 + 1, 0);
        set_last_error(fits ? 0 : 122);
        return fits ? put : n; });
    reg.add("kernel32.dll", "GetFullPathNameW", Conv::Stdcall, 4, [this](Cpu& c) -> uint32_t {
#if defined(_WIN32)
        using Fn = DWORD (WINAPI*)(LPCWSTR, DWORD, LPWSTR, LPWSTR*);
        static HMODULE base = LoadLibraryExW(L"kernelbase.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        static HMODULE k32 = LoadLibraryExW(L"kernel32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        FARPROC proc = base ? GetProcAddress(base, "GetFullPathNameW") : nullptr;
        if (!proc && k32) proc = GetProcAddress(k32, "GetFullPathNameW");
        if (!proc) { set_last_error(ERROR_CALL_NOT_IMPLEMENTED); return 0; }
        std::u16string input = wstr(c.arg(0)); input.push_back(0);
        uint32_t cap = c.arg(1), out = c.arg(2);
        std::vector<wchar_t> path(cap);
        wchar_t* part = nullptr;
        DWORD result = reinterpret_cast<Fn>(proc)(reinterpret_cast<LPCWSTR>(input.data()), cap,
            path.empty() ? nullptr : path.data(), c.arg(3) ? &part : nullptr);
        if (result && result < cap && out) {
            for (uint32_t i = 0; i <= result; ++i) mem.w(out + i * 2, uint16_t(path[i]), 2);
            if (c.arg(3)) mem.w32(c.arg(3), part ? out + uint32_t(part - path.data()) * 2 : 0);
        }
        return result;
#else
        Host::FileCall q{Host::FileCall::Kind::GetCurrentDirectoryW}; q.args[0] = 32768;
        if (!call_file(q) || q.data.size() < 2) { set_last_error(q.error ? q.error : 120); return 0; }
        std::u16string cwd;
        for (size_t i = 0; i + 1 < q.data.size(); i += 2) {
            uint16_t ch = uint16_t(q.data[i]) | uint16_t(q.data[i + 1]) << 8;
            if (!ch) break;
            cwd.push_back(char16_t(ch));
        }
        std::u16string input = wstr(c.arg(0));
        bool absolute = input.size() >= 3 && ((input[0] >= u'A' && input[0] <= u'Z') || (input[0] >= u'a' && input[0] <= u'z')) && input[1] == u':' && (input[2] == u'\\' || input[2] == u'/');
        std::u16string full = absolute ? input : cwd + u"\\" + input;
        for (char16_t& ch : full) if (ch == u'/') ch = u'\\';
        std::vector<std::u16string> parts;
        size_t start = full.find(u':'); start = start == std::u16string::npos ? 0 : start + 2;
        for (size_t i = start; i <= full.size();) {
            size_t end = full.find(u'\\', i);
            if (end == std::u16string::npos) end = full.size();
            std::u16string part = full.substr(i, end - i);
            if (part == u"..") { if (!parts.empty()) parts.pop_back(); }
            else if (!part.empty() && part != u".") parts.push_back(part);
            if (end == full.size()) break;
            i = end + 1;
        }
        std::u16string normalized;
        if (full.size() >= 2 && full[1] == u':') normalized = full.substr(0, 2) + u"\\";
        else normalized = u"\\";
        for (size_t i = 0; i < parts.size(); ++i) { if (i) normalized.push_back(u'\\'); normalized += parts[i]; }
        uint32_t cap = c.arg(1), out = c.arg(2), need = uint32_t(normalized.size() + 1);
        if (!cap || cap <= normalized.size() || !out) return need;
        for (size_t i = 0; i < normalized.size(); ++i) mem.w(out + uint32_t(i * 2), normalized[i], 2);
        mem.w(out + uint32_t(normalized.size() * 2), 0, 2);
        if (c.arg(3)) {
            size_t slash = normalized.find_last_of(u'\\');
            mem.w32(c.arg(3), out + uint32_t((slash == std::u16string::npos ? 0 : slash + 1) * 2));
        }
        set_last_error(0); return uint32_t(normalized.size());
#endif
    });
    reg.add("kernel32.dll", "ExitProcess", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t { do_exit(c, c.arg(0)); return 0; });
    reg.add("kernel32.dll", "TerminateProcess", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        if (c.arg(0) != 0xFFFFFFFFu && !process_handles.count(c.arg(0))) { set_last_error(6); return 0; }
        c.trace_terminate(c.arg(0), c.arg(1));
        do_exit(c, c.arg(1)); return 1; });
    // Only this process exists: its pseudo handle and OpenProcess handles answer its id.
    reg.add("kernel32.dll", "GetProcessId", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        if (c.arg(0) != 0xFFFFFFFFu && !process_handles.count(c.arg(0))) { set_last_error(6); return 0; }
        return process_id; });
    // Yield points of the cooperative scheduler: run pending bodies, then wait
    // for the remainder of the requested real-time interval. A worker can consume
    // part of the caller's interval while it runs (Bugbot 4561794148).
    // A worker that keeps polling parks resumably when allowed, until its sleep's timeout passes (its Sleep then returns).
    auto guest_sleep = [this](Cpu& c) -> uint32_t {
        if(take_resume_token(c,WaitKind::Sleep))return 0;
        uint32_t timeout=c.arg(0); auto deadline=Clock::now()+std::chrono::milliseconds(timeout);
        const bool probe_native=!in_thread_body&&timeout!=0;  // a main-thread sleep also probes parked native-event waiters
        run_pending_threads(c,probe_native); c.wait_heartbeat(timeout);
        // Cap real-time host sleeping inside a worker body to kWorkerSleepBudgetMs per body: short timed delays honor
        // elapsed time, while sleeps above the remaining budget skip the host clock. Idle pollers park via
        // worker_sleep_polls below.
        if(timeout){
            if(!in_thread_body){
                sleep_until(deadline);
            }else if(timeout<=kWorkerSleepBudgetMs-worker_slept_ms){
                worker_slept_ms+=timeout;
                sleep_until(deadline);
            }
        }
        run_pending_threads(c,probe_native);  // the second run fires timers due during the sleep
        if(in_thread_body&&timeout){
            if(worker_sleep_polls>0&&c.executed-worker_last_sleep_insn>=kSleepProgressInsns) worker_sleep_polls=0;
            worker_last_sleep_insn=c.executed;
            if(++worker_sleep_polls>=kMaxWorkerSleepPolls){
                WaitDescriptor d; d.kind=WaitKind::Sleep;
                park_timed_worker(c,"Sleep",std::move(d),timeout);
                park_unsatisfiable_worker("Sleep",true);
            }
        }
        return 0;
    };
    reg.add("kernel32.dll", "Sleep", Conv::Stdcall, 1, guest_sleep);
    // An alertable wait runs the queued APCs and ends with WAIT_IO_COMPLETION (0xC0); 0 is a plain wakeup.
    reg.add("kernel32.dll", "SleepEx", Conv::Stdcall, 2, [this,guest_sleep](Cpu& c) -> uint32_t {
        const bool alertable = c.arg(1) != 0;
        if (take_resume_token(c, WaitKind::Sleep)) return alertable && drain_apcs(c) ? 0xC0u : 0u;
        if (alertable && drain_apcs(c)) return 0xC0u;
        guest_sleep(c);
        return alertable && drain_apcs(c) ? 0xC0u : 0u; });
    // Threads: the surface runs one guest thread per CPU, so a thread body
    // cannot run inside CreateThread — mcfgthread's creator->thread handshake
    // (__MCF_event_await_change on the new thread's `ready` flag) spins forever
    // there. Instead the (start, param) pair is recorded and each body runs at
    // the guest's first blocking wait (keyed event / single object), with the
    // TEB TLS slots and SEH chain saved and restored around it: a real thread
    // has its own, and the synchronous model shares one TEB.
    auto queue_guest_thread = [this](uint32_t stack_size, uint32_t start, uint32_t param, uint32_t thread_id_ptr) -> uint32_t {
        uint32_t handle = 0x60000000u + ++thread_serial;
        // lpThreadId receives the thread identifier (MSDN CreateThread; a DWORD
        // that identifies the thread while it lives). It must be nonzero and
        // unique among threads, and GetThreadId answers the same value.
        uint32_t id = 0x2000u + 4u * thread_serial;
        thread_ids[handle] = id;
        thread_stack_sizes[handle] = stack_size;
        pending_threads.push_back({handle, start, param});
        if (thread_id_ptr) mem.w32(thread_id_ptr, id);
        return handle;
    };
    reg.add("kernel32.dll", "CreateThread", Conv::Stdcall, 6, [queue_guest_thread](Cpu& c) -> uint32_t {
        return queue_guest_thread(c.arg(1), c.arg(2), c.arg(3), c.arg(5));
    });
    // The MSVCRT entry point has the same cooperative worker semantics as
    // CreateThread, but uses the cdecl CRT calling convention.
    reg.add("msvcrt.dll", "_beginthreadex", Conv::Cdecl, 6, [queue_guest_thread](Cpu& c) -> uint32_t {
        return queue_guest_thread(c.arg(1), c.arg(2), c.arg(3), c.arg(5));
    });
    // ExitThread ends only the calling thread (winbase.h: "Ends the calling
    // thread"): a body that calls it is unwound to run_pending_threads (the
    // ThreadExit exception) and the process keeps going (Bugbot 4559267305) —
    // do_exit here would end the whole process.
    reg.add("kernel32.dll", "ExitThread", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        thread_exit_code = c.arg(0);
        if (in_thread_body) throw ThreadExit{};
        return thread_exit_code; });
    // SwitchToThread: nonzero when another thread ran (MSDN), i.e. a pending body started or a parked worker resumed.
    reg.add("kernel32.dll", "SwitchToThread", Conv::Stdcall, 0, [this](Cpu& c) -> uint32_t {
        const uint64_t before = coop_work_serial; run_pending_threads(c); return coop_work_serial != before ? 1u : 0u; });
    // Timed waits share the same deadline accounting as Sleep: pending guest
    // bodies run first, and only the unconsumed part of the timeout is waited.
    // This process is alive and never signals: a wait on it times out; an infinite one cannot complete (fail closed).
    auto wait_self=[this](Cpu& c,uint32_t timeout,Clock::time_point deadline)->uint32_t{
        if(timeout==0xffffffffu)throw Fault(FaultKind::Unsupported,c.eip,c.eip,"WaitForSingleObject: infinite wait on this process");
        c.wait_heartbeat(timeout);
        if(timeout)sleep_until(deadline);
        return 258u; };
    // A resumed worker whose finite wait timed out while parked (a Handles resume token) gets WAIT_TIMEOUT at once.
    reg.add("kernel32.dll", "WaitForSingleObject", Conv::Stdcall, 2, [this,wait_self](Cpu& c) -> uint32_t {
        if(take_resume_token(c,WaitKind::Handles))return 258u;
        uint32_t h=c.arg(0), timeout=c.arg(1); auto deadline=timeout==0xffffffffu?Clock::time_point{}:Clock::now()+std::chrono::milliseconds(timeout);
        run_pending_threads(c);
        if(is_thread_handle(h))return wait_thread_handle(c,h,timeout,deadline);
        if(h==0xFFFFFFFFu||process_handles.count(h))return wait_self(c,timeout,deadline);
        if(!sync_handles.count(h)){set_last_error(6);return 0xffffffffu;}
        uint32_t result=sync_wait(c,h,remaining_timeout(deadline,timeout));if(result==0xffffffffu)set_last_error(6);return result; });
    reg.add("kernel32.dll", "WaitForSingleObjectEx", Conv::Stdcall, 3, [this,wait_self](Cpu& c) -> uint32_t {
        uint32_t h=c.arg(0), timeout=c.arg(1); auto deadline=timeout==0xffffffffu?Clock::time_point{}:Clock::now()+std::chrono::milliseconds(timeout);
        const bool alertable=c.arg(2)!=0;
        if(take_resume_token(c,WaitKind::Handles))return alertable&&drain_apcs(c)?0xC0u:258u;
        if(alertable&&drain_apcs(c))return 0xC0u;
        run_pending_threads(c);
        if(alertable&&drain_apcs(c))return 0xC0u;
        if(is_thread_handle(h))return wait_thread_handle(c,h,timeout,deadline);
        if(h==0xFFFFFFFFu||process_handles.count(h))return wait_self(c,timeout,deadline);
        if(!sync_handles.count(h)){set_last_error(6);return 0xffffffffu;}
        uint32_t result=sync_wait(c,h,remaining_timeout(deadline,timeout));if(result==0xffffffffu)set_last_error(6);return result; });
    auto wait_multiple = [this](Cpu& c, uint32_t timeout, bool wait_all, bool allow_empty=false) -> uint32_t {
        return sync_wait_multiple(c,c.arg(0),c.arg(1),wait_all,timeout,allow_empty);
    };
    reg.add("kernel32.dll", "WaitForMultipleObjects", Conv::Stdcall, 4, [this,wait_multiple](Cpu& c) -> uint32_t {
        if(take_resume_token(c,WaitKind::Handles))return 258u;
        return wait_multiple(c,c.arg(3),c.arg(2)!=0); });
    reg.add("kernel32.dll", "WaitForMultipleObjectsEx", Conv::Stdcall, 5, [this,wait_multiple](Cpu& c) -> uint32_t {
        if(take_resume_token(c,WaitKind::Handles))return c.arg(4)!=0&&drain_apcs(c)?0xC0u:258u;
        if(c.arg(4)!=0){ if(drain_apcs(c))return 0xC0u; run_pending_threads(c); if(drain_apcs(c))return 0xC0u; }
        return wait_multiple(c,c.arg(3),c.arg(2)!=0); });
    reg.add("kernel32.dll", "GetExitCodeThread", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        // A poll is a yield point: pending bodies run before the code is read.
        run_pending_threads(c);
        // A finished body's exit code is its own: its return value or its ExitThread code, both recorded by
        // run_pending_threads or a resume. STILL_ACTIVE (259), the documented answer for a running thread, is what
        // a thread still pending, parked (resumable) or abandoned answers.
        if (c.arg(1)) mem.w32(c.arg(1), thread_exit_codes.count(c.arg(0)) ? thread_exit_codes[c.arg(0)] : 259u);
        return 1; });
    // A worker that suspended itself was parked (see ThreadPark); ResumeThread clears that marker and reports the prior
    // suspend count, 1, once. A resumably parked body becomes runnable and continues at the next yield point, its
    // SuspendThread returning 0; one that was unwound for good is not re-entered. Any other thread was not suspended.
    reg.add("kernel32.dll", "ResumeThread", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        if (!parked_threads.erase(c.arg(0))) return 0u;
        wake_parked_waiters();
        return 1u; });
    // The identifier of a thread this surface created. Any other handle (the
    // GetCurrentThread pseudo handle) answers the running thread's own id.
    reg.add("kernel32.dll", "GetThreadId", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        auto it = thread_ids.find(c.arg(0));
        return it != thread_ids.end() ? it->second : c.mem.r32(c.fs_base + 0x24); });
    reg.add("kernel32.dll", "DuplicateHandle", Conv::Stdcall, 7, [this](Cpu& c) -> uint32_t {
        // Preserve legacy identity semantics for other modeled handles. Sync handles
        // share the process handle namespace and receive an independently closable value.
        auto it=sync_handles.find(c.arg(1));
        if(it!=sync_handles.end()) { if(!c.arg(3)){set_last_error(87);return 0;} mem.w32(c.arg(3),add_sync_handle(it->second)); }
        else if (c.arg(3)) {
            // A process handle gets its own closable value, so closing the duplicate leaves the source valid.
            const bool self = c.arg(1) == 0xFFFFFFFFu || process_handles.count(c.arg(1));
            uint32_t h = c.arg(1);
            if (self) { h = 0x78000000u + (++process_handle_serial); process_handles.insert(h); }
            mem.w32(c.arg(3), h);
        }
        return 1; });
    // Condition variables: init zero-fills; a wake reaches the waiters present now (queue_wake), including parked
    // workers, which become runnable.
    reg.add("kernel32.dll", "InitializeConditionVariable", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        if (c.arg(0)) mem.w32(c.arg(0), 0);
        return 1; });
    reg.add("kernel32.dll", "WakeConditionVariable", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        queue_wake(condition_queues, c.arg(0), false); wake_parked_waiters(); return 0; });
    reg.add("kernel32.dll", "WakeAllConditionVariable", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        queue_wake(condition_queues, c.arg(0), true); wake_parked_waiters(); return 0; });
    // SleepConditionVariableCS(cv, cs, timeout). Critical sections are no-ops here, so the main thread (and a worker that
    // cannot park resumably) only runs the pending bodies and reports a wake. A worker that can park waits on the variable
    // like SleepConditionVariableSRW: a recorded wake ends it, an INFINITE wait (or repeated timed waits) parks it until a
    // wake or its timeout, and a timeout returns 0 with ERROR_TIMEOUT.
    reg.add("kernel32.dll", "SleepConditionVariableCS", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t {
        if (auto t = take_resume_token(c, WaitKind::Condvar)) {
            if (t->timed_out) { set_last_error(1460); return 0; }
            return 1;
        }
        if (!in_thread_body || !resumable_park_allowed(c)) { run_pending_threads(c); return 1; }  // nonzero: woken, not timed out
        WaitDescriptor park; park.kind = WaitKind::Condvar; park.key = c.arg(0);
        if (queue_wait(c, condition_queues, c.arg(0), c.arg(2), "SleepConditionVariableCS", nullptr, &park)) return 1;
        set_last_error(1460);  // ERROR_TIMEOUT
        return 0; });
    // Thread pool (threadpoolapiset.h): the objects are created here, their runs are
    // queued by Submit and by the timer and wait firing in fire_due_pool.
    reg.add("kernel32.dll", "CreateThreadpoolWork", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t { return create_pool(PoolKind::Work, c.arg(0), c.arg(1)); });
    reg.add("kernel32.dll", "SubmitThreadpoolWork", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        auto it = pool_objects.find(c.arg(0)); if (it != pool_objects.end() && it->second.kind == PoolKind::Work) queue_pool_run(c.arg(0), 0); return 0; });
    reg.add("kernel32.dll", "WaitForThreadpoolWorkCallbacks", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t { wait_pool(c, c.arg(0), c.arg(1) != 0); return 0; });
    reg.add("kernel32.dll", "CloseThreadpoolWork", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t { wait_pool(c, c.arg(0), false); pool_objects.erase(c.arg(0)); return 0; });
    reg.add("kernel32.dll", "CreateThreadpoolTimer", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t { return create_pool(PoolKind::Timer, c.arg(0), c.arg(1)); });
    reg.add("kernel32.dll", "SetThreadpoolTimer", Conv::Stdcall, 4, [this](Cpu& c) -> uint32_t {
        auto it = pool_objects.find(c.arg(0)); if (it == pool_objects.end() || it->second.kind != PoolKind::Timer) return 0;
        PoolObject& o = it->second; o.armed = c.arg(1) != 0;  // a NULL due time disarms the timer
        if (o.armed) { o.has_due = true; o.due = due_tick(read_filetime(c.arg(1))); o.period = c.arg(2); }
        return 0; });
    reg.add("kernel32.dll", "WaitForThreadpoolTimerCallbacks", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t { wait_pool(c, c.arg(0), c.arg(1) != 0); return 0; });
    reg.add("kernel32.dll", "CloseThreadpoolTimer", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t { wait_pool(c, c.arg(0), false); pool_objects.erase(c.arg(0)); return 0; });
    reg.add("kernel32.dll", "CreateThreadpoolWait", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t { return create_pool(PoolKind::Wait, c.arg(0), c.arg(1)); });
    reg.add("kernel32.dll", "SetThreadpoolWait", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t {
        auto it = pool_objects.find(c.arg(0)); if (it == pool_objects.end() || it->second.kind != PoolKind::Wait) return 0;
        PoolObject& o = it->second; o.event = c.arg(1); o.armed = o.event != 0;  // a NULL handle disarms the wait
        o.has_due = c.arg(2) != 0; if (o.has_due) o.due = due_tick(read_filetime(c.arg(2)));
        return 0; });
    reg.add("kernel32.dll", "CloseThreadpoolWait", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t { wait_pool(c, c.arg(0), false); pool_objects.erase(c.arg(0)); return 0; });
    reg.add("kernel32.dll", "FreeLibraryWhenCallbackReturns", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        auto it = pool_runs.find(c.arg(0)); if (it != pool_runs.end()) it->second.free_module = c.arg(1); return 0; });
    // InitOnceExecuteOnce(once, fn, parameter, context): the first call runs fn(once, parameter, &context);
    // TRUE completes it and later calls return TRUE with the stored context. FALSE leaves it open for a retry.
    reg.add("kernel32.dll", "InitOnceExecuteOnce", Conv::Stdcall, 4, [this](Cpu& c) -> uint32_t {
        const uint32_t once = c.arg(0), fn = c.arg(1), parameter = c.arg(2), context_out = c.arg(3);
        auto done = init_once_context.find(once);
        if (done != init_once_context.end()) { if (context_out) mem.w32(context_out, done->second); return 1; }
        c.reg[ESP] -= 4; const uint32_t slot = c.reg[ESP]; mem.w32(slot, 0);
        uint32_t ok = c.call(fn, {once, parameter, slot});
        uint32_t context = mem.r32(slot); c.reg[ESP] += 4;
        if (!ok) return 0;
        init_once_context[once] = context;
        if (context_out) mem.w32(context_out, context);
        return 1; });
    // GetTimeZoneInformation: UTC surface — bias 0, no standard/daylight names,
    // TIME_ZONE_ID_UNKNOWN (0), as a system set to UTC answers.
    reg.add("kernel32.dll", "GetTimeZoneInformation", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        uint32_t p = c.arg(0); if (p) mem.write_bytes(p, std::vector<uint8_t>(172, 0).data(), 172);
        return 0; });
    reg.add("kernel32.dll", "GetCurrentProcessorNumberEx", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        uint32_t p = c.arg(0); if (p) { mem.w(p, 0, 2); mem.w(p + 2, 0, 2); } return 0; });
    reg.add("kernel32.dll", "GetCurrentProcessorNumber", Conv::Stdcall, 0, [](Cpu&) -> uint32_t { return 0; });
    // Thread affinity/priority: one CPU, normal priority, affinity mask 1.
    // BOOL GetProcessAffinityMask(HANDLE, PDWORD, PDWORD): process and system
    // masks are the 2nd/3rd parameters (winbase.h), not the handle.
    reg.add("kernel32.dll", "GetProcessAffinityMask", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t {
        if (c.arg(1)) { mem.w32(c.arg(1), 1); }
        if (c.arg(2)) { mem.w32(c.arg(2), 1); }
        return 1; });
    reg.add("kernel32.dll", "SetThreadAffinityMask", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t { return c.arg(1) ? 1u : 0u; });
    reg.add("kernel32.dll", "GetThreadGroupAffinity", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        uint32_t p = c.arg(1); if (p) { mem.w32(p, 1); mem.w32(p + 4, 0); mem.w(p + 8, 0, 2); } return 1; });
    reg.add("kernel32.dll", "GetThreadPriority", Conv::Stdcall, 1, [](Cpu&) -> uint32_t { return 0; });
    reg.add("kernel32.dll", "SetThreadPriority", Conv::Stdcall, 2, [](Cpu&) -> uint32_t { return 1; });
    // EncodePointer/DecodePointer (and the System variants): VC/UCRT startup
    // encodes every function pointer it stores and decodes it on use, so the
    // pair must be a real inverse or a decoded pointer is garbage. The key is
    // per-process ("random-looking" to the guest) and the encoding is XOR, so
    // decode(encode(p)) == p and encode(NULL) == decode(NULL) == NULL hold
    // exactly as the documented invariants require (Bugbot 4559749432).
    reg.add("kernel32.dll", "EncodePointer", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t { return encode_ptr(c.arg(0)); });
    reg.add("kernel32.dll", "DecodePointer", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t { return encode_ptr(c.arg(0)); });
    reg.add("kernel32.dll", "EncodeSystemPointer", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t { return encode_ptr(c.arg(0)); });
    reg.add("kernel32.dll", "DecodeSystemPointer", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t { return encode_ptr(c.arg(0)); });
    // FormatMessage: FROM_STRING and FROM_SYSTEM only (no inserts, no message tables). Any other source is
    // ERROR_RESOURCE_LANG_NOT_FOUND, as on Windows when no message is found.
    auto format_message = [this](Cpu& c, bool wide) -> uint32_t {
        const uint32_t flags = c.arg(0), source = c.arg(1), id = c.arg(2), buffer = c.arg(4), size = c.arg(5);
        if (!buffer) { set_last_error(87); return 0; }
        const bool allocate = (flags & 0x100u) != 0;
        if (allocate) {
            if (!mem.range_accessible(buffer, 4, PROT_W)) { set_last_error(87); return 0; }
            mem.w32(buffer, 0);  // a later failure leaves the caller's pointer NULL
        }
        std::u16string text;
        if (flags & 0x400u) {  // FORMAT_MESSAGE_FROM_STRING
            bool read = false;
            if (wide) read = castle_sys::read_wstr_checked(mem, source, text);
            else {
                std::string narrow;
                read = castle_sys::read_cstr_checked(mem, source, narrow);
                for (char ch : narrow) text.push_back(char16_t(static_cast<unsigned char>(ch)));
            }
            if (!read) { set_last_error(87); return 0; }
        } else if (flags & 0x1000u) {  // FORMAT_MESSAGE_FROM_SYSTEM (also when FROM_HMODULE is set, as on Windows)
            static const std::map<uint32_t, const char*> known = {
                {0, "The operation completed successfully."}, {1, "Incorrect function."},
                {2, "The system cannot find the file specified."}, {3, "The system cannot find the path specified."},
                {5, "Access is denied."}, {6, "The handle is invalid."},
                {8, "Not enough memory resources are available to process this command."}, {12, "The access code is invalid."},
                {13, "The data is invalid."}, {14, "Not enough storage is available to complete this operation."},
                {15, "The system cannot find the drive specified."}, {18, "There are no more files."},
                {21, "The device is not ready."}, {32, "The process cannot access the file because it is being used by another process."},
                {50, "The request is not supported."}, {80, "The file exists."},
                {87, "The parameter is incorrect."}, {112, "There is not enough space on the disk."},
                {120, "This function is not supported on this system."}, {122, "The data area passed to a system call is too small."},
                {123, "The filename, directory name, or volume label syntax is incorrect."},
                {126, "The specified module could not be found."}, {127, "The specified procedure could not be found."},
                {183, "Cannot create a file when that file already exists."}, {193, "%1 is not a valid Win32 application."},
                {203, "The system could not find the environment option that was entered."}, {206, "The filename or extension is too long."},
                {234, "More data is available."}, {258, "The wait operation timed out."}, {259, "No more data is available."},
                {998, "Invalid access to memory location."}, {1114, "A dynamic link library (DLL) initialization routine failed."},
                {1157, "One of the library files needed to run this application cannot be found."},
                {1400, "Invalid window handle."}, {1401, "Invalid menu handle."}, {1456, "A menu item was not found."},
            };
            // A Win32 code, or its HRESULT_FROM_WIN32 form, names a system message; any other ID has none (ERROR_MR_MID_NOT_FOUND).
            const bool hresult = (id & 0xFFFF0000u) == 0x80070000u;
            const uint32_t code = hresult ? (id & 0xFFFFu) : id;
            if (!hresult && id >= 16000u) { set_last_error(317); return 0; }
            std::string narrow;
            auto it = known.find(code);
            if (it != known.end()) narrow = std::string(it->second) + "\r\n";
            else { char generic[40]; snprintf(generic, sizeof generic, "System error %u.\r\n", code); narrow = generic; }
            for (char ch : narrow) text.push_back(char16_t(static_cast<unsigned char>(ch)));
        } else { set_last_error(15100); return 0; }
        const uint32_t char_size = wide ? 2u : 1u, len = uint32_t(text.size()), need_chars = len + 1;
        auto put = [&](uint32_t at) {
            for (uint32_t i = 0; i <= len; ++i) {
                const uint32_t ch = i < len ? uint32_t(text[i]) : 0u;
                if (wide) mem.w(at + i * 2, ch, 2); else mem.w8(at + i, uint8_t(ch));
            }
        };
        if (allocate) {
            const uint64_t bytes = uint64_t(std::max<uint32_t>(size, need_chars)) * char_size;
            const uint32_t ptr = bytes > 0xffffffffull ? 0u : heap.try_alloc(uint32_t(bytes));
            if (!ptr) { set_last_error(8); return 0; }
            put(ptr);
            mem.w32(buffer, ptr);
            return len;
        }
        if (size < need_chars) { set_last_error(122); return 0; }
        const uint64_t bytes = uint64_t(need_chars) * char_size;
        if (bytes > 0xffffffffull || !mem.range_accessible(buffer, uint32_t(bytes), PROT_W)) { set_last_error(998); return 0; }
        put(buffer);
        return len;
    };
    reg.add("kernel32.dll", "FormatMessageA", Conv::Stdcall, 7, [format_message](Cpu& c) -> uint32_t { return format_message(c, false); });
    reg.add("kernel32.dll", "FormatMessageW", Conv::Stdcall, 7, [format_message](Cpu& c) -> uint32_t { return format_message(c, true); });
    // SetDllDirectoryA records the extra directory load_guest_dll searches for a bare DLL name; NULL clears it.
    reg.add("kernel32.dll", "SetDllDirectoryA", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        std::string dir;
        if (c.arg(0) && !castle_sys::read_cstr_checked(mem, c.arg(0), dir, 32768)) { set_last_error(87); return 0; }
        dll_directory = dir;
        return 1;
    });
    // BY_HANDLE_FILE_INFORMATION (52 bytes): the host answers size and times for a file handle; the attributes, volume
    // serial and file index are fixed, stable values (the file index is the guest handle, so it is per open, not per file).
    // A console handle is ERROR_INVALID_FUNCTION and an unknown one ERROR_INVALID_HANDLE, as for GetFileInformationByHandleEx.
    reg.add("kernel32.dll", "GetFileInformationByHandle", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        const uint32_t h = c.arg(0), out = c.arg(1);
        auto file = file_handles.find(h);
        if (file == file_handles.end()) { set_last_error(h == Host::H_STDIN || h == Host::H_STDOUT || h == Host::H_STDERR ? 1u : 6u); return 0; }
        if (!out || !mem.range_accessible(out, 52, PROT_W)) { set_last_error(998); return 0; }  // ERROR_NOACCESS
        Host::FileCall q{Host::FileCall::Kind::Size}; q.handle = file->second; q.args[0] = 1;
        if (!call_file(q)) { set_last_error(q.error ? q.error : 120); return 0; }
        uint8_t info[52] = {};
        const uint32_t attributes = 0x80u, links = 1u, high = q.args[1], low = uint32_t(q.value);  // FILE_ATTRIBUTE_NORMAL
        std::memcpy(info, &attributes, 4);
        Host::FileCall t{Host::FileCall::Kind::Time}; t.handle = file->second; t.args[0] = t.args[1] = t.args[2] = 1;
        if (call_file(t) && t.data.size() >= 24) std::memcpy(info + 4, t.data.data(), 24);  // creation, access, write; zero when unknown
        std::memcpy(info + 28, &kGuestVolumeSerial, 4);
        std::memcpy(info + 32, &high, 4); std::memcpy(info + 36, &low, 4);
        std::memcpy(info + 40, &links, 4);
        std::memcpy(info + 48, &h, 4);  // nFileIndexHigh stays 0
        mem.write_bytes(out, info, 52);
        set_last_error(0);
        return 1; });
    // Module enumeration used by C++ runtimes' diagnostics paths:
    // answer "not available" the way the API does on a real failure.
    reg.add("kernel32.dll", "K32EnumProcessModules", Conv::Stdcall, 4, [this](Cpu&) -> uint32_t { set_last_error(6); return 0; });
    reg.add("kernel32.dll", "GetLogicalProcessorInformationEx", Conv::Stdcall, 3, [this](Cpu&) -> uint32_t { set_last_error(122); return 0; });
    // Documented: a found module gains a reference like LoadLibrary unless UNCHANGED_REFCOUNT (0x2); PIN (0x1) keeps it loaded.
    auto pin_module=[this](uint32_t base,uint32_t flags){if(base==image_base)return;for(auto& kv:dlls)if(kv.second.image.base==base){if(!(flags&2))kv.second.refs++;if(flags&1)kv.second.refs=0x7fffffffu;return;}};  // shortcut: pin is a huge refcount, FreeLibrary only decrements
    // BOOL GetModuleHandleExW(DWORD dwFlags, LPCWSTR lpModuleName, HMODULE *phModule)
    // (libsrc/winbase.h): three parameters — flags, name, out handle. The
    // documented flag contract (Bugbot 4559749437): NULL name means the main
    // module (the exe's base); GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS (0x4)
    // treats lpModuleName as an address and answers the module containing it;
    // UNCHANGED_REFCOUNT (0x2) and PIN (0x1) only affect refcounting, which
    // this surface's FreeLibrary never unmaps anyway. A lookup that misses
    // writes NULL and fails, as Windows does.
    reg.add("kernel32.dll", "GetModuleHandleExW", Conv::Stdcall, 3, [this,pin_module](Cpu& c) -> uint32_t {
        uint32_t flags = c.arg(0), p = c.arg(1), out = c.arg(2);
        uint32_t base = 0;
        if (flags & 4) {  // FROM_ADDRESS: find the module containing the address
            if (in_exe_image(p)) base = image_base;
            else for (auto& kv : dlls) {
                if (p >= kv.second.image.base && p < kv.second.image.base + kv.second.image.size) { base = kv.second.image.base; break; }
            }
        } else if (!p) {  // NULL name: the main module
            base = image_base;
        } else {
            std::string n;
            for (uint32_t i = 0;; ++i) { uint16_t w = uint16_t(mem.r(p + i * 2, 2)); if (!w) break; n.push_back(char(w & 0xff)); }
            base = module_by_name(n, c.thunks);
        }
        if (base) pin_module(base, flags);
        if (out) mem.w32(out, base);
        if (!base) set_last_error(126);  // ERROR_MOD_NOT_FOUND, as Windows answers
        return base ? 1 : 0;
    });
    reg.add("kernel32.dll", "GetModuleHandleExA", Conv::Stdcall, 3, [this,pin_module](Cpu& c) -> uint32_t {
        uint32_t flags=c.arg(0), p=c.arg(1), out=c.arg(2), base=0;
        if(flags&4){
            if(in_exe_image(p))base=image_base;
            else for(const auto& kv:dlls)if(p>=kv.second.image.base&&p<kv.second.image.base+kv.second.image.size){base=kv.second.image.base;break;}
        }else if(!p)base=image_base;
        else base=module_by_name(str(p),c.thunks);
        if(base)pin_module(base,flags);
        if(out)mem.w32(out,base);
        if(!base)set_last_error(126);
        return base?1u:0u;
    });
    // Time/clock queries the C++ runtime's once-init and this_thread use.
    reg.add("kernel32.dll", "QueryUnbiasedInterruptTime", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        uint32_t p = c.arg(0); if (p) { mem.w32(p, 0x00200000u); mem.w32(p + 4, 0); } return 1; });
    // RtlUnwind walks the live FS:[0] registration chain and invokes each language handler
    // with EXCEPTION_UNWINDING, like the real x86 routine, for every frame strictly before
    // the target; the target's own handler is not called and x64's TARGET_UNWIND is never set.
    // The x86 record/CONTEXT/dispatcher blocks live in checked guest memory, and
    // unsupported handler dispositions fail loudly rather than skipping frames.
    auto rtl_unwind = [this](Cpu& c) -> uint32_t {
        uint32_t target=c.arg(0), target_ip=c.arg(1), record=c.arg(2), return_value=c.arg(3);
        // target==0 unwinds the whole chain; target_ip==0 returns to RtlUnwind's own caller.
        uint32_t return_eip=mem.r32(c.reg[ESP]), caller_esp=c.reg[ESP]+20, saved_esp=c.reg[ESP];
        if(!c.fs_base||target==0xffffffffu)
            throw Fault(FaultKind::Unsupported,c.eip,target,"RtlUnwind: requires a TEB and a target frame on the SEH chain");
        std::vector<std::pair<uint32_t,uint32_t>> frames; uint32_t frame=mem.r32(c.fs_base);
        bool found=!target;
        for(unsigned count=0;count<1024&&frame!=0xffffffffu;++count){
            if(target&&frame==target){found=true;break;}  // the target's own handler is not called
            for(const auto& seen:frames)if(seen.first==frame)throw Fault(FaultKind::Unsupported,c.eip,frame,"RtlUnwind: cyclic SEH registration chain");
            uint32_t next=mem.r32(frame),handler=mem.r32(frame+4);if(!handler)throw Fault(FaultKind::Unsupported,c.eip,frame,"RtlUnwind: null SEH handler");
            frames.push_back({frame,handler});frame=next;
        }
        if(!found)throw Fault(FaultKind::Unsupported,c.eip,target,"RtlUnwind: target frame is not on the guest SEH chain");
        // Which live call() frames does this unwind leave? A handler call of dispatch_exception (its
        // entry ESP is the dispatch scratch) is guest code run on the host's behalf and is abandoned
        // with its dispatch, so recovery code never returns into that dead call(). That includes a
        // handler that raised again and unwound past both dispatches. Any other call() is a host
        // callback whose C++ frame cannot be abandoned: refused. A target inside the handler's own
        // stack (a local unwind) leaves nothing and just resumes in place. target==0 leaves the
        // innermost dispatch only.
        size_t left=0; uint32_t host_entry=0;
        if(!target)left=c.in_seh_handler()?1:0;
        else for(size_t i=c.call_entry_esps.size();i--;){
            const uint32_t entry=c.call_entry_esps[i];
            if(target<entry)break;
            if(left<c.seh_frames.size()&&entry==c.seh_frames[c.seh_frames.size()-1-left].esp){++left;continue;}
            host_entry=entry;break;
        }
        if(host_entry)
            throw Fault(FaultKind::Unsupported,c.eip,target,"RtlUnwind: cannot unwind across a host callback frame (target "+Cpu::hex32(target)+", host call entry "+Cpu::hex32(host_entry)+")");
        // Record/CONTEXT/dispatcher live on the guest stack below the handler frames, not the heap.
        uint32_t scratch=(saved_esp-256-832)&~15u;
        if(scratch<saved_esp)c.grow_stack(scratch,832);  // nested dispatches can leave it below the committed limit
        if(!mem.range_accessible(scratch,832,PROT_W))throw Fault(FaultKind::AccessViolation,c.eip,scratch,"RtlUnwind: no guest stack for unwind scratch");
        uint32_t own_record=scratch+752,context=scratch,dispatcher=scratch+716;
        for(uint32_t i=0;i!=832;i+=4)mem.w32(scratch+i,0);
        if(!record){record=own_record;mem.w32(record,0xC0000027u);}
        mem.w32(context,0x00010007u);mem.w32(context+156,c.reg[EDI]);mem.w32(context+160,c.reg[ESI]);mem.w32(context+164,c.reg[EBX]);
        mem.w32(context+168,c.reg[EDX]);mem.w32(context+172,c.reg[ECX]);mem.w32(context+176,c.reg[EAX]);mem.w32(context+180,c.reg[EBP]);
        mem.w32(context+184,c.eip);mem.w32(context+192,c.eflags);mem.w32(context+196,c.reg[ESP]);
        uint32_t prior_flags=mem.r32(record+4);
        c.reg[ESP]=scratch;  // handler frames grow below the unwind scratch
        for(const auto& entry:frames){
            uint32_t current=entry.first,handler=entry.second,next=mem.r32(current);
            if(mem.r32(c.fs_base)!=current)throw Fault(FaultKind::Unsupported,c.eip,current,"RtlUnwind: handler changed the SEH chain (collided unwind unsupported)");
            mem.w32(record+4,prior_flags|2u|(target?0u:4u));
            mem.w32(dispatcher,c.eip);mem.w32(dispatcher+4,image_base);mem.w32(dispatcher+8,0);mem.w32(dispatcher+12,current);
            mem.w32(dispatcher+16,target_ip);mem.w32(dispatcher+20,context);mem.w32(dispatcher+24,handler);mem.w32(dispatcher+28,0);mem.w32(dispatcher+32,0);
            uint32_t disposition=c.call(handler,{record,current,context,dispatcher});
            if(disposition!=1u)throw Fault(FaultKind::Unsupported,c.eip,current,"RtlUnwind: handler disposition is not CONTINUE_SEARCH");
            mem.w32(c.fs_base,next);
        }
        mem.w32(c.fs_base,target?target:0xffffffffu);c.reg[EAX]=return_value;
        // stdcall return state: the 4 arguments are popped and the callee-saved registers are the caller's.
        c.resume_at(target_ip?target_ip:return_eip,caller_esp);
        if(left)throw Cpu::SehTransfer{unsigned(left-1)};
        return 0;
    };
    reg.add("kernel32.dll","RtlUnwind",Conv::Stdcall,4,rtl_unwind);
    reg.add("ntdll.dll","RtlUnwind",Conv::Stdcall,4,rtl_unwind);
    // RaiseFailFastException: a fatal runtime error (fail-fast); end the run
    // with the crash exit code instead of continuing with broken state.
    reg.add("kernel32.dll", "RaiseFailFastException", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t { do_exit(c, 0x0DEAD10Cu); return 0; });
    // Console output: WriteConsoleW is the wide path WriteFile takes for a
    // console handle; the UTF-16 buffer is narrowed (the surface's output is
    // ASCII, as the module names it serves are).
    reg.add("kernel32.dll", "WriteConsoleW", Conv::Stdcall, 5, [this](Cpu& c) -> uint32_t {
        uint32_t handle = c.arg(0), buf = c.arg(1), n = c.arg(2), written = c.arg(3);
        if (handle != Host::H_STDOUT && handle != Host::H_STDERR) { set_last_error(6); return 0; }
        std::string s;
        for (uint32_t i = 0; i < n; ++i) s.push_back(char(mem.r(buf + i * 2, 2) & 0xff));
        emit(handle == Host::H_STDOUT ? 1 : 2, s);
        if (written) mem.w32(written, n);
        return 1; });
    // ANSI form of the same stdout/stderr path; the guest's bytes are written as they are.
    reg.add("kernel32.dll", "WriteConsoleA", Conv::Stdcall, 5, [this](Cpu& c) -> uint32_t {
        uint32_t handle = c.arg(0), buf = c.arg(1), n = c.arg(2), written = c.arg(3);
        if (handle != Host::H_STDOUT && handle != Host::H_STDERR) { set_last_error(6); return 0; }
        if (n > (1u << 24) || (n && !buf)) { set_last_error(87); return 0; }
        auto bytes = n ? mem.read_bytes(buf, n) : std::vector<uint8_t>{};
        emit(handle == Host::H_STDOUT ? 1 : 2, std::string(bytes.begin(), bytes.end()));
        if (written) mem.w32(written, n);
        return 1; });
    reg.add("kernel32.dll", "SetUnhandledExceptionFilter", Conv::Stdcall, 1, [](Cpu& c) -> uint32_t {
        uint32_t previous = c.unhandled_filter; c.unhandled_filter = c.arg(0); return previous; });
    reg.add("kernel32.dll", "UnhandledExceptionFilter", Conv::Stdcall, 1, [](Cpu& c) -> uint32_t {
        uint32_t info = c.arg(0);
        if (!c.unhandled_filter || !info || c.unhandled_filter_active) return 1;  // EXCEPTION_EXECUTE_HANDLER
        c.unhandled_filter_active = true;
        uint32_t verdict;
        try { verdict = c.call(c.unhandled_filter, {info}); } catch (...) { c.unhandled_filter_active = false; throw; }
        c.unhandled_filter_active = false;
        return verdict ? verdict : 1; });  // CONTINUE_SEARCH: with no debugger Windows executes the handler
    // RaiseException/RtlRaiseException walk the guest FS:[0] chain, then the top-level filter.
    // A handler that continues restores the CONTEXT; one that unwinds already moved EIP/ESP.
    auto raise_guest = [](Cpu& c, uint32_t code, uint32_t flags, uint32_t nparams, const uint32_t* params, uint32_t return_eip, uint32_t caller_esp) -> uint32_t {
        if (c.dispatch_exception(code, flags, return_eip, nparams, params, caller_esp)) { c.host_transfer_requested = true; return 0; }
        throw Fault(FaultKind::Unsupported, return_eip, code, "unhandled guest exception " + Cpu::hex32(code) + " (no FS:[0] handler or top-level filter continued it; "
                    + std::to_string(c.seh_walked) + " handlers returned CONTINUE_SEARCH, last " + Cpu::hex32(c.seh_last_handler) + ")");
    };
    reg.add("kernel32.dll", "RaiseException", Conv::Stdcall, 4, [this, raise_guest](Cpu& c) -> uint32_t {
        uint32_t code = c.arg(0), flags = c.arg(1) & 1u, n = c.arg(2), args = c.arg(3), params[15] = {};
        n = args ? std::min(n, 15u) : 0;
        for (uint32_t i = 0; i != n; ++i) params[i] = mem.r32(args + 4 * i);
        return raise_guest(c, code, flags, n, params, mem.r32(c.reg[ESP]), c.reg[ESP] + 20); });
    reg.add("ntdll.dll", "RtlRaiseException", Conv::Stdcall, 1, [this, raise_guest](Cpu& c) -> uint32_t {
        uint32_t rec = c.arg(0), params[15] = {};
        if (!rec) throw Fault(FaultKind::Unsupported, c.eip, 0, "RtlRaiseException: null EXCEPTION_RECORD");
        uint32_t code = mem.r32(rec), flags = mem.r32(rec + 4) & 1u, n = std::min(mem.r32(rec + 16), 15u);
        for (uint32_t i = 0; i != n; ++i) params[i] = mem.r32(rec + 20 + 4 * i);
        // Like the real routine, ExceptionAddress is the caller's return address, which is also where a continue resumes.
        return raise_guest(c, code, flags, n, params, mem.r32(c.reg[ESP]), c.reg[ESP] + 8); });
    reg.add("kernel32.dll", "MulDiv", Conv::Stdcall, 3, [](Cpu& c) -> uint32_t {
        int64_t product=int64_t(int32_t(c.arg(0)))*int32_t(c.arg(1)); int32_t divisor=int32_t(c.arg(2));
        if(!divisor)return 0xffffffffu;
        bool negative=(product<0)!=(divisor<0);uint64_t numerator=uint64_t(product<0?-product:product);
        uint64_t denominator=uint64_t(divisor<0?-int64_t(divisor):divisor);
        uint64_t rounded=(numerator+denominator/2)/denominator;
        if(rounded>(negative?0x80000000ull:0x7fffffffull))return 0xffffffffu;
        return uint32_t(negative?-int64_t(rounded):int64_t(rounded));
    });
    // GetVersion packs major in the low byte and minor in the next: 10.0.19045.
    reg.add("kernel32.dll", "GetVersion", Conv::Stdcall, 0, [](Cpu&) -> uint32_t { return 0x4A65000Au; });
    reg.add("kernel32.dll", "GetVersionExA", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        uint32_t p = c.arg(0); if (!p) return 0;
        uint32_t cb = mem.r32(p); if (cb < 148) { set_last_error(122); return 0; }
        mem.w32(p + 4, 10); mem.w32(p + 8, 0); mem.w32(p + 12, 19045); mem.w32(p + 16, 2);
        // OSVERSIONINFOA: the five dwords, then szCSDVersion[128] at offset 20,
        // so the struct is 148 bytes. OSVERSIONINFOEXA appends wServicePackMajor,
        // wServicePackMinor, wSuiteMask, wProductType and wReserved (156 bytes).
        // Nothing is written past the size the caller declared.
        std::string cs = "Service Pack 0";
        mem.write_bytes(p + 20, cs.c_str(), uint32_t(cs.size() + 1));
        if (cb >= 156) {
            mem.w(p + 148, 0, 2);  // wServicePackMajor
            mem.w(p + 150, 0, 2);  // wServicePackMinor
            mem.w(p + 152, 0, 2);  // wSuiteMask
            mem.w(p + 154, 1, 2);  // wProductType: VER_NT_WORKSTATION
            mem.w8(p + 155, 0);    // wReserved
        }
        return 1; });
    reg.add("kernel32.dll", "GetVersionExW", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        uint32_t p = c.arg(0); if (!p) return 0;
        uint32_t cb = mem.r32(p); if (cb < 276) { set_last_error(122); return 0; }
        mem.w32(p + 4, 10); mem.w32(p + 8, 0); mem.w32(p + 12, 19045); mem.w32(p + 16, 2);
        const char* cs = "Service Pack 0";
        for (uint32_t i = 0; cs[i]; ++i) mem.w(p + 20 + i * 2, uint8_t(cs[i]), 2);
        mem.w(p + 20 + uint32_t(std::strlen(cs)) * 2, 0, 2);
        if (cb >= 284) {
            mem.w(p + 276, 0, 2); mem.w(p + 278, 0, 2); mem.w(p + 280, 0, 2);
            mem.w8(p + 282, 1); mem.w8(p + 283, 0);
        }
        return 1;
    });
    // Physical host memory is not a truthful proxy for the guest's virtual
    // address-space limits; expose the documented unsupported error instead.
    reg.add("kernel32.dll", "GlobalMemoryStatusEx", Conv::Stdcall, 1, [this](Cpu&) -> uint32_t { set_last_error(120); return 0; });
    auto format_locale = [this](bool date, Cpu& c) -> uint32_t {
        Host::LocaleCall q; q.date=date; q.locale=c.arg(0); q.flags=c.arg(1);
        q.has_system_time=c.arg(2)!=0; q.has_format=c.arg(3)!=0; q.has_output_buffer=c.arg(4)!=0; q.buffer_chars=int32_t(c.arg(5));
        if(q.has_system_time) for(unsigned i=0;i<8;++i) q.system_time[i]=uint16_t(mem.r(c.arg(2)+i*2,2));
        if(q.has_format) q.format=wstr(c.arg(3));
        if(!host.locale_call){set_last_error(120);return 0;}
        host.locale_call(q);
        if(!q.succeeded){set_last_error(q.error?q.error:87);return 0;}
        if(q.result>0&&c.arg(4)&&q.buffer_chars>0){if(q.data.size()!=size_t(q.result)*2){set_last_error(87);return 0;}mem.write_bytes(c.arg(4),q.data.data(),uint32_t(q.data.size()));}
        return uint32_t(q.result);
    };
    reg.add("kernel32.dll", "GetTimeFormatW", Conv::Stdcall, 6, [format_locale](Cpu& c) -> uint32_t { return format_locale(false,c); });
    reg.add("kernel32.dll", "GetDateFormatW", Conv::Stdcall, 6, [format_locale](Cpu& c) -> uint32_t { return format_locale(true,c); });
    reg.add("kernel32.dll", "IsProcessorFeaturePresent", Conv::Stdcall, 1, [](Cpu& c) -> uint32_t {
        // CMPXCHG8B, MMX, SSE, RDTSC, SSE2 and NX: what the interpreter implements.
        switch (c.arg(0)) { case 2: case 3: case 6: case 8: case 10: case 12: return 1u; default: return 0u; } });
    auto nls_input = [this](uint32_t src, int32_t length, uint32_t unit_size, Host::NlsRequest& request) {
        request.input_null = src == 0;
        request.input_length = length;
        if (!src || length < -1) return;
        if (length == -1) {
            if (unit_size == 1) {
                std::string value = str(src);
                request.input.assign(value.begin(), value.end()); request.input.push_back(0);
            } else {
                std::u16string value = wstr(src);
                request.input.resize((value.size() + 1) * 2);
                for (size_t i = 0; i < value.size(); ++i) { request.input[i * 2] = uint8_t(value[i]); request.input[i * 2 + 1] = uint8_t(value[i] >> 8); }
            }
        } else if (uint64_t(uint32_t(length)) * unit_size <= (1u << 24)) {
            request.input = mem.read_bytes(src, uint32_t(length) * unit_size);
        } else throw Fault(FaultKind::AccessViolation, 0, src, "NLS input exceeds copy limit");
    };
    reg.add("kernel32.dll", "IsValidCodePage", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        uint32_t cp = c.arg(0);
        if (host.nls_call) {
            Host::NlsRequest request{}; request.operation = Host::NlsOperation::IsValidCodePage; request.code_page = cp;
            Host::NlsResponse response = host.nls_call(request); if (!response.result) set_last_error(response.last_error); return response.result;
        }
        return cp == 20127 || cp == 28591 ? 1u : 0u;
    });
    reg.add("kernel32.dll", "GetACP", Conv::Stdcall, 0, [](Cpu&) -> uint32_t { return 1252; });
    reg.add("kernel32.dll", "GetOEMCP", Conv::Stdcall, 0, [](Cpu&) -> uint32_t { return 437; });
    reg.add("kernel32.dll", "GetCPInfo", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        uint32_t cp = c.arg(0), p = c.arg(1); if (!p) { set_last_error(87); return 0; }
        if (host.nls_call) {
            Host::NlsRequest request{}; request.operation = Host::NlsOperation::GetCPInfo; request.code_page = cp;
            Host::NlsResponse response = host.nls_call(request); if (!response.result) set_last_error(response.last_error);
            if (response.result && response.output.size() == 20) copy_out(p, response.output.data(), 20);
            return response.result;
        }
        mem.w32(p, cp == 65001 ? 4u : 1u); mem.w8(p + 4, '?'); mem.w8(p + 5, 0);
        for (int i = 6; i < 18; ++i) mem.w8(p + uint32_t(i), 0);
        return 1; });
    reg.add("kernel32.dll", "MultiByteToWideChar", Conv::Stdcall, 6, [this, nls_input](Cpu& c) -> uint32_t {
        uint32_t cp = c.arg(0), flags = c.arg(1), src = c.arg(2), dst = c.arg(4), cap = c.arg(5);
        int32_t n = int32_t(c.arg(3));
        if (host.nls_call) {
            Host::NlsRequest request{}; request.operation = Host::NlsOperation::MultiByteToWideChar;
            request.code_page = cp; request.flags = flags; request.output_null = dst == 0; request.output_capacity = cap;
            nls_input(src, n, 1, request);
            Host::NlsResponse response = host.nls_call(request); if (!response.result) set_last_error(response.last_error);
            if (response.result && dst && cap && response.output.size() == size_t(response.result) * 2) copy_out(dst, response.output.data(), uint32_t(response.output.size()));
            return response.result;
        }
        (void)cp; std::string s = uint32_t(n) == 0xFFFFFFFFu ? str(src) : std::string();
        if (uint32_t(n) != 0xFFFFFFFFu) { auto b = mem.read_bytes(src, uint32_t(n)); s.assign(b.begin(), b.end()); }
        if (n == -1) s.push_back('\0');
        if (!cap) return uint32_t(s.size());
        if (!dst || cap < s.size()) { set_last_error(dst ? 122 : 87); return 0; }
        for (uint32_t i = 0; i < s.size(); ++i) { mem.w8(dst + i * 2, uint8_t(s[i])); mem.w8(dst + i * 2 + 1, 0); }
        return uint32_t(s.size()); });
    auto nls_output = [this](Host::NlsRequest& request, uint32_t output_ptr, uint32_t expected_bytes) {
        if (!host.nls_call) { set_last_error(87); return 0u; }
        Host::NlsResponse response = host.nls_call(request); if (!response.result) set_last_error(response.last_error);
        const bool sort_key = (request.operation == Host::NlsOperation::LCMapStringW || request.operation == Host::NlsOperation::LCMapStringEx) && (request.flags & 0x400u);
        const uint32_t bytes = expected_bytes == 0xFFFFFFFFu ? response.result * (sort_key || request.operation == Host::NlsOperation::LCMapStringA ? 1u : 2u) : expected_bytes;
        if (response.result && output_ptr && response.output.size() == bytes)
            copy_out(output_ptr, response.output.data(), bytes);
        return response.result;
    };
    auto get_locale_info=[this](Cpu& c,Host::NlsOperation op)->uint32_t { Host::NlsRequest request{};request.operation=op;request.locale=c.arg(0);request.type=c.arg(1);request.output_capacity=c.arg(3);request.output_null=c.arg(2)==0;if(op==Host::NlsOperation::GetLocaleInfoEx){request.locale_name_null=c.arg(0)==0;if(!request.locale_name_null)request.locale_name=wstr(c.arg(0));}if(!host.nls_call){set_last_error(120);return 0;}Host::NlsResponse response=host.nls_call(request);if (!response.result) set_last_error(response.last_error);uint32_t unit=op==Host::NlsOperation::GetLocaleInfoA?1u:2u;if(response.result&&c.arg(2)&&response.output.size()==size_t(response.result)*unit)copy_out(c.arg(2),response.output.data(),uint32_t(response.output.size()));return response.result;};
    reg.add("kernel32.dll","GetLocaleInfoA",Conv::Stdcall,4,[get_locale_info](Cpu& c){return get_locale_info(c,Host::NlsOperation::GetLocaleInfoA);});
    reg.add("kernel32.dll","GetLocaleInfoW",Conv::Stdcall,4,[get_locale_info](Cpu& c){return get_locale_info(c,Host::NlsOperation::GetLocaleInfoW);});
    reg.add("kernel32.dll","GetLocaleInfoEx",Conv::Stdcall,4,[get_locale_info](Cpu& c){return get_locale_info(c,Host::NlsOperation::GetLocaleInfoEx);});
    auto get_lcid = [this](Cpu&, const char* api) -> uint32_t {
#if defined(_WIN32)
        using Fn = LCID (WINAPI*)();
        static HMODULE k32 = LoadLibraryExW(L"kernel32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        FARPROC proc = k32 ? GetProcAddress(k32, api) : nullptr;
        if (!proc) { set_last_error(ERROR_CALL_NOT_IMPLEMENTED); return 0; }
        set_last_error(0); return reinterpret_cast<Fn>(proc)();
#else
        (void)api; set_last_error(120); return 0;
#endif
    };
    reg.add("kernel32.dll","GetUserDefaultLCID",Conv::Stdcall,0,[get_lcid](Cpu& c)->uint32_t{return get_lcid(c,"GetUserDefaultLCID");});
    reg.add("kernel32.dll","GetSystemDefaultLCID",Conv::Stdcall,0,[get_lcid](Cpu& c)->uint32_t{return get_lcid(c,"GetSystemDefaultLCID");});
    reg.add("kernel32.dll","GetThreadLocale",Conv::Stdcall,0,[get_lcid](Cpu& c)->uint32_t{return get_lcid(c,"GetThreadLocale");});
    // EnumSystemLocalesEx(proc, flags, lParam, reserved): the host's full locale list is not exposed through NLS, so only the
    // user's default locale is enumerated. The name is placed on the guest stack above the callback frame, as EnumDisplayMonitors
    // does for its RECT; the callback runs with Cpu::call and enumeration stops when it returns FALSE.
    reg.add("kernel32.dll","EnumSystemLocalesEx",Conv::Stdcall,4,[this](Cpu& c)->uint32_t {
        const uint32_t callback=c.arg(0),flags=c.arg(1),lparam=c.arg(2);
        if(!callback){set_last_error(87);return 0;}
        if(!host.nls_call){set_last_error(120);return 0;}
        Host::NlsRequest request{};request.operation=Host::NlsOperation::GetUserDefaultLocaleName;request.output_capacity=85;request.output_null=false;
        Host::NlsResponse response=host.nls_call(request);if(!response.result){set_last_error(response.last_error);return 0;}
        if(response.output.size()<2||response.output.size()>170){set_last_error(87);return 0;}
        c.reg[ESP]-=192;const uint32_t name=c.reg[ESP];
        copy_out(name,response.output.data(),uint32_t(response.output.size()));c.mem.w(name+uint32_t(response.output.size()),0,2);
        const uint32_t names[]={name};
        for(uint32_t locale:names){if(!c.call(callback,{locale,flags,lparam}))break;}
        c.reg[ESP]+=192;
        return 1;
    });
    reg.add("kernel32.dll","GetUserDefaultLocaleName",Conv::Stdcall,2,[this](Cpu& c)->uint32_t {
        const uint32_t output=c.arg(0),capacity=c.arg(1);
        if(!output||!capacity){set_last_error(87);return 0;}
        if(!host.nls_call){set_last_error(120);return 0;}
        Host::NlsRequest request{};request.operation=Host::NlsOperation::GetUserDefaultLocaleName;
        request.output_capacity=capacity;request.output_null=false;
        Host::NlsResponse response=host.nls_call(request);if (!response.result) set_last_error(response.last_error);
        if(response.result&&!response.output.empty()&&response.output.size()<=size_t(capacity)*2)
            copy_out(output,response.output.data(),uint32_t(response.output.size()));
        else if(response.result){set_last_error(87);return 0;}
        return response.result;
    });
    // GetUserGeoID(GEOCLASS): "If no geographical location identifier has been set for the user, the function
    // returns GEOID_NOT_AVAILABLE" (MS docs, nf-winnls-getusergeoid). A missing host route gets the same value, last error 120.
    reg.add("kernel32.dll","GetUserGeoID",Conv::Stdcall,1,[this](Cpu& c)->uint32_t {
        constexpr uint32_t kGeoIdNotAvailable=0xFFFFFFFFu;
        if(!host.nls_call){set_last_error(120);return kGeoIdNotAvailable;}
        Host::NlsRequest request{};request.operation=Host::NlsOperation::GetUserGeoID;request.type=c.arg(0);
        Host::NlsResponse response=host.nls_call(request);if (!response.result) set_last_error(response.last_error);
        return response.result?response.result:kGeoIdNotAvailable;
    });
    // Guest calls are serialized by the interpreter, matching the existing Interlocked* routes.
    auto slist_init=[this](Cpu& c)->uint32_t {uint32_t h=c.arg(0);mem.w32(h,0);mem.w32(h+4,0);return 0;};
    auto slist_push=[this](Cpu& c)->uint32_t {uint32_t h=c.arg(0),entry=c.arg(1),old=mem.r32(h);mem.w32(entry,old);uint32_t depth=uint32_t(mem.r(h+4,2)),seq=uint32_t(mem.r(h+6,2));mem.w32(h,entry);mem.w(h+4,depth==0xffff?depth:depth+1,2);mem.w(h+6,(seq+1)&0xffff,2);return old;};
    auto slist_pop=[this](Cpu& c)->uint32_t {uint32_t h=c.arg(0),old=mem.r32(h);if(!old)return 0;uint32_t next=mem.r32(old),depth=uint32_t(mem.r(h+4,2)),seq=uint32_t(mem.r(h+6,2));mem.w32(h,next);mem.w(h+4,depth?depth-1:0,2);mem.w(h+6,(seq+1)&0xffff,2);return old;};
    auto slist_flush=[this](Cpu& c)->uint32_t {uint32_t h=c.arg(0),old=mem.r32(h),seq=uint32_t(mem.r(h+6,2));mem.w32(h,0);mem.w(h+4,0,2);mem.w(h+6,(seq+1)&0xffff,2);return old;};
    auto add_slist=[&](const char* dll){reg.add(dll,"InitializeSListHead",Conv::Stdcall,1,slist_init);reg.add(dll,"RtlInitializeSListHead",Conv::Stdcall,1,slist_init);reg.add(dll,"InterlockedPushEntrySList",Conv::Stdcall,2,slist_push);reg.add(dll,"RtlInterlockedPushEntrySList",Conv::Stdcall,2,slist_push);reg.add(dll,"InterlockedPopEntrySList",Conv::Stdcall,1,slist_pop);reg.add(dll,"RtlInterlockedPopEntrySList",Conv::Stdcall,1,slist_pop);reg.add(dll,"InterlockedFlushSList",Conv::Stdcall,1,slist_flush);reg.add(dll,"RtlInterlockedFlushSList",Conv::Stdcall,1,slist_flush);reg.add(dll,"QueryDepthSList",Conv::Stdcall,1,[this](Cpu& c){return uint32_t(mem.r(c.arg(0)+4,2));});reg.add(dll,"RtlQueryDepthSList",Conv::Stdcall,1,[this](Cpu& c){return uint32_t(mem.r(c.arg(0)+4,2));});};
    add_slist("kernel32.dll");add_slist("ntdll.dll");
    auto is_bad_string_ptr = [this](Cpu& c, bool wide) -> uint32_t {
        uint32_t p = c.arg(0), limit = c.arg(1);
        if (!p) return 1;
        if (!limit) return 0;
        limit = std::min(limit, 1u << 20); // same bound as guest string reads
        try {
            for (uint32_t i = 0; i < limit; ++i)
                if (!(wide ? mem.r(p + i * 2, 2) : mem.r8(p + i))) return 0;
        } catch (const Fault&) { return 1; }
        return 0;
    };
    reg.add("kernel32.dll", "IsBadStringPtrA", Conv::Stdcall, 2, [is_bad_string_ptr](Cpu& c) { return is_bad_string_ptr(c, false); });
    reg.add("kernel32.dll", "IsBadStringPtrW", Conv::Stdcall, 2, [is_bad_string_ptr](Cpu& c) { return is_bad_string_ptr(c, true); });
    reg.add("kernel32.dll", "GetStringTypeA", Conv::Stdcall, 5, [this, nls_input, nls_output](Cpu& c) -> uint32_t {
        Host::NlsRequest request{}; request.operation = Host::NlsOperation::GetStringTypeA;
        request.locale = c.arg(0); request.type = c.arg(1); request.output_null = c.arg(4) == 0;
        nls_input(c.arg(2), int32_t(c.arg(3)), 1, request);
        const uint32_t chars = request.input_length == -1 ? uint32_t(request.input.size()) : uint32_t(request.input_length);
        request.output_capacity = chars;
        return nls_output(request, c.arg(4), chars * 2);
    });
    reg.add("kernel32.dll", "GetStringTypeW", Conv::Stdcall, 4, [this, nls_input, nls_output](Cpu& c) -> uint32_t {
        Host::NlsRequest request{}; request.operation = Host::NlsOperation::GetStringTypeW;
        request.type = c.arg(0); request.output_null = c.arg(3) == 0; nls_input(c.arg(1), int32_t(c.arg(2)), 2, request);
        const uint32_t chars = request.input_length == -1 ? uint32_t(request.input.size() / 2) : uint32_t(request.input_length);
        request.output_capacity = chars;
        return nls_output(request, c.arg(3), chars * 2);
    });
    reg.add("kernel32.dll", "GetStringTypeExW", Conv::Stdcall, 5, [this, nls_input, nls_output](Cpu& c) -> uint32_t {
        Host::NlsRequest request{}; request.operation = Host::NlsOperation::GetStringTypeExW;
        request.locale = c.arg(0); request.type = c.arg(1); request.output_null = c.arg(4) == 0;
        nls_input(c.arg(2), int32_t(c.arg(3)), 2, request);
        const uint32_t chars = request.input_length == -1 ? uint32_t(request.input.size() / 2) : uint32_t(request.input_length);
        request.output_capacity = chars;
        return nls_output(request, c.arg(4), chars * 2);
    });
    reg.add("kernel32.dll", "GetStringTypeExA", Conv::Stdcall, 5, [this, nls_input, nls_output](Cpu& c) -> uint32_t {
        Host::NlsRequest request{}; request.operation = Host::NlsOperation::GetStringTypeA;
        request.locale = c.arg(0); request.type = c.arg(1); request.output_null = c.arg(4) == 0;
        nls_input(c.arg(2), int32_t(c.arg(3)), 1, request);
        const uint32_t chars = request.input_length == -1 ? uint32_t(request.input.size()) : uint32_t(request.input_length);
        request.output_capacity = chars;
        return nls_output(request, c.arg(4), chars * 2);
    });
    reg.add("kernel32.dll", "LocaleNameToLCID", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        if (!host.nls_call) { set_last_error(120); return 0; }
        Host::NlsRequest request{}; request.operation = Host::NlsOperation::LocaleNameToLCID; request.flags = c.arg(1);
        request.locale_name_null = c.arg(0) == 0; if (!request.locale_name_null) request.locale_name = wstr(c.arg(0));
        Host::NlsResponse response = host.nls_call(request); if (!response.result) set_last_error(response.last_error);
        return response.result;
    });
    reg.add("kernel32.dll", "LCIDToLocaleName", Conv::Stdcall, 4, [this](Cpu& c) -> uint32_t {
        const uint32_t output = c.arg(1), capacity = c.arg(2);
        if (int32_t(capacity) < 0 || (capacity && !output)) { set_last_error(87); return 0; }
        if (!host.nls_call) { set_last_error(120); return 0; }
        Host::NlsRequest request{}; request.operation = Host::NlsOperation::LCIDToLocaleName; request.locale = c.arg(0);
        request.output_null = output == 0; request.output_capacity = capacity; request.flags = c.arg(3);
        Host::NlsResponse response = host.nls_call(request); if (!response.result) { set_last_error(response.last_error); return 0; }
        if (!capacity) return response.result;
        if (response.output.empty() || response.result > capacity || response.output.size() != size_t(response.result) * 2) { set_last_error(87); return 0; }
        copy_out(output, response.output.data(), uint32_t(response.output.size()));
        return response.result;
    });
    reg.add("kernel32.dll", "IsValidLocaleName", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        if (!host.nls_call) { set_last_error(120); return 0; }
        Host::NlsRequest request{}; request.operation = Host::NlsOperation::IsValidLocaleName;
        request.locale_name_null = c.arg(0) == 0; if (!request.locale_name_null) request.locale_name = wstr(c.arg(0));
        Host::NlsResponse response = host.nls_call(request); if (!response.result) set_last_error(response.last_error);
        return response.result;
    });
    reg.add("kernel32.dll", "LCMapStringA", Conv::Stdcall, 6, [this, nls_input, nls_output](Cpu& c) -> uint32_t {
        Host::NlsRequest request{}; request.operation = Host::NlsOperation::LCMapStringA;
        request.locale = c.arg(0); request.flags = c.arg(1); request.output_capacity = c.arg(5); request.output_null = c.arg(4) == 0;
        nls_input(c.arg(2), int32_t(c.arg(3)), 1, request);
        return nls_output(request, c.arg(4), 0xFFFFFFFFu);
    });
    reg.add("kernel32.dll", "CompareStringA", Conv::Stdcall, 6, [this, nls_input, nls_output](Cpu& c) -> uint32_t {
        Host::NlsRequest request{}; request.operation = Host::NlsOperation::CompareStringA;
        request.locale = c.arg(0); request.flags = c.arg(1); nls_input(c.arg(2), int32_t(c.arg(3)), 1, request);
        Host::NlsRequest second{}; nls_input(c.arg(4), int32_t(c.arg(5)), 1, second);
        request.input2 = std::move(second.input); request.input2_null = second.input_null; request.input2_length = second.input_length;
        return nls_output(request, 0, 0);
    });
    // lstrcmpiA = CompareStringA(LOCALE_USER_DEFAULT, NORM_IGNORECASE) - 2 on NUL-terminated input; 0 on failure.
    reg.add("kernel32.dll", "lstrcmpiA", Conv::Stdcall, 2, [this, nls_input](Cpu& c) -> uint32_t {
        Host::NlsRequest request{}; request.operation = Host::NlsOperation::CompareStringA;
        request.locale = 0x400; request.flags = 1; nls_input(c.arg(0), -1, 1, request);
        Host::NlsRequest second{}; nls_input(c.arg(1), -1, 1, second);
        request.input2 = std::move(second.input); request.input2_null = second.input_null; request.input2_length = second.input_length;
        if (!host.nls_call) { set_last_error(120); return 0; }
        Host::NlsResponse response = host.nls_call(request); if (!response.result) { set_last_error(response.last_error); return 0; }
        return uint32_t(int32_t(response.result) - 2);
    });
    reg.add("kernel32.dll", "LCMapStringW", Conv::Stdcall, 6, [this, nls_input, nls_output](Cpu& c) -> uint32_t {
        Host::NlsRequest request{}; request.operation = Host::NlsOperation::LCMapStringW;
        request.locale = c.arg(0); request.flags = c.arg(1); request.output_capacity = c.arg(5); request.output_null = c.arg(4) == 0;
        nls_input(c.arg(2), int32_t(c.arg(3)), 2, request);
        return nls_output(request, c.arg(4), 0xFFFFFFFFu);
    });
    reg.add("kernel32.dll", "LCMapStringEx", Conv::Stdcall, 9, [this, nls_input, nls_output](Cpu& c) -> uint32_t {
        Host::NlsRequest request{}; request.operation = Host::NlsOperation::LCMapStringEx;
        request.flags = c.arg(1); request.output_capacity = c.arg(5); request.output_null = c.arg(4) == 0;
        request.locale_name_null = c.arg(0) == 0; if (!request.locale_name_null) request.locale_name = wstr(c.arg(0));
        nls_input(c.arg(2), int32_t(c.arg(3)), 2, request);
        return nls_output(request, c.arg(4), 0xFFFFFFFFu);
    });
    reg.add("kernel32.dll", "CompareStringW", Conv::Stdcall, 6, [this, nls_input, nls_output](Cpu& c) -> uint32_t {
        Host::NlsRequest request{}; request.operation = Host::NlsOperation::CompareStringW;
        request.locale = c.arg(0); request.flags = c.arg(1); nls_input(c.arg(2), int32_t(c.arg(3)), 2, request);
        Host::NlsRequest second{}; nls_input(c.arg(4), int32_t(c.arg(5)), 2, second);
        request.input2 = std::move(second.input); request.input2_null = second.input_null; request.input2_length = second.input_length;
        return nls_output(request, 0, 0);
    });
    reg.add("kernel32.dll", "CompareStringEx", Conv::Stdcall, 9, [this, nls_input, nls_output](Cpu& c) -> uint32_t {
        Host::NlsRequest request{}; request.operation = Host::NlsOperation::CompareStringEx;
        request.flags = c.arg(1); request.locale_name_null = c.arg(0) == 0;
        if (!request.locale_name_null) request.locale_name = wstr(c.arg(0));
        nls_input(c.arg(2), int32_t(c.arg(3)), 2, request);
        Host::NlsRequest second{}; nls_input(c.arg(4), int32_t(c.arg(5)), 2, second);
        request.input2 = std::move(second.input); request.input2_null = second.input_null; request.input2_length = second.input_length;
        return nls_output(request, 0, 0);
    });
    reg.add("kernel32.dll", "FoldStringW", Conv::Stdcall, 5, [this, nls_input, nls_output](Cpu& c) -> uint32_t {
        Host::NlsRequest request{}; request.operation = Host::NlsOperation::FoldStringW;
        request.flags = c.arg(0); request.output_capacity = c.arg(4); request.output_null = c.arg(3) == 0;
        nls_input(c.arg(1), int32_t(c.arg(2)), 2, request);
        return nls_output(request, c.arg(3), 0xFFFFFFFFu);
    });
    reg.add("kernel32.dll", "WideCharToMultiByte", Conv::Stdcall, 8, [this, nls_input](Cpu& c) -> uint32_t {
        uint32_t cp = c.arg(0), flags = c.arg(1), src = c.arg(2), dst = c.arg(4), cap = c.arg(5), def = c.arg(6), used = c.arg(7);
        int32_t n = int32_t(c.arg(3));
        if (host.nls_call) {
            Host::NlsRequest request{}; request.operation = Host::NlsOperation::WideCharToMultiByte;
            request.code_page = cp; request.flags = flags; request.output_null = dst == 0; request.output_capacity = cap; request.wants_used_default = used != 0;
            nls_input(src, n, 2, request);
            if (def) {
                Host::NlsRequest cpInfo{}; cpInfo.operation = Host::NlsOperation::GetCPInfo; cpInfo.code_page = cp;
                Host::NlsResponse info = host.nls_call(cpInfo);
                uint32_t defaultCharBytes = info.result && info.output.size() == 20 && info.output[0] == 2 ? 2u : 1u;
                request.default_char = mem.read_bytes(def, defaultCharBytes);
            }
            Host::NlsResponse response = host.nls_call(request); if (!response.result) set_last_error(response.last_error);
            if (response.result && dst && cap && response.output.size() == response.result) copy_out(dst, response.output.data(), response.result);
            if (used) mem.w32(used, response.used_default ? 1u : 0u);
            return response.result;
        }
        std::string s;
        if (uint32_t(n) == 0xFFFFFFFFu) { for (uint32_t i = 0;; ++i) { uint16_t w = uint16_t(mem.r(i * 2 + src, 2)); if (!w) break; s.push_back(char(w & 0xff)); } }
        else for (uint32_t i = 0; i < uint32_t(n); ++i) s.push_back(char(mem.r(src + i * 2, 2) & 0xff));
        if (n == -1) s.push_back('\0');
        if (!cap) return uint32_t(s.size());
        if (!dst || cap < s.size()) { set_last_error(dst ? 122 : 87); return 0; }
        mem.write_bytes(dst, s.data(), uint32_t(s.size()));
        return uint32_t(s.size()); });
    // Heap
    reg.add("kernel32.dll", "GetProcessHeap", Conv::Stdcall, 0, [](Cpu&) -> uint32_t { return 0x50000000u; });
    reg.add("kernel32.dll", "HeapCreate", Conv::Stdcall, 3, [this](Cpu&) -> uint32_t {
        uint32_t h = 0x50000001u + heap_serial++; heap_handles[h] = 0; return h; });
    reg.add("kernel32.dll", "HeapDestroy", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t { heap_handles.erase(c.arg(0)); return 1; });
    reg.add("kernel32.dll", "HeapAlloc", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t {
        uint32_t n = c.arg(2);
        uint32_t p = heap.try_alloc(n);
        if (!p) { set_last_error(8); return 0; }
        if (c.arg(1) & 8) heap.zero_range(p, p + n);  // HEAP_ZERO_MEMORY
        return p; });
    reg.add("kernel32.dll", "HeapFree", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t { heap.release(c.arg(2)); return 1; });
    reg.add("kernel32.dll", "HeapReAlloc", Conv::Stdcall, 4, [this](Cpu& c) -> uint32_t {
        uint32_t p = heap.try_realloc(c.arg(2), c.arg(3), c.arg(1)); if (!p) set_last_error(8); return p; });
    reg.add("kernel32.dll", "HeapSize", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t { return heap.requested_size_of(c.arg(2)); });
    // Guest heap keeps no walkable block list: a NULL block validates the heap, an address must be a live allocation.
    reg.add("kernel32.dll", "HeapValidate", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t {
        if (!c.arg(2) || heap.live(c.arg(2))) return 1;
        set_last_error(487); return 0; });
    reg.add("kernel32.dll", "HeapWalk", Conv::Stdcall, 2, [this](Cpu&) -> uint32_t { set_last_error(120); return 0; });
    reg.add("kernel32.dll", "HeapCompact", Conv::Stdcall, 2, [this](Cpu&) -> uint32_t { set_last_error(120); return 0; });
    // FALSE when every page of [lp, lp+ucb) is mapped; no per-page protection is modelled.
    reg.add("kernel32.dll", "IsBadReadPtr", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        const uint64_t start = c.arg(0), size = c.arg(1);
        if (!size) return 0;
        if (start + size > 0x100000000ull) return 1;
        for (uint64_t a = start & ~0xfffull; a < start + size; a += 0x1000) if (!mem.mapped(uint32_t(a))) return 1;
        return 0; });
    reg.add("kernel32.dll", "HeapSetInformation", Conv::Stdcall, 4, [this](Cpu& c) -> uint32_t {
        uint32_t h = c.arg(0), info = c.arg(1), buffer = c.arg(2), size = c.arg(3);
        if ((h && h != 0x50000000u && !heap_handles.count(h)) ||
            (info == 0 && (!buffer || size != 4)) ||
            (info == 1 && (buffer || size != 0)) || info > 1) { set_last_error(87); return 0; }
        if (info == 0) {
            uint32_t compatibility = mem.r32(buffer);
            if (compatibility != 0 && compatibility != 2) { set_last_error(87); return 0; }
        }
        set_last_error(0); return 1;
    });
    reg.add("kernel32.dll", "HeapQueryInformation", Conv::Stdcall, 5, [this](Cpu& c) -> uint32_t {
        uint32_t h = c.arg(0), info = c.arg(1), buffer = c.arg(2), size = c.arg(3), returned = c.arg(4);
        if ((h && h != 0x50000000u && !heap_handles.count(h)) || info != 0 || !buffer || size < 4) {
            set_last_error(87); return 0;
        }
        mem.w32(buffer, 2);  // HEAP_COMPATIBILITY_INFORMATION: LFH enabled
        if (returned) mem.w32(returned, 4);
        set_last_error(0); return 1;
    });
    reg.add("kernel32.dll", "LocalAlloc", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        uint32_t p = heap.try_alloc(c.arg(1)); if (!p) set_last_error(8); return p; });
    reg.add("kernel32.dll", "LocalFree", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t { heap.release(c.arg(0)); return 0; });
    reg.add("kernel32.dll", "GlobalAlloc", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        uint32_t p = heap.try_alloc(c.arg(1)); if (!p) set_last_error(8); return p; });
    reg.add("kernel32.dll", "GlobalFree", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t { heap.release(c.arg(0)); return 0; });
    // Virtual memory
    reg.add("kernel32.dll", "VirtualAlloc", Conv::Stdcall, 4, [this](Cpu& c) -> uint32_t {
        // Supported: MEM_COMMIT 0x1000, MEM_RESERVE 0x2000 (with the MEM_TOP_DOWN 0x100000 hint, ignored) and a
        // lone MEM_RESET 0x80000. Anything else, including type 0, is ERROR_INVALID_PARAMETER.
        uint32_t req = c.arg(0), size = c.arg(1), type = c.arg(2), prot = c.arg(3);
        const bool commit = (type & 0x1000u) != 0, reserve = (type & 0x2000u) != 0, reset = type == 0x80000u;
        if (!reset && ((!commit && !reserve) || (type & ~0x103000u))) { set_last_error(87); return 0; }
        uint8_t access = (prot & 0x01) ? 0 : PROT_R;
        if (prot & (0x04 | 0x08 | 0x40 | 0x80)) access |= PROT_W;
        if (prot & (0x10 | 0x20 | 0x40 | 0x80)) access |= PROT_X;
        auto commit_pages = [&](uint64_t first, uint64_t end) {  // map what is missing, re-protect what is mapped
            for (uint64_t a = first; a < end; a += 0x1000u) {
                if (!mem.mapped(uint32_t(a))) mem.map(uint32_t(a), 0x1000u, access);
                else mem.protect(uint32_t(a), 0x1000u, access);
            }
        };
        if (reset && !req) { set_last_error(87); return 0; }
        if (req) {
            // Pages covering [req, req + size); the arithmetic is 64-bit so a huge size cannot wrap.
            const uint64_t first = req & ~0xfffu, end = (uint64_t(req) + (size ? size : 1u) + 0xfffu) & ~uint64_t(0xfffu);
            if (end > Memory::ADDRESS_SPACE_SIZE) { set_last_error(487); return 0; }
            if (reserve) {
                // A new reservation starts on a 64 KiB boundary, may not touch any region or mapped page, and
                // never silently lands somewhere else: the caller asked for this address.
                const uint32_t base = req & ~0xffffu;
                if (base < 0x10000u || !virtual_range_free(base, uint32_t(end - base))) { set_last_error(487); return 0; }
                virtual_alloc[base] = uint32_t(end - base);
                if (!commit) return base;
                commit_pages(first, end);
                return uint32_t(first);
            }
            // MEM_COMMIT or MEM_RESET only: inside one reservation, including pages an earlier MEM_DECOMMIT dropped.
            auto region = virtual_region_at(uint32_t(first));
            if (region != virtual_alloc.end()) {
                if (end > uint64_t(region->first) + region->second) { set_last_error(487); return 0; }
            } else {
                // Outside any reservation only memory that is already mapped (stack, image, heap pages the
                // interpreter owns) may be re-protected; unmapped pages are free and cannot be committed.
                for (uint64_t a = first; a < end; a += 0x1000u)
                    if (!mem.mapped(uint32_t(a))) { set_last_error(487); return 0; }
            }
            if (reset) {  // MEM_RESET discards contents; the interpreter keeps them, which is a valid answer
                for (uint64_t a = first; a < end; a += 0x1000u)
                    if (!mem.mapped(uint32_t(a))) { set_last_error(487); return 0; }
                return uint32_t(first);
            }
            commit_pages(first, end);
            return uint32_t(first);
        }
        uint64_t want64 = (uint64_t(size) + 0xfffu) & ~uint64_t(0xfffu);  // 64-bit: a size near 4 GiB must not wrap to 0
        if (!want64) want64 = 0x1000;
        if (want64 >= Memory::ADDRESS_SPACE_SIZE) { set_last_error(8); return 0; }
        uint32_t want = uint32_t(want64);
        uint32_t p = virtual_find(want);
        if (!p) { set_last_error(8); return 0; }
        if (commit) mem.map(p, want, access);  // a lone MEM_RESERVE records the range and maps nothing
        virtual_alloc[p] = want;
        if (p == virtual_hint(virtual_top)) virtual_top = virtual_hint(virtual_span_end(p, want));
        return p; });
    reg.add("kernel32.dll", "VirtualFree", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t {
        uint32_t addr = c.arg(0), size = c.arg(1), type = c.arg(2);
        auto region = virtual_region_at(addr);
        if (region == virtual_alloc.end()) { set_last_error(487); return 0; }
        const uint32_t base = region->first, reserved = region->second;
        if (type == 0x8000u) {  // MEM_RELEASE: whole allocation, by its base, with dwSize 0
            if (size || addr != base) { set_last_error(87); return 0; }
            if (invalidate_dbt) invalidate_dbt(base, reserved);
            mem.unmap(base, reserved);
            virtual_alloc.erase(region);
            virtual_top = std::min(virtual_hint(virtual_top), virtual_hint(base));
            return 1;
        }
        if (type == 0x4000u) {  // MEM_DECOMMIT: page-aligned sub-range; the reservation stays
            if (!size && addr != base) { set_last_error(87); return 0; }
            uint64_t first = size ? (addr & ~0xfffu) : base, end = size ? (uint64_t(addr) + size + 0xfffu) & ~uint64_t(0xfffu) : uint64_t(base) + reserved;
            if (first < base || end > uint64_t(base) + reserved) { set_last_error(487); return 0; }
            if (invalidate_dbt) invalidate_dbt(uint32_t(first), uint32_t(end - first));
            mem.unmap(uint32_t(first), uint32_t(end - first));
            return 1;
        }
        set_last_error(87); return 0; });
    reg.add("kernel32.dll", "VirtualProtect", Conv::Stdcall, 4, [this](Cpu& c) -> uint32_t {
        uint32_t a = c.arg(0) & ~0xfffu, n = (c.arg(1) + 0xfffu) & ~0xfffu, prot = c.arg(2), old = c.arg(3);
        // Page-protection flags (winnt.h): 0x02 READONLY, 0x04 READWRITE,
        // 0x08 WRITECOPY, 0x10 EXECUTE, 0x20 EXECUTE_READ, 0x40
        // EXECUTE_READWRITE, 0x80 EXECUTE_WRITECOPY. mingw's
        // _mark_section_writable passes PAGE_EXECUTE_READWRITE (0x40): a
        // check for only 0x04/0x20 drops X and the return into .text faults.
        uint8_t p = PROT_R;
        if (prot & 0x04 || prot & 0x08 || prot & 0x40 || prot & 0x80) p |= PROT_W;
        if (prot & 0x10 || prot & 0x20 || prot & 0x40 || prot & 0x80) p |= PROT_X;
        if (!n) n = 0x1000;
        // lpflOldProtect is the first page's real protection: a fixed READWRITE
        // answer turns a guest's restore of an RX page into a real change that
        // drops X and invalidates its code. Copy-on-write reads as WRITECOPY.
        uint8_t was = mem.protect_of(a), x = was & PROT_X;
        uint32_t old_prot = (was & PROT_W) ? (x ? 0x40u : 0x04u) : (was & PROT_COW) ? (x ? 0x80u : 0x08u) : (x ? 0x20u : 0x02u);
        try { mem.protect(a, n, p); } catch (...) { set_last_error(487); return 0; }
        if (old) mem.w32(old, old_prot);
        return 1; });
    reg.add("kernel32.dll", "VirtualQuery", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t {
        uint32_t a = c.arg(0), p = c.arg(1); if (!p) return 0;
        uint32_t base = a & ~0xfffu, size = 0x1000;
        // The real per-page protection: callers (mingw's pseudo-relocator)
        // skip their own VirtualProtect when the answer says the page is
        // already writable, so a blanket READWRITE answer makes their next
        // write fault.
        uint8_t pr = mem.mapped(a) ? mem.protect_of(a) : 0;
        uint32_t win = 0x04;  // PAGE_READWRITE is the sane default
        if (!mem.mapped(a)) win = 0;  // free: State MEM_FREE below
        else if (!(pr & PROT_W)) win = (pr & PROT_X) ? 0x20 /*PAGE_EXECUTE_READ*/ : 0x02 /*PAGE_READONLY*/;
        else if (pr & PROT_X) win = 0x40 /*PAGE_EXECUTE_READWRITE*/;
        // AllocationProtect (mbi+8) must NOT read as already-fully-writable:
        // mingw's _mark_section_writable skips its VirtualProtect when this
        // field says EXECUTE_READWRITE, then its pseudo-reloc memcpy faults.
        // Real images allocate as writecopy (0x80); report that.
        // MEMORY_BASIC_INFORMATION32: BaseAddress(0) AllocationBase(4)
        // AllocationProtect(8) RegionSize(12) State(16) Protect(20) Type(24).
        uint32_t allocation_base = base, alloc_protect = win ? 0x80u : 0u, state = mem.mapped(a) ? 0x1000u : 0x10000u;  // MEM_COMMIT / MEM_FREE
        auto region = virtual_region_at(a);
        if (region != virtual_alloc.end()) {
            // Inside a VirtualAlloc reservation: pages the guest decommitted or never committed are MEM_RESERVE,
            // never MEM_FREE, and the region runs over the following pages that share state and protection.
            allocation_base = region->first;
            if (!mem.mapped(a)) { state = 0x2000u; alloc_protect = 0x04u; }  // MEM_RESERVE
            const uint64_t region_end = uint64_t(region->first) + region->second;
            uint64_t end = uint64_t(base) + 0x1000u;
            while (end < region_end && mem.mapped(uint32_t(end)) == mem.mapped(a) && (!mem.mapped(a) || mem.protect_of(uint32_t(end)) == pr)) end += 0x1000u;
            size = uint32_t(end - base);
        }
        // The process stack is one MEM_PRIVATE reservation [stack_reserve_base, stack_top): committed pages, the guard page
        // and the still-reserved pages below it. Callers derive the stack floor from AllocationBase.
        const uint32_t stack_stop = mem.stack_top ? mem.stack_top : (mem.stack_reserve_base ? STACK_TOP : 0u);
        const bool in_stack = region == virtual_alloc.end() && mem.stack_reserve_base != 0 && a >= mem.stack_reserve_base && a < stack_stop;
        if (in_stack) {
            allocation_base = mem.stack_reserve_base; alloc_protect = 0x04u;  // PAGE_READWRITE
            uint64_t end = uint64_t(base) + 0x1000u;
            if (mem.mapped(a)) {
                state = 0x1000u;  // MEM_COMMIT
                while (end < stack_stop && mem.mapped(uint32_t(end)) && mem.protect_of(uint32_t(end)) == pr) end += 0x1000u;
            } else if (mem.stack_guard != 0 && base == mem.stack_guard) {
                state = 0x1000u; win = 0x104u;  // MEM_COMMIT, PAGE_READWRITE | PAGE_GUARD
            } else {
                state = 0x2000u; win = 0;  // MEM_RESERVE
                while (end < stack_stop && !mem.mapped(uint32_t(end)) && !(mem.stack_guard != 0 && end == mem.stack_guard)) end += 0x1000u;
            }
            size = uint32_t(end - base);
        }
        // A mapped page of the running executable, a loaded guest DLL or an OS module image reports MEM_IMAGE with
        // the image base as AllocationBase; the region runs over the following pages of the same image and protection.
        uint32_t type = 0x20000u;  // MEM_PRIVATE
        if (region == virtual_alloc.end() && !in_stack && mem.mapped(a)) {
            uint32_t img_base = 0; uint64_t img_end = 0;
            if (image_base != 0 && a >= image_base && a - image_base < (image_size ? image_size : 0x1000000u)) {
                img_base = image_base; img_end = uint64_t(image_base) + (image_size ? image_size : 0x1000000u);
            }
            for (const auto& kv : dlls) {
                if (img_end) break;
                const Image& im = kv.second.image;
                if (im.size != 0 && a >= im.base && a - im.base < im.size) { img_base = im.base; img_end = uint64_t(im.base) + im.size; }
            }
            for (const auto& kv : os_modules) {
                if (img_end) break;
                if (a >= kv.second && a - kv.second < kOsModuleStride) { img_base = kv.second; img_end = uint64_t(kv.second) + kOsModuleStride; }
            }
            if (img_end) {
                type = 0x1000000u;  // MEM_IMAGE
                allocation_base = img_base; alloc_protect = 0x80u;  // PAGE_EXECUTE_WRITECOPY
                uint64_t end = uint64_t(base) + 0x1000u;
                while (end < img_end && mem.mapped(uint32_t(end)) && mem.protect_of(uint32_t(end)) == pr) end += 0x1000u;
                size = uint32_t(end - base);
            }
        }
        mem.w32(p + 0, base); mem.w32(p + 4, allocation_base); mem.w32(p + 8, alloc_protect);
        mem.w32(p + 12, size);
        mem.w32(p + 16, state);
        mem.w32(p + 20, win);                                  // Protect: the real protection
        mem.w32(p + 24, type);                                 // Type: MEM_PRIVATE or MEM_IMAGE
        return 28; });
    // Critical sections have no contention in the single-thread interpreter, but CRTs inspect their initialized fields.
    auto initialize_critical_section = [this](Cpu& c, uint32_t spin_count, uint32_t flags) -> uint32_t {
        uint32_t p = c.arg(0), debug = 0;
        if (!p) return 0;
        auto old = critical_section_debug.find(p);
        if (old != critical_section_debug.end()) { heap.release(old->second); critical_section_debug.erase(old); }
        if (!(flags & 0x01000000u) || (flags & 0x10000000u)) {
            debug = heap.alloc(0x20);
            for (uint32_t offset = 0; offset < 0x20; offset += 4) mem.w32(debug + offset, 0);
            mem.w32(debug + 4, p);
            mem.w32(debug + 8, debug + 8); mem.w32(debug + 12, debug + 8);
            critical_section_debug[p] = debug;
        }
        mem.w32(p, debug); mem.w32(p + 4, 0xffffffffu); mem.w32(p + 8, 0);
        mem.w32(p + 12, 0); mem.w32(p + 16, 0); mem.w32(p + 20, spin_count);
        return 1;
    };
    reg.add("kernel32.dll", "InitializeCriticalSection", Conv::Stdcall, 1,
            [initialize_critical_section](Cpu& c) { initialize_critical_section(c, 0, 0); return 0; });
    reg.add("kernel32.dll", "EnterCriticalSection", Conv::Stdcall, 1, [](Cpu&) -> uint32_t { return 0; });
    reg.add("kernel32.dll", "LeaveCriticalSection", Conv::Stdcall, 1, [](Cpu&) -> uint32_t { return 0; });
    reg.add("kernel32.dll", "DeleteCriticalSection", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        uint32_t p = c.arg(0); auto it = critical_section_debug.find(p);
        if (it != critical_section_debug.end()) { heap.release(it->second); critical_section_debug.erase(it); }
        if (p) mem.w32(p, 0);
        return 0;
    });
    reg.add("kernel32.dll", "InitializeCriticalSectionAndSpinCount", Conv::Stdcall, 2,
            [initialize_critical_section](Cpu& c) { return initialize_critical_section(c, c.arg(1), 0); });
    reg.add("kernel32.dll", "TryEnterCriticalSection", Conv::Stdcall, 1, [](Cpu&) -> uint32_t { return 1; });
    reg.add("kernel32.dll", "InitializeCriticalSectionEx", Conv::Stdcall, 3,
            [initialize_critical_section](Cpu& c) { return initialize_critical_section(c, c.arg(1), c.arg(2)); });
    auto acquire_srw = [this](Cpu& c, bool shared, bool attempt) -> uint32_t {
        uint32_t p = c.arg(0), tid = mem.r32(c.fs_base + 0x24), raw = mem.r32(p);
        auto it = srw_locks.find(p);
        if (it == srw_locks.end() && raw) throw Fault(FaultKind::Unsupported, c.eip, p, "SRW lock has an unsupported preinitialized state");
        SrwObject& lock = srw_locks[p];
        bool free = !lock.writer && (shared || lock.readers.empty());
        if (!free) {
            if (attempt) return 0;
            throw Fault(FaultKind::Unsupported, c.eip, p, "SRW lock contention would block in the single-thread interpreter");
        }
        if (shared) ++lock.readers[tid]; else lock.writer = tid;
        mem.w32(p, 1);
        return 1;
    };
    auto release_srw = [this](Cpu& c, bool shared) -> uint32_t {
        uint32_t p = c.arg(0), tid = mem.r32(c.fs_base + 0x24);
        auto it = srw_locks.find(p);
        if (it == srw_locks.end()) throw Fault(FaultKind::Unsupported, c.eip, p, "release of an unowned SRW lock");
        if (shared) {
            auto reader = it->second.readers.find(tid);
            if (reader == it->second.readers.end()) throw Fault(FaultKind::Unsupported, c.eip, p, "release of an unowned shared SRW lock");
            if (!--reader->second) it->second.readers.erase(reader);
        } else {
            if (it->second.writer != tid) throw Fault(FaultKind::Unsupported, c.eip, p, "release of an unowned exclusive SRW lock");
            it->second.writer = 0;
        }
        if (!it->second.writer && it->second.readers.empty()) { mem.w32(p, 0); srw_locks.erase(it); }
        return 0;
    };
    reg.add("kernel32.dll", "InitializeSRWLock", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        srw_locks.erase(c.arg(0)); mem.w32(c.arg(0), 0); return 0; });
    reg.add("kernel32.dll", "AcquireSRWLockExclusive", Conv::Stdcall, 1, [acquire_srw](Cpu& c) -> uint32_t { acquire_srw(c, false, false); return 0; });
    reg.add("kernel32.dll", "AcquireSRWLockShared", Conv::Stdcall, 1, [acquire_srw](Cpu& c) -> uint32_t { acquire_srw(c, true, false); return 0; });
    reg.add("kernel32.dll", "TryAcquireSRWLockExclusive", Conv::Stdcall, 1, [acquire_srw](Cpu& c) -> uint32_t { return acquire_srw(c, false, true); });
    reg.add("kernel32.dll", "TryAcquireSRWLockShared", Conv::Stdcall, 1, [acquire_srw](Cpu& c) -> uint32_t { return acquire_srw(c, true, true); });
    reg.add("kernel32.dll", "ReleaseSRWLockExclusive", Conv::Stdcall, 1, [release_srw](Cpu& c) -> uint32_t { return release_srw(c, false); });
    reg.add("kernel32.dll", "ReleaseSRWLockShared", Conv::Stdcall, 1, [release_srw](Cpu& c) -> uint32_t { return release_srw(c, true); });
    // SleepConditionVariableSRW(cv, lock, timeout, flags): the lock is released for the wait and taken
    // again after it, shared when CONDITION_VARIABLE_LOCKMODE_SHARED (1) is set. The bodies run while it
    // is released, so one can take the lock or wake the variable. Timeout returns 0 with ERROR_TIMEOUT.
    // A worker parked here (queue_wait) stays a waiter with the lock released, as on Windows; it is resumed once a wake
    // is recorded (or its timeout passed) and the lock is free, with the lock already taken back for it (prepare_resume),
    // so the re-executed stub finds the lock held as on entry and only reports the outcome.
    reg.add("kernel32.dll", "SleepConditionVariableSRW", Conv::Stdcall, 4, [this](Cpu& c) -> uint32_t {
        const uint32_t cv = c.arg(0), lock = c.arg(1), timeout = c.arg(2), tid = mem.r32(c.fs_base + 0x24);
        const bool shared = (c.arg(3) & 1u) != 0;
        if (auto t = take_resume_token(c, WaitKind::Condvar)) {
            if (t->timed_out) { set_last_error(1460); return 0; }
            return 1;
        }
        auto held = srw_locks.find(lock);
        if (held == srw_locks.end()) throw Fault(FaultKind::Unsupported, c.eip, lock, "SleepConditionVariableSRW: the SRW lock is not held");
        if (shared) {
            auto reader = held->second.readers.find(tid);
            if (reader == held->second.readers.end()) throw Fault(FaultKind::Unsupported, c.eip, lock, "SleepConditionVariableSRW: the shared SRW lock is not held");
            if (!--reader->second) held->second.readers.erase(reader);
        } else {
            if (held->second.writer != tid) throw Fault(FaultKind::Unsupported, c.eip, lock, "SleepConditionVariableSRW: the exclusive SRW lock is not held");
            held->second.writer = 0;
        }
        if (!held->second.writer && held->second.readers.empty()) { mem.w32(lock, 0); srw_locks.erase(held); }
        WaitDescriptor park; park.kind = WaitKind::Condvar; park.key = cv; park.lock = lock; park.shared = shared;
        bool woken = queue_wait(c, condition_queues, cv, timeout, "SleepConditionVariableSRW", nullptr, &park);
        SrwObject& again = srw_locks[lock];
        if (again.writer || (!shared && !again.readers.empty())) throw Fault(FaultKind::Unsupported, c.eip, lock, "SleepConditionVariableSRW: SRW lock contention would block in the single-thread interpreter");
        if (shared) ++again.readers[tid]; else again.writer = tid;
        mem.w32(lock, 1);
        if (!woken) { set_last_error(1460); return 0; }  // ERROR_TIMEOUT
        return 1; });
    // OpenEventA opens a same-process named event; process/session namespaces and ACLs are outside this guest.
    reg.add("kernel32.dll", "OpenEventA", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t { return open_sync(SyncKind::Event,c.arg(2),false); });
    reg.add("kernel32.dll", "OpenEventW", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t { return open_sync(SyncKind::Event,c.arg(2),true); });
    reg.add("kernel32.dll", "CreateFileMappingA", Conv::Stdcall, 6, [this](Cpu& c) -> uint32_t { return create_mapping(c,false); });
    reg.add("kernel32.dll", "CreateFileMappingW", Conv::Stdcall, 6, [this](Cpu& c) -> uint32_t { return create_mapping(c,true); });
    reg.add("kernel32.dll", "OpenFileMappingA", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t { return open_mapping(c,false); });
    reg.add("kernel32.dll", "OpenFileMappingW", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t { return open_mapping(c,true); });
    reg.add("kernel32.dll", "MapViewOfFile", Conv::Stdcall, 5, [this](Cpu& c) -> uint32_t { return map_view(c,0); });
    reg.add("kernel32.dll", "MapViewOfFileEx", Conv::Stdcall, 6, [this](Cpu& c) -> uint32_t { return map_view(c,c.arg(5)); });
    // TLS
    // Windows semantics: TlsAlloc hands out the lowest free slot and zeroes it,
    // TlsFree releases it, TlsGetValue clears LastError on success (callers tell
    // a NULL value from failure that way). Slot 0 stays taken, as it is in any
    // real process by the time application code runs, because code that treats
    // index 0 as "not allocated yet" otherwise never stores its value.
    reg.add("kernel32.dll", "TlsAlloc", Conv::Stdcall, 0, [this](Cpu& c) -> uint32_t {
        for (uint32_t i = 1; i < 64; ++i) if (!(tls_used >> i & 1)) {
            tls_used |= uint64_t(1) << i; if (next_tls <= i) next_tls = i + 1;
            mem.w32(c.fs_base + 0xE10 + i * 4, 0); return i; }
        set_last_error(8); return 0xFFFFFFFFu; });
    reg.add("kernel32.dll", "TlsFree", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        uint32_t i = c.arg(0); if (i == 0 || i >= 64 || !(tls_used >> i & 1) || fls_callbacks.count(i)) { set_last_error(87); return 0; }
        tls_used &= ~(uint64_t(1) << i); mem.w32(c.fs_base + 0xE10 + i * 4, 0); return 1; });
    reg.add("kernel32.dll", "TlsGetValue", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        uint32_t i = c.arg(0); if (i >= 64) { set_last_error(87); return 0; }
        set_last_error(0); return mem.r32(c.fs_base + 0xE10 + i * 4); });
    reg.add("kernel32.dll", "TlsSetValue", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        uint32_t i = c.arg(0); if (i >= 64) { set_last_error(87); return 0; }
        mem.w32(c.fs_base + 0xE10 + i * 4, c.arg(1)); return 1; });
    // Fiber-local storage shares the TEB value slots with TLS on this single
    // interpreter thread; FlsFree invokes its registered guest callback.
    reg.add("kernel32.dll", "FlsAlloc", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        for (uint32_t i = 1; i < 64; ++i) if (!(tls_used >> i & 1)) {
            tls_used |= uint64_t(1) << i; if (next_tls <= i) next_tls = i + 1;
            mem.w32(c.fs_base + 0xE10 + i * 4, 0); fls_callbacks[i] = c.arg(0); return i; }
        set_last_error(8); return 0xFFFFFFFFu; });
    reg.add("kernel32.dll", "FlsGetValue", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        uint32_t i = c.arg(0); if (!fls_callbacks.count(i)) { set_last_error(87); return 0; }
        set_last_error(0); return mem.r32(c.fs_base + 0xE10 + i * 4); });
    reg.add("kernel32.dll", "FlsSetValue", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        uint32_t i = c.arg(0); if (!fls_callbacks.count(i)) { set_last_error(87); return 0; }
        mem.w32(c.fs_base + 0xE10 + i * 4, c.arg(1)); return 1; });
    reg.add("kernel32.dll", "FlsFree", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        uint32_t i = c.arg(0); auto it = fls_callbacks.find(i);
        if (it == fls_callbacks.end()) { set_last_error(87); return 0; }
        uint32_t value = mem.r32(c.fs_base + 0xE10 + i * 4);
        if (value && it->second) c.call(it->second, {value});
        mem.w32(c.fs_base + 0xE10 + i * 4, 0); fls_callbacks.erase(it); tls_used &= ~(uint64_t(1) << i); return 1; });
    // Interlocked
    reg.add("kernel32.dll", "InterlockedIncrement", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        uint32_t v = mem.r32(c.arg(0)) + 1; mem.w32(c.arg(0), v); return v; });
    reg.add("kernel32.dll", "InterlockedDecrement", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        uint32_t v = mem.r32(c.arg(0)) - 1; mem.w32(c.arg(0), v); return v; });
    reg.add("kernel32.dll", "InterlockedExchange", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        uint32_t old = mem.r32(c.arg(0)); mem.w32(c.arg(0), c.arg(1)); return old; });
    reg.add("kernel32.dll", "InterlockedCompareExchange", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t {
        uint32_t old = mem.r32(c.arg(0)); if (old == c.arg(2)) mem.w32(c.arg(0), c.arg(1)); return old; });
    reg.add("kernel32.dll", "InterlockedExchangeAdd", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        uint32_t old = mem.r32(c.arg(0)); mem.w32(c.arg(0), old + c.arg(1)); return old; });
    // Time: the fallback clock is monotonic too, so off-device guests observe
    // the same elapsed real time as the scheduler and the Play host clock.
    auto tick_count = [this]() -> uint64_t { return tick_now(); };
    reg.add("kernel32.dll", "GetTickCount", Conv::Stdcall, 0, [tick_count](Cpu&) -> uint32_t { return uint32_t(tick_count()); });
    reg.add("kernel32.dll", "GetTickCount64", Conv::Stdcall, 0, [tick_count](Cpu& c) -> uint32_t { uint64_t t=tick_count();c.reg[EDX]=uint32_t(t>>32);return uint32_t(t); });
    reg.add("winmm.dll", "timeBeginPeriod", Conv::Stdcall, 1, [](Cpu& c) -> uint32_t { uint32_t period=c.arg(0);return period>=1&&period<=1000000?0u:97u; });
    reg.add("winmm.dll", "timeEndPeriod", Conv::Stdcall, 1, [](Cpu& c) -> uint32_t { uint32_t period=c.arg(0);return period>=1&&period<=1000000?0u:97u; });
    reg.add("winmm.dll", "timeGetTime", Conv::Stdcall, 0, [tick_count](Cpu&) -> uint32_t { return tick_count(); });
    reg.add("winmm.dll", "timeGetSystemTime", Conv::Stdcall, 2, [this, tick_count](Cpu& c) -> uint32_t {
        uint32_t out=c.arg(0), size=c.arg(1); if(!out||size<8)return 97;
        mem.w32(out,1); mem.w32(out+4,tick_count()); return 0; });
    reg.add("winmm.dll", "timeGetDevCaps", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        uint32_t p=c.arg(0);if(!p||c.arg(1)!=8)return 129;mem.w32(p,1);mem.w32(p+4,1000000);return 0; });
    // The interpreter has no asynchronous callback scheduler, so timer IDs are
    // deterministic bookkeeping handles; callbacks are never fabricated.
    reg.add("winmm.dll", "timeSetEvent", Conv::Stdcall, 5, [this](Cpu& c) -> uint32_t {
        // Multimedia timer callbacks run on a winmm thread; the guest has no such
        // thread here, so creating a timer that would never fire must fail (NULL),
        // never hand back an ID the game then waits on.
        (void)c; return 0; });
    reg.add("winmm.dll", "timeKillEvent", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        return mm_timers.erase(c.arg(0)) ? 0u : 97u; });
    // No joystick or wave device is exposed by this host. Keep enumeration empty
    // and return the documented no-driver/unplugged errors for every device call.
    reg.add("winmm.dll", "joyGetNumDevs", Conv::Stdcall, 0, [](Cpu&) -> uint32_t { return 0; });
    reg.add("winmm.dll", "joyGetPos", Conv::Stdcall, 2, [](Cpu&) -> uint32_t { return 167; });
    reg.add("winmm.dll", "joyGetPosEx", Conv::Stdcall, 2, [](Cpu&) -> uint32_t { return 167; });
    reg.add("winmm.dll", "joyGetDevCapsA", Conv::Stdcall, 3, [](Cpu&) -> uint32_t { return 167; });
    reg.add("winmm.dll", "joyGetDevCapsW", Conv::Stdcall, 3, [](Cpu&) -> uint32_t { return 167; });
    reg.add("winmm.dll", "waveOutMessage", Conv::Stdcall, 4, [](Cpu&) -> uint32_t { return 6; });
    reg.add("winmm.dll", "waveInMessage", Conv::Stdcall, 4, [](Cpu&) -> uint32_t { return 6; });
    reg.add("winmm.dll", "waveOutGetErrorTextA", Conv::Stdcall, 3, [](Cpu&) -> uint32_t { return 6; });
    reg.add("winmm.dll", "waveOutGetErrorTextW", Conv::Stdcall, 3, [](Cpu&) -> uint32_t { return 6; });
    reg.add("winmm.dll", "waveInGetErrorTextA", Conv::Stdcall, 3, [](Cpu&) -> uint32_t { return 6; });
    reg.add("winmm.dll", "waveInGetErrorTextW", Conv::Stdcall, 3, [](Cpu&) -> uint32_t { return 6; });
    reg.add("winmm.dll", "PlaySoundA", Conv::Stdcall, 3, [](Cpu&) -> uint32_t { return 0; });
    reg.add("winmm.dll", "PlaySoundW", Conv::Stdcall, 3, [](Cpu&) -> uint32_t { return 0; });
    reg.add("kernel32.dll", "QueryPerformanceCounter", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        uint32_t p = c.arg(0); uint64_t t = steady_micros(); if (p) { mem.w32(p, uint32_t(t)); mem.w32(p + 4, uint32_t(t >> 32)); } return 1; });
    reg.add("kernel32.dll", "QueryPerformanceFrequency", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        uint32_t p = c.arg(0); if (p) { mem.w32(p, 1000000); mem.w32(p + 4, 0); } return 1; });
    reg.add("kernel32.dll", "GetSystemTimeAsFileTime", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        uint32_t p = c.arg(0); if (p) { mem.w32(p, 0x80000000u); mem.w32(p + 4, 0x01D00000u); } return 0; });
    reg.add("kernel32.dll", "GetSystemTimePreciseAsFileTime", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        uint32_t p = c.arg(0); if (p) { mem.w32(p, 0x80000000u); mem.w32(p + 4, 0x01D00000u); } return 0; });
    reg.add("bcrypt.dll", "BCryptGenRandom", Conv::Stdcall, 4, [this](Cpu& c) -> uint32_t {
        uint32_t out = c.arg(1), size = c.arg(2);
        if (c.arg(0) || c.arg(3) != 2 || size > (1u << 20) || (!out && size)) return 0xC000000Du; // STATUS_INVALID_PARAMETER
        std::vector<uint8_t> bytes(size);
#if defined(_WIN32)
        using Fn = LONG (WINAPI*)(void*, unsigned char*, unsigned long, unsigned long);
        static HMODULE module = LoadLibraryExW(L"bcrypt.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto fn = module ? reinterpret_cast<Fn>(GetProcAddress(module, "BCryptGenRandom")) : nullptr;
        if (!fn) return 0xC0000001u; // STATUS_UNSUCCESSFUL
        LONG status = fn(nullptr, bytes.empty() ? nullptr : bytes.data(), size, 2);
        if (status < 0) return uint32_t(status);
#else
        try {
            std::random_device random;
            for (size_t i = 0; i < bytes.size();) {
                unsigned value = random();
                for (size_t n = 0; n < sizeof(value) && i < bytes.size(); ++n, ++i)
                    bytes[i] = uint8_t(value >> (n * 8));
            }
        } catch (...) { return 0xC0000001u; } // STATUS_UNSUCCESSFUL
#endif
        if (size) mem.write_bytes(out, bytes.data(), size);
        return 0;
    });
    reg.add("kernel32.dll", "GetSystemTime", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        fill_system_time(c.arg(0)); return 0; });
    reg.add("kernel32.dll", "GetLocalTime", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        fill_system_time(c.arg(0)); return 0; });
    reg.add("kernel32.dll", "GetSystemInfo", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        uint32_t p = c.arg(0); if (!p) return 0;
        mem.w32(p + 0, 0); mem.w32(p + 4, 4096); mem.w32(p + 8, 0x10000); mem.w32(p + 12, 0x7FFE0000u);
        mem.w32(p + 16, 1); mem.w32(p + 20, 1); mem.w32(p + 24, 586); mem.w32(p + 28, 0x10000); mem.w32(p + 32, 9);
        return 0; });
    auto profile_text = [this](uint32_t file, bool wide, std::string& text) { uint32_t error=0;if(!profile_file(file,wide,text,false,error)){set_last_error(error?error:2);return false;}set_last_error(0);return true; };
    auto narrow = [this](uint32_t p){auto w=wstr(p);return std::string(w.begin(),w.end());};
    auto profile_string = [this,profile_text,narrow](Cpu& c,bool wide)->uint32_t {
        uint32_t sectionp=c.arg(0),keyp=c.arg(1),defaultp=c.arg(2),buffer=c.arg(3),capacity=c.arg(4),file=c.arg(5);
        std::string section=wide?narrow(sectionp):str(sectionp);
        std::string key=wide?narrow(keyp):str(keyp);
        std::string fallback=wide?narrow(defaultp):str(defaultp), contents;
        if(!capacity||!buffer){set_last_error(87);return 0;}
        if(!profile_text(file,wide,contents)) contents.clear();
        std::string value=profile_value(contents,section,key,fallback);
        uint32_t n=0;
        if(wide){uint32_t max=capacity-1; n=uint32_t(std::min<size_t>(value.size(),max));for(uint32_t i=0;i<n;++i)mem.w(buffer+i*2,uint8_t(value[i]),2);mem.w(buffer+n*2,0,2);}
        else{n=uint32_t(std::min<size_t>(value.size(),capacity-1));if(n)mem.write_bytes(buffer,value.data(),n);mem.w8(buffer+n,0);}
        return n;
    };
    auto profile_write=[this,profile_text,narrow](Cpu& c,bool wide)->uint32_t {
        uint32_t sp=c.arg(0),kp=c.arg(1),vp=c.arg(2),fp=c.arg(3);if(!fp){set_last_error(87);return 0;}
        std::string section=sp?(wide?narrow(sp):str(sp)):std::string(),key=kp?(wide?narrow(kp):str(kp)):std::string(),value=vp?(wide?narrow(vp):str(vp)):std::string(),contents;
        profile_text(fp,wide,contents);
        auto fold=[](std::string s){for(char& ch:s)ch=char(std::tolower((unsigned char)ch));return s;};
        std::vector<std::string> lines;for(size_t p=0;p<contents.size();){size_t e=contents.find_first_of("\r\n",p);if(e==std::string::npos)e=contents.size();if(e>p)lines.push_back(contents.substr(p,e-p));p=e+1;}
        if(!sp)lines.clear();
        else {
            size_t begin=lines.size(),end=lines.size();
            for(size_t i=0;i<lines.size();++i){std::string line=trim_profile(lines[i]);if(line.size()>=2&&line.front()=='['&&line.back()==']'){if(begin!=lines.size()){end=i;break;}if(fold(trim_profile(line.substr(1,line.size()-2)))==fold(section))begin=i;}}
            if(begin!=lines.size()&&end==lines.size())end=lines.size();
            if(!kp){if(begin!=lines.size())lines.erase(lines.begin()+long(begin),lines.begin()+long(end));}
            else if(begin==lines.size()){lines.push_back("["+section+"]");if(vp)lines.push_back(key+"="+value);}
            else {size_t match=end;for(size_t i=begin+1;i<end;++i){size_t eq=lines[i].find('=');if(eq!=std::string::npos&&fold(trim_profile(lines[i].substr(0,eq)))==fold(key)){match=i;break;}}
                if(!vp){if(match<end)lines.erase(lines.begin()+long(match));}
                else if(match<end)lines[match]=key+"="+value;else lines.insert(lines.begin()+long(end),key+"="+value);
            }
        }
        contents.clear();for(const auto& line:lines){contents+=line;contents+="\r\n";}
        uint32_t error=0;if(!profile_file(fp,wide,contents,true,error)){set_last_error(error?error:5);return 0;}set_last_error(0);return 1;
    };
    for(bool wide:{false,true}) {
        const char* suffix=wide?"W":"A";std::string get="GetPrivateProfileString";get+=suffix;
        reg.add("kernel32.dll",get,Conv::Stdcall,6,[profile_string,wide](Cpu& c)->uint32_t{return profile_string(c,wide);});
        std::string integer="GetPrivateProfileInt";integer+=suffix;
        reg.add("kernel32.dll",integer,Conv::Stdcall,4,[this,profile_text,narrow,wide](Cpu& c)->uint32_t{
            uint32_t secp=c.arg(0),keyp=c.arg(1),fallback=c.arg(2),file=c.arg(3);std::string sec=wide?narrow(secp):str(secp),key=wide?narrow(keyp):str(keyp),contents;
            if(!profile_text(file,wide,contents))return fallback;
            std::string v=profile_value(contents,sec,key,"");if(v.empty())return fallback;
            char* end=nullptr;long n=std::strtol(v.c_str(),&end,10);  // decimal only: no hex or octal prefixes
            return end==v.c_str()?fallback:n<0?0u:uint32_t(n);
        });
        std::string write="WritePrivateProfileString";write+=wide?"W":"A";
        reg.add("kernel32.dll",write,Conv::Stdcall,4,[profile_write,wide](Cpu& c)->uint32_t{return profile_write(c,wide);});
        std::string section_name="GetPrivateProfileSection";section_name+=wide?"W":"A";
        reg.add("kernel32.dll",section_name,Conv::Stdcall,4,[this,profile_text,narrow,wide](Cpu& c)->uint32_t{
            uint32_t sp=c.arg(0),buffer=c.arg(1),capacity=c.arg(2),file=c.arg(3);if(!sp||!buffer||!capacity){set_last_error(87);return 0;}if(capacity==1){if(wide)mem.w(buffer,0,2);else mem.w8(buffer,0);return 0;}
            std::string section=wide?narrow(sp):str(sp),contents;profile_text(file,wide,contents);std::string fold_section=section;for(char& ch:fold_section)ch=char(std::tolower((unsigned char)ch));
            std::vector<std::string> items;std::string current;for(size_t p=0;p<contents.size();){size_t e=contents.find_first_of("\r\n",p);if(e==std::string::npos)e=contents.size();std::string line=trim_profile(contents.substr(p,e-p));p=e+1;if(line.size()>=2&&line.front()=='['&&line.back()==']'){current=trim_profile(line.substr(1,line.size()-2));for(char& ch:current)ch=char(std::tolower((unsigned char)ch));continue;}if(current!=fold_section||line.empty()||line[0]==';'||line[0]=='#')continue;if(line.find('=')!=std::string::npos)items.push_back(line);}
            std::string packed;for(auto& item:items){packed+=item;packed.push_back(char(0));}packed.push_back(char(0));
            bool truncated=packed.size()>capacity;uint32_t copied=truncated?capacity-2:uint32_t(packed.size());
            for(uint32_t i=0;i<copied;++i){if(wide)mem.w(buffer+i*2,uint8_t(packed[i]),2);else mem.w8(buffer+i,uint8_t(packed[i]));}
            if(truncated){if(wide){mem.w(buffer+(capacity-2)*2,0,2);mem.w(buffer+(capacity-1)*2,0,2);}else{mem.w8(buffer+capacity-2,0);mem.w8(buffer+capacity-1,0);}return capacity-2;}
            return copied?copied-1:0;
        });
    }
    auto resource_key = [this](uint32_t directory,uint32_t root,uint32_t value,bool wide)->uint32_t {
        bool numeric=value<0x10000u;uint32_t id=value;
        if(!numeric){std::string wanted;if(wide){auto w=wstr(value);wanted.assign(w.begin(),w.end());}else wanted=str(value);
            if(wanted.size()>1&&wanted[0]=='#'){char* end=nullptr;unsigned long parsed=std::strtoul(wanted.c_str()+1,&end,10);if(end==wanted.c_str()+wanted.size()&&parsed<0x10000){numeric=true;id=uint32_t(parsed);}}
        }
        uint16_t named=uint16_t(mem.r(directory+12,2));
        if(!numeric){std::string wanted;if(wide){auto w=wstr(value);wanted.assign(w.begin(),w.end());}else wanted=str(value);
            for(uint32_t i=0;i<named;++i){uint32_t e=directory+16+i*8,name=mem.r32(e);if(!(name&0x80000000u))continue;uint32_t p=root+(name&0x7fffffffu);uint16_t n=uint16_t(mem.r(p,2));std::u16string found;for(uint32_t j=0;j<n;++j)found.push_back(char16_t(mem.r(p+2+j*2,2)));if(std::string(found.begin(),found.end())==wanted)return e;}
        }
        uint16_t ids=uint16_t(mem.r(directory+14,2));for(uint32_t i=0;i<ids;++i){uint32_t e=directory+16+(named+i)*8;if(mem.r32(e)==id)return e;}return 0;
    };
    // Walks the module's resource directory through PeResources: every table, name, data entry and payload is
    // bounds-checked (64-bit), so a malformed image fails closed with an error instead of faulting the guest.
    auto resource_data = [this](uint32_t base,uint32_t type,uint32_t name,bool wide,uint16_t requested,bool exact,uint32_t& data,uint32_t& size,uint32_t& error)->bool {
        PeResources pe(mem,base);if(!pe.ok){error=1813;return false;}
        // An id is numeric (below 0x10000, or "#N") or a string matched against the directory's named entries.
        auto select=[&](uint32_t value,bool& by_name,uint32_t& id,std::string& wanted){
            by_name=false;id=value;wanted.clear();if(value<0x10000u)return;
            if(wide){auto w=wstr(value);wanted.assign(w.begin(),w.end());}else wanted=str(value);
            if(wanted.size()>1&&wanted[0]=='#'){char* end=nullptr;unsigned long parsed=std::strtoul(wanted.c_str()+1,&end,10);if(end==wanted.c_str()+wanted.size()&&parsed<0x10000){id=uint32_t(parsed);return;}}
            by_name=true;
        };
        bool type_named=false,name_named=false;uint32_t type_id=0,name_id=0;std::string type_text,name_text;
        select(type,type_named,type_id,type_text);select(name,name_named,name_id,name_text);
        uint64_t te=pe.find(0,type_named,type_id,type_text),types=0;if(!te||!pe.subdir(te,types)){error=1813;return false;}
        uint64_t ne=pe.find(types,name_named,name_id,name_text),langs=0;if(!ne||!pe.subdir(ne,langs)){error=1814;return false;}
        uint32_t named=0,ids=0;if(!pe.table(langs,named,ids)){error=1814;return false;}
        uint64_t chosen=0,neutral=0,user=0,first=0;
        uint16_t user_lang=0x0409;
#if defined(_WIN32)
        user_lang=uint16_t(::GetUserDefaultLangID());
#endif
        for(uint32_t i=0;i<named+ids;++i){uint64_t e=langs+16+uint64_t(i)*8;uint32_t id=0;if(!pe.get32(e,id)||(id&0x80000000u))continue;uint16_t lang=uint16_t(id);if(!first)first=e;if(lang==0)neutral=e;if(lang==user_lang)user=e;if(exact&&lang==requested){chosen=e;break;}}
        if(!chosen)chosen=neutral?neutral:(user?user:first);
        if(!chosen||!pe.leaf(chosen,data,size)){error=1814;return false;}
        error=0;return true;
    };
    auto find_resource = [this,resource_data](Cpu& c,bool wide,bool extended)->uint32_t {
        uint32_t module=c.arg(0),typep=extended?c.arg(1):c.arg(2),namep=extended?c.arg(2):c.arg(1),lang=extended?c.arg(3):0;
        uint32_t base=resource_module(module);
        if(!resource_module_known(base)){set_last_error(1813);return 0;}uint32_t data=0,size=0,error=0;
        if(!resource_data(base,typep,namep,wide,uint16_t(lang),extended,data,size,error)){set_last_error(error);return 0;}
        for(const auto& resource:resource_handles)if(resource.second.module==base&&resource.second.data==data&&resource.second.size==size){set_last_error(0);return resource.first;}
        uint32_t handle=0x74000000u+(++resource_serial);resource_handles[handle]={base,data,size};set_last_error(0);return handle;
    };
    auto enum_resource_names = [this,resource_key](Cpu& c,bool wide)->uint32_t {
        uint32_t module=c.arg(0),typep=c.arg(1),callback=c.arg(2),param=c.arg(3);
        uint32_t base=resource_module(module);
        if(!resource_module_known(base)){set_last_error(1813);return 0;}if(!callback){set_last_error(87);return 0;}
        uint32_t nt=base+mem.r32(base+0x3c);if(mem.r32(nt)!=0x00004550){set_last_error(1813);return 0;}
        uint32_t opt=nt+24,rva=mem.r32(opt+96+16);if(!rva){set_last_error(1813);return 0;}uint32_t root=base+rva;
        uint32_t te=resource_key(root,root,typep,wide);if(!te){set_last_error(1813);return 0;}uint32_t td=mem.r32(te+4);if(!(td&0x80000000u)){set_last_error(1813);return 0;}
        uint32_t names=root+(td&0x7fffffffu),count=uint32_t(mem.r(names+12,2))+uint32_t(mem.r(names+14,2));if(!count){set_last_error(1813);return 0;}
        for(uint32_t i=0;i<count;++i){uint32_t e=names+16+i*8,n=mem.r32(e),name=0;
            if(n&0x80000000u){uint32_t p=root+(n&0x7fffffffu);uint16_t length=uint16_t(mem.r(p,2));std::u16string value;for(uint32_t j=0;j<length;++j)value.push_back(char16_t(mem.r(p+2+j*2,2)));
                if(wide)name=put_wstr(value);else{std::string narrow;narrow.reserve(value.size());for(char16_t ch:value)narrow.push_back(ch<=0xff?char(ch):'?');name=put_str(narrow);}
            }else name=n;
            if(!c.call(callback,{base,typep,name,param})){set_last_error(15106);return 0;}
        }
        return 1;
    };
    for(bool wide:{false,true}){
        std::string name="EnumResourceNames";name+=wide?"W":"A";
        reg.add("kernel32.dll",name,Conv::Stdcall,4,[enum_resource_names,wide](Cpu& c)->uint32_t{return enum_resource_names(c,wide);});
    }
    for(bool wide:{false,true})for(bool extended:{false,true}){std::string name=extended?"FindResourceEx":"FindResource";name+=wide?"W":"A";reg.add("kernel32.dll",name,Conv::Stdcall,extended?4:3,[find_resource,wide,extended](Cpu& c)->uint32_t{return find_resource(c,wide,extended);});}
    // LoadImageA(hinst, name, type, cx, cy, fuLoad). Bitmaps from a module are not served (no bitmap-from-resource path in GDI).
    // LR_LOADFROMFILE checks the file through the guest file mapping (GetFileAttributesA's route): a missing file fails with
    // ERROR_FILE_NOT_FOUND; an existing ICON/CURSOR file gets the stock handle (IDI_APPLICATION/IDC_ARROW share ordinal 32512);
    // an existing BITMAP file fails with ERROR_CALL_NOT_IMPLEMENTED. ICON/CURSOR from a module forward to LoadIconA/LoadCursorA,
    // the handle an app icon gets, after the module name is checked.
    reg.add("user32.dll","LoadImageA",Conv::Stdcall,6,[this,resource_data](Cpu& c)->uint32_t{
        constexpr uint32_t kImageBitmap=0,kImageIcon=1,kImageCursor=2,kLrLoadFromFile=0x10,kIdcArrow=32512;
        const uint32_t module=c.arg(0),name=c.arg(1),type=c.arg(2),load=c.arg(5);
        auto outcome=[&](const char* what,uint32_t error){{char line[128];std::snprintf(line,sizeof line,"x86 user32 LoadImageA type=%u load=0x%x outcome=%s\n",type,load,what);host.err+=line;if(host.tee)host.tee(line);}set_last_error(error);return uint32_t(0);};
        auto forward=[&](const char* what,uint32_t hinst,uint32_t ident)->uint32_t{
            auto it=reg.map.find({"user32.dll",Registry::key_sym(type==kImageCursor?"LoadCursorA":"LoadIconA")});
            if(it==reg.map.end())return outcome("no-route",120);
            {char line[128];std::snprintf(line,sizeof line,"x86 user32 LoadImageA type=%u load=0x%x outcome=%s\n",type,load,what);host.err+=line;if(host.tee)host.tee(line);}
            c.mem.w32(c.reg[ESP]+4,hinst);c.mem.w32(c.reg[ESP]+8,ident);
            return it->second.fn(c);
        };
        if(type!=kImageBitmap&&type!=kImageIcon&&type!=kImageCursor)return outcome("invalid-type",87);
        if(load&kLrLoadFromFile){
            if(name<=0xffffu)return outcome("file-name-invalid",87);
            Host::FileCall q{Host::FileCall::Kind::AttributesA};q.path_a=str(name);
            if(!call_file(q))return outcome("file-not-found",q.error?q.error:2);
            if(type==kImageBitmap)return outcome("file-bitmap-unsupported",120);
            return forward("file-stock",0,kIdcArrow);
        }
        if(type==kImageBitmap)return outcome("bitmap-unsupported",1813);
        if(module||name>0xffffu){
            const uint32_t base=module?module:image_base;bool known=base==image_base;for(const auto& dll:dlls)if(dll.second.image.base==base)known=true;
            if(!base||!known)return outcome("module-unknown",1813);
            uint32_t data=0,size=0,error=0;
            if(!resource_data(base,type==kImageCursor?12u:14u,name,false,0,false,data,size,error))return outcome("resource-missing",error);
        }
        return forward("forwarded",module,name);
    });
    reg.add("kernel32.dll","LoadResource",Conv::Stdcall,2,[this](Cpu& c)->uint32_t{auto it=resource_handles.find(c.arg(1));if(it==resource_handles.end()||it->second.module!=resource_module(c.arg(0))){set_last_error(1814);return 0;}return it->second.data;});  // the data address, as Windows answers: Wine's own registration code reads LoadResource's result as a pointer
    reg.add("kernel32.dll","LockResource",Conv::Stdcall,1,[this](Cpu& c)->uint32_t{auto it=resource_handles.find(c.arg(0));if(it!=resource_handles.end())return it->second.data;for(const auto& resource:resource_handles)if(resource.second.data==c.arg(0))return c.arg(0);return 0;});
    reg.add("kernel32.dll","SizeofResource",Conv::Stdcall,2,[this](Cpu& c)->uint32_t{auto it=resource_handles.find(c.arg(1));if(it==resource_handles.end()||it->second.module!=resource_module(c.arg(0))){set_last_error(1814);return 0;}return it->second.size;});
    reg.add("kernel32.dll","FreeResource",Conv::Stdcall,1,[this](Cpu& c)->uint32_t{
        if(resource_handles.erase(c.arg(0)))return 0u;
        for(auto it=resource_handles.begin();it!=resource_handles.end();++it)if(it->second.data==c.arg(0)){resource_handles.erase(it);return 0u;}
        return 1u;
    });
    for(bool wide:{false,true}){std::string name=wide?"LoadStringW":"LoadStringA";reg.add("user32.dll",name,Conv::Stdcall,4,[this,resource_data,wide](Cpu& c)->uint32_t{
        uint32_t module=resource_module(c.arg(0)),id=c.arg(1),buffer=c.arg(2),capacity=c.arg(3);bool known=resource_module_known(module);
        if(!buffer||int32_t(capacity)<0||id>0xffff){set_last_error(87);return 0;}
        auto fail=[&](uint32_t err)->uint32_t{if(int32_t(capacity)>0&&mem.range_accessible(buffer,wide?2u:1u,PROT_W)){if(wide)mem.w(buffer,0,2);else mem.w8(buffer,0);}set_last_error(err);return 0;};
        if(!module||!known)return fail(1813);
        uint32_t data=0,size=0,error=0,block=id/16+1;if(!resource_data(module,6,block,false,0,false,data,size,error))return fail(error);
        uint32_t offset=0;for(uint32_t i=0;i<16;++i){if(uint64_t(offset)+2>size)return fail(1814);uint32_t length=uint32_t(mem.r(data+offset,2));offset+=2;if(uint64_t(offset)+uint64_t(length)*2>size)return fail(1814);if(i==id%16){
            if(!capacity){if(!wide){set_last_error(87);return 0;}mem.w32(buffer,data+offset);set_last_error(0);return length;}
            uint32_t copied=std::min<uint32_t>(length,capacity-1);for(uint32_t j=0;j<copied;++j){uint16_t ch=uint16_t(mem.r(data+offset+j*2,2));if(wide)mem.w(buffer+j*2,ch,2);else mem.w8(buffer+j,uint8_t(ch<=0xff?ch:'?'));}if(wide)mem.w(buffer+copied*2,0,2);else mem.w8(buffer+copied,0);set_last_error(0);return copied;}offset+=length*2;}
        return fail(1814);
    });}
    // Menus: LoadMenuA parses a real RT_MENU template (MENUITEMTEMPLATEHEADER, version 0) from the module's PE resources into
    // the HMENU table above. A missing module/resource or a malformed template fails with its Win32 error and no handle.
    // Handles the guest never received, or already destroyed, fail with ERROR_INVALID_MENU_HANDLE (1401).
    {
        constexpr uint32_t kMfGrayed=0x1,kMfDisabled=0x2,kMfChecked=0x8,kMfPopup=0x10,kMfBarBreak=0x20,kMfBreak=0x40,kMfEnd=0x80,
            kMfOwnerDraw=0x100,kMfByPosition=0x400,kMfSeparator=0x800,kMenuBase=0x75000000u,kMenuMax=0x00ffffffu,kMaxDepth=32;
        auto drop_menu=[this](uint32_t handle,auto& self)->void{
            auto it=menus.find(handle);if(it==menus.end())return;
            std::vector<uint32_t> children;for(const auto& item:it->second.items)if(item.submenu)children.push_back(item.submenu);
            menus.erase(it);for(uint32_t child:children)self(child,self);
        };
        host.menu_exists=[this](uint32_t handle){return menus.count(handle)!=0;};
        host.menu_destroy=[drop_menu](uint32_t handle){drop_menu(handle,drop_menu);};
        // Parses one popup/menu level starting at `offset`; returns its handle, or 0 with `error` set. Every created handle is
        // appended to `created` so a failed parse rolls the whole tree back.
        auto parse_menu=[this](const std::vector<uint8_t>& b,size_t& offset,uint32_t parent,uint32_t depth,std::vector<uint32_t>& created,uint32_t& error,auto& self)->uint32_t{
            if(depth>kMaxDepth||menu_serial>=kMenuMax){error=depth>kMaxDepth?13u:8u;return 0;}
            const uint32_t handle=kMenuBase+(++menu_serial);menus[handle].parent=parent;created.push_back(handle);
            for(;;){
                if(offset+2>b.size()){error=13;return 0;}
                const uint32_t flags=uint32_t(b[offset])|uint32_t(b[offset+1])<<8;offset+=2;
                MenuItem item;uint32_t id=0;
                if(!(flags&kMfPopup)){if(offset+2>b.size()){error=13;return 0;}id=uint32_t(b[offset])|uint32_t(b[offset+1])<<8;offset+=2;}
                for(;;){
                    if(offset+2>b.size()){error=13;return 0;}
                    const uint32_t ch=uint32_t(b[offset])|uint32_t(b[offset+1])<<8;offset+=2;
                    if(!ch)break;
                    item.text.push_back(ch<=0xff?char(ch):'?');
                }
                item.state=flags&(kMfGrayed|kMfDisabled|kMfChecked);item.type=flags&(kMfBarBreak|kMfBreak|kMfOwnerDraw|kMfSeparator);
                if(flags&kMfPopup){
                    item.type|=kMfPopup;item.submenu=self(b,offset,handle,depth+1,created,error,self);if(!item.submenu)return 0;
                }else{
                    item.id=id;if(item.text.empty()&&!(item.type&kMfOwnerDraw))item.type|=kMfSeparator;
                    if(item.type&kMfSeparator)item.state|=kMfGrayed|kMfDisabled;
                }
                menus[handle].items.push_back(std::move(item));
                if(flags&kMfEnd)return handle;
            }
        };
        reg.add("user32.dll","LoadMenuA",Conv::Stdcall,2,[this,resource_data,parse_menu](Cpu& c)->uint32_t{
            const uint32_t module=c.arg(0)?c.arg(0):image_base;bool known=module&&module==image_base;
            for(const auto& dll:dlls)if(module&&dll.second.image.base==module)known=true;
            if(!known){set_last_error(1813);return 0;}
            uint32_t data=0,size=0,error=0;
            if(!resource_data(module,4,c.arg(1),false,0,false,data,size,error)){set_last_error(error);return 0;}
            std::vector<uint8_t> bytes=mem.read_bytes(data,size);
            uint32_t version=0,header=0;
            if(bytes.size()<4){set_last_error(13);return 0;}
            version=uint32_t(bytes[0])|uint32_t(bytes[1])<<8;header=uint32_t(bytes[2])|uint32_t(bytes[3])<<8;
            if(version!=0){set_last_error(120);return 0;}  // MENUEX templates are not parsed
            size_t offset=4+size_t(header);std::vector<uint32_t> created;
            const uint32_t handle=parse_menu(bytes,offset,0,0,created,error,parse_menu);
            if(!handle){for(uint32_t made:created)menus.erase(made);set_last_error(error);return 0;}
            set_last_error(0);return handle;
        });
        reg.add("user32.dll","DestroyMenu",Conv::Stdcall,1,[this,drop_menu](Cpu& c)->uint32_t{
            auto it=menus.find(c.arg(0));if(it==menus.end()){set_last_error(1401);return 0;}
            drop_menu(it->first,drop_menu);return 1;
        });
        // Locates an item by position (this menu only) or by command id (this menu and its submenus, depth first).
        auto find_item=[this](uint32_t handle,uint32_t id,uint32_t flags,uint32_t& owner,size_t& index,auto& self)->bool{
            auto it=menus.find(handle);if(it==menus.end())return false;
            if(flags&kMfByPosition){if(id>=it->second.items.size())return false;owner=handle;index=id;return true;}
            for(size_t i=0;i<it->second.items.size();++i){
                const MenuItem& item=it->second.items[i];
                if(item.type&kMfPopup){if(item.submenu==id){owner=handle;index=i;return true;}if(item.submenu&&self(item.submenu,id,flags,owner,index,self))return true;}
                else if(item.id==id&&(!(item.type&kMfSeparator)||id)){owner=handle;index=i;return true;}
            }
            return false;
        };
        reg.add("user32.dll","GetSubMenu",Conv::Stdcall,2,[this](Cpu& c)->uint32_t{
            auto it=menus.find(c.arg(0));if(it==menus.end()){set_last_error(1401);return 0;}
            const uint32_t pos=c.arg(1);return pos<it->second.items.size()?it->second.items[pos].submenu:0u;
        });
        reg.add("user32.dll","GetMenuState",Conv::Stdcall,3,[this,find_item](Cpu& c)->uint32_t{
            if(!menus.count(c.arg(0))){set_last_error(1401);return 0xffffffffu;}
            uint32_t owner=0;size_t index=0;if(!find_item(c.arg(0),c.arg(1),c.arg(2),owner,index,find_item))return 0xffffffffu;
            const MenuItem& item=menus.at(owner).items[index];
            if(item.type&kMfPopup){const auto sub=menus.find(item.submenu);if(sub==menus.end())return 0xffffffffu;return (uint32_t(sub->second.items.size())<<8)|((item.state|item.type)&0xffu);}
            return item.state|item.type;
        });
        reg.add("user32.dll","CheckMenuItem",Conv::Stdcall,3,[this,find_item](Cpu& c)->uint32_t{
            if(!menus.count(c.arg(0))){set_last_error(1401);return 0xffffffffu;}
            uint32_t owner=0;size_t index=0;if(!find_item(c.arg(0),c.arg(1),c.arg(2),owner,index,find_item))return 0xffffffffu;
            MenuItem& item=menus.at(owner).items[index];const uint32_t previous=item.state&kMfChecked;
            if(c.arg(2)&kMfChecked)item.state|=kMfChecked;else item.state&=~kMfChecked;
            return previous;
        });
    }
    // GUI launcher guests have no attached console. Console-title APIs therefore
    // fail with ERROR_INVALID_HANDLE, as they do for a Windows process without one.
    auto no_console = [this](Cpu&) -> uint32_t { set_last_error(6); return 0; };
    reg.add("kernel32.dll", "SetConsoleTitleA", Conv::Stdcall, 1, no_console);
    reg.add("kernel32.dll", "SetConsoleTitleW", Conv::Stdcall, 1, no_console);
    reg.add("kernel32.dll", "GetConsoleTitleA", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t { (void)c; set_last_error(6); return 0; });
    reg.add("kernel32.dll", "GetConsoleTitleW", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t { (void)c; set_last_error(6); return 0; });
    reg.add("kernel32.dll", "AllocConsole", Conv::Stdcall, 0, [this](Cpu&) -> uint32_t { set_last_error(5); return 0; });
    reg.add("kernel32.dll", "FreeConsole", Conv::Stdcall, 0, [this](Cpu&) -> uint32_t { set_last_error(87); return 0; });
    reg.add("kernel32.dll", "AttachConsole", Conv::Stdcall, 1, [this](Cpu&) -> uint32_t { set_last_error(6); return 0; });
    // Standard handles are process state; the initial values address the Play sinks.
    reg.add("kernel32.dll", "GetStdHandle", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        auto it = std_handles.find(int32_t(c.arg(0)));
        if (it == std_handles.end()) { set_last_error(87); return 0xFFFFFFFFu; }
        return it->second;
    });
    reg.add("kernel32.dll", "SetStdHandle", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        auto it = std_handles.find(int32_t(c.arg(0)));
        if (it == std_handles.end()) { set_last_error(87); return 0; }
        it->second = c.arg(1); return 1;
    });
    // The UWP guest has no attached console: these APIs fail with ERROR_INVALID_HANDLE,
    // rather than claiming that the host's redirected streams are console buffers.
    reg.add("kernel32.dll", "GetConsoleCP", Conv::Stdcall, 0, no_console);
    reg.add("kernel32.dll", "GetConsoleOutputCP", Conv::Stdcall, 0, no_console);
    reg.add("kernel32.dll", "GetConsoleMode", Conv::Stdcall, 2, no_console);
    reg.add("kernel32.dll", "SetConsoleMode", Conv::Stdcall, 2, no_console);
    reg.add("kernel32.dll", "ReadConsoleA", Conv::Stdcall, 5, no_console);
    reg.add("kernel32.dll", "ReadConsoleW", Conv::Stdcall, 5, no_console);
    reg.add("kernel32.dll", "ReadConsoleInputA", Conv::Stdcall, 4, no_console);
    reg.add("kernel32.dll", "ReadConsoleInputW", Conv::Stdcall, 4, no_console);
    reg.add("kernel32.dll", "PeekConsoleInputA", Conv::Stdcall, 4, no_console);
    reg.add("kernel32.dll", "GetNumberOfConsoleInputEvents", Conv::Stdcall, 2, no_console);
    // No child processes in the sandbox: the launch is refused with ERROR_ACCESS_DENIED and only the executable token is logged (arguments may carry secrets).
    reg.add("kernel32.dll", "CreateProcessW", Conv::Stdcall, 10, [this](Cpu& c) -> uint32_t {
        if (!c.arg(0) && !c.arg(1)) { set_last_error(87); return 0; }
        std::u16string raw = c.arg(0) ? wstr(c.arg(0)) : wstr(c.arg(1));
        size_t pos = 0;
        while (pos < raw.size() && (raw[pos] == u' ' || raw[pos] == u'\t')) ++pos;
        std::u16string image;
        if (c.arg(0)) {
            image = raw.substr(pos);
        } else if (pos < raw.size() && raw[pos] == u'"') {
            const size_t end = raw.find(u'"', pos + 1);
            if (end != std::u16string::npos) image = raw.substr(pos + 1, end - pos - 1);
        } else {
            size_t end = pos;
            while (end < raw.size() && raw[end] != u' ' && raw[end] != u'\t') ++end;
            image = raw.substr(pos, end - pos);
        }
        std::string exe;
        for (char16_t ch : image) exe.push_back(ch >= 0x20 && ch < 0x7f ? char(ch) : '?');
        emit(2, exe.empty() ? "x86: CreateProcessW refused, no child processes in the sandbox\n"
                            : "x86: CreateProcessW refused, no child processes in the sandbox: " + exe + "\n");
        set_last_error(5); return 0; });
    reg.add("kernel32.dll", "CreatePipe", Conv::Stdcall, 4, [this](Cpu&) -> uint32_t { set_last_error(50); return 0; });  // ERROR_NOT_SUPPORTED: no anonymous pipe route
    // The current-process pseudo handle (GetCurrentProcess) is still running; any other handle names no process here.
    // Views mapped via ntdll!NtMapViewOfSection live in [0x64000000, section_top); UnmapViewOfFile delegates to the same
    // no-op unmap semantics as NtUnmapViewOfSection and fails with ERROR_INVALID_ADDRESS for any other address.
    reg.add("kernel32.dll", "UnmapViewOfFile", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        const uint32_t addr = c.arg(0);
        if (live_view(addr) != file_views.end()) { unmap_view(addr); set_last_error(0); return 1; }
        // An address inside a file mapping's pages that is no live view, or pages already freed, was unmapped before.
        bool stale = mem.free_range(addr, 1);
        for (auto& [at, v] : file_views) if (v.base == at && addr >= at && addr - at < v.size) stale = true;
        if (!stale && addr >= 0x64000000u && addr < section_top) { set_last_error(0); return 1; }
        set_last_error(487); return 0; });
    // FlushViewOfFile(base, bytes): writes the dirty bytes of a shared writable view back to its file; bytes 0 means to the end of the view.
    reg.add("kernel32.dll", "FlushViewOfFile", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        const uint32_t addr = c.arg(0), bytes = c.arg(1);
        for (auto& [at, v] : file_views) {
            if (!v.live || addr < at || addr - at >= v.size) continue;
            // An alias flushes through the view that owns its pages, which carries any write upgrade.
            const uint32_t base = v.base, room = file_views[base].size - (addr - base);
            const uint32_t len = bytes ? std::min(bytes, room) : std::min(v.size - (addr - at), room);
            if (!flush_view(base, file_views[base], addr, len)) return 0;
            set_last_error(0); return 1;
        }
        set_last_error(487); return 0; });
    // OVERLAPPED is {Internal(NTSTATUS), InternalHigh(bytes), Offset.., hEvent}. A pending status is completed only by the
    // guest itself, through the event it supplied; there is no host I/O to wait on, so an unsignaled wait faults like WaitForSingleObject.
    reg.add("kernel32.dll", "GetOverlappedResult", Conv::Stdcall, 4, [this](Cpu& c) -> uint32_t {
        const uint32_t ov=c.arg(1),out=c.arg(2);
        if(!ov||!out){set_last_error(87);return 0;}
        uint32_t status=mem.r32(ov);
        if(status==0x103u){
            if(!c.arg(3)){set_last_error(996);return 0;}  // ERROR_IO_INCOMPLETE
            run_pending_threads(c);
            status=mem.r32(ov);
            if(status==0x103u){
                const uint32_t ev=mem.r32(ov+16);
                if(!sync_handles.count(ev))throw Fault(FaultKind::Unsupported,c.eip,c.eip,"GetOverlappedResult: wait on a request that cannot complete");
                const uint32_t wr=sync_wait(c,ev,0xffffffffu);
                if(wr!=0&&wr!=0x80u){set_last_error(6);return 0;}
                status=mem.r32(ov);
            }
        }
        mem.w32(out,mem.r32(ov+4));
        if(status==0x103u){set_last_error(996);return 0;}  // woken but the guest never updated Internal from STATUS_PENDING
        if(status<0x80000000u){set_last_error(0);return 1;}
        set_last_error(status==0x80000005u?234u:status==0xC0000011u?38u:status==0xC0000120u?995u:status==0xC000014Bu?109u:317u);  // more data, EOF, cancelled, broken pipe; else ERROR_MR_MID_NOT_FOUND
        return 0; });
    reg.add("kernel32.dll", "GetExitCodeProcess", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        if (!c.arg(1)) { set_last_error(87); return 0; }
        if (c.arg(0) != 0xFFFFFFFFu && !process_handles.count(c.arg(0))) { set_last_error(6); return 0; }
        mem.w32(c.arg(1), 259u); set_last_error(0); return 1; });  // STILL_ACTIVE
    reg.add("kernel32.dll", "Beep", Conv::Stdcall, 2, [](Cpu&) -> uint32_t { return 1; });  // no sound device: TRUE, no output
    reg.add("kernel32.dll", "SetErrorMode", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        const uint32_t previous = error_mode; error_mode = c.arg(0); return previous; });
    // DelayLoadFailureHook raises a noncontinuable exception on Windows/Wine; fail closed here.
    reg.add("kernel32.dll", "DelayLoadFailureHook", Conv::Stdcall, 2, [](Cpu& c) -> uint32_t {
        throw Fault(FaultKind::Unsupported, c.eip, 0xC06D007Eu, "DelayLoadFailureHook: unresolved delay-load import"); });
    // The guest has no attached debugger. Windows reports FALSE and discards
    // OutputDebugString calls when no debugger is present.
    reg.add("kernel32.dll", "IsDebuggerPresent", Conv::Stdcall, 0, [](Cpu&) -> uint32_t { return 0; });
    reg.add("kernel32.dll", "OutputDebugStringA", Conv::Stdcall, 1, [](Cpu& c) -> uint32_t { c.trace_debug_string(c.arg(0), false); return 0; });
    reg.add("kernel32.dll", "OutputDebugStringW", Conv::Stdcall, 1, [](Cpu& c) -> uint32_t { c.trace_debug_string(c.arg(0), true); return 0; });
    // The guest's file APIs use the Windows ANSI code-page path surface; no
    // SetFileApisToOEM route is exposed, so the process remains in ANSI mode.
    reg.add("kernel32.dll", "AreFileApisANSI", Conv::Stdcall, 0, [](Cpu&) -> uint32_t { return 1; });
    auto guard_file = [this](const char* operation, const std::u16string& path) {
        if (host.destructive_file_guard && host.destructive_file_guard(operation, path)) return true;
        set_last_error(5); return false;  // ERROR_ACCESS_DENIED; missing policy fails closed
    };
    auto narrow_path = [](const std::string& path) { std::u16string out; out.reserve(path.size()); for (unsigned char c : path) out.push_back(char16_t(c)); return out; };
    auto cp1252_hi = []() -> const uint16_t* {
        static const uint16_t tbl[32] = {
            0x20AC,0x0081,0x201A,0x0192,0x201E,0x2026,0x2020,0x2021,
            0x02C6,0x2030,0x0160,0x2039,0x0152,0x008D,0x017D,0x008F,
            0x0090,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,
            0x02DC,0x2122,0x0161,0x203A,0x0153,0x009D,0x017E,0x0178};
        return tbl;
    };
    auto decode_ansi = [this, cp1252_hi](const std::string& s) -> std::u16string {
        if (s.empty()) return {};
        if (host.nls_call) {
            Host::NlsRequest req{}; req.operation = Host::NlsOperation::MultiByteToWideChar; req.code_page = 0;  // CP_ACP
            req.input.assign(s.begin(), s.end()); req.input_length = int32_t(s.size());
            req.output_null = true; req.output_capacity = 0;
            Host::NlsResponse probe = host.nls_call(req);
            if (probe.result > 0) {
                req.output_null = false; req.output_capacity = probe.result;
                Host::NlsResponse conv = host.nls_call(req);
                if (conv.result > 0 && conv.output.size() == size_t(conv.result) * 2) {
                    std::u16string out(conv.result, u'\0');
                    std::memcpy(out.data(), conv.output.data(), conv.output.size());
                    return out;
                }
            }
        }
        const uint16_t* hi = cp1252_hi();
        std::u16string out; out.reserve(s.size());
        for (unsigned char ch : s) out.push_back(ch >= 0x80 && ch <= 0x9F ? char16_t(hi[ch - 0x80]) : char16_t(ch));
        return out;
    };
    auto encode_ansi = [this, cp1252_hi](const std::u16string& w) -> std::string {
        if (w.empty()) return {};
        if (host.nls_call) {
            Host::NlsRequest req{}; req.operation = Host::NlsOperation::WideCharToMultiByte; req.code_page = 0;  // CP_ACP
            req.input.resize(w.size() * 2); std::memcpy(req.input.data(), w.data(), req.input.size());
            req.input_length = int32_t(w.size()); req.output_null = true; req.output_capacity = 0;
            Host::NlsResponse probe = host.nls_call(req);
            if (probe.result > 0) {
                req.output_null = false; req.output_capacity = probe.result;
                Host::NlsResponse conv = host.nls_call(req);
                if (conv.result > 0 && conv.output.size() == conv.result)
                    return std::string(conv.output.begin(), conv.output.end());
            }
        }
        const uint16_t* hi = cp1252_hi();
        std::string out; out.reserve(w.size());
        for (char16_t ch : w) {
            if (ch < 0x80 || (ch >= 0xA0 && ch <= 0xFF)) { out.push_back(char(ch)); continue; }
            char mapped = '?';
            for (int i = 0; i < 32; ++i) if (hi[i] == uint16_t(ch)) { mapped = char(0x80 + i); break; }
            out.push_back(mapped);
        }
        return out;
    };
    auto native_file = [this](uint32_t h, Host::FileCall& call) {
        auto it=file_handles.find(h); if(it==file_handles.end()){set_last_error(6);return false;}
        call.handle=it->second; return true;
    };
    // A synchronous OVERLAPPED request is readable and writable over its 20 bytes.
    auto overlapped_ok = [this](uint32_t ov) { return mem.range_accessible(ov,20,PROT_R) && mem.range_accessible(ov,20,PROT_W); };
    // Completes a synchronous OVERLAPPED request: Internal takes the status, InternalHigh the byte count, and the hEvent
    // is signaled when it names an event. Bit 0 of hEvent is a flag, so the flag-cleared value is the fallback: the
    // handles this host mints can be odd, so the exact value is tried first.
    auto finish_overlapped = [this](uint32_t ov, uint32_t status, uint32_t count) {
        mem.w32(ov,status); mem.w32(ov+4,count);
        const uint32_t raw=mem.r32(ov+16);
        auto h=sync_handles.find(raw);
        if(h==sync_handles.end()) h=sync_handles.find(raw&~1u);
        if(h==sync_handles.end()||sync_objects[h->second].kind!=SyncKind::Event) return;
        auto& o=sync_objects[h->second]; o.signaled=true;
        if(o.native_event) native_event_set(o.native_event);
    };
    // Simple file operations preserve the native kernel32 result and last error.
    reg.add("kernel32.dll", "CreateDirectoryA", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        if(!c.arg(0)){set_last_error(87);return 0;}Host::FileCall q{Host::FileCall::Kind::AttributesA};q.operation=Host::FileCall::Operation::CreateDirectoryA;q.path_a=str(c.arg(0));
        if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}return 1; });
    reg.add("kernel32.dll", "CreateDirectoryW", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        if(!c.arg(0)||c.arg(1)){set_last_error(87);return 0;}Host::FileCall q{Host::FileCall::Kind::CreateDirectoryW};q.path_w=wstr(c.arg(0));if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}return 1; });
    reg.add("kernel32.dll", "RemoveDirectoryA", Conv::Stdcall, 1, [this,guard_file,narrow_path](Cpu& c) -> uint32_t {
        if(!c.arg(0)){set_last_error(87);return 0;}Host::FileCall q{Host::FileCall::Kind::RemoveDirectoryA};q.path_a=str(c.arg(0));if(!guard_file("RemoveDirectoryA",narrow_path(q.path_a)))return 0;if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}return 1; });
    reg.add("kernel32.dll", "RemoveDirectoryW", Conv::Stdcall, 1, [this,guard_file](Cpu& c) -> uint32_t {
        if(!c.arg(0)){set_last_error(87);return 0;}Host::FileCall q{Host::FileCall::Kind::RemoveDirectoryW};q.path_w=wstr(c.arg(0));if(!guard_file("RemoveDirectoryW",q.path_w))return 0;if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}return 1; });
    reg.add("kernel32.dll", "GetCurrentDirectoryA", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        Host::FileCall q{Host::FileCall::Kind::GetCurrentDirectoryA};q.args[0]=c.arg(0);if(c.arg(0)>(1u<<20)){set_last_error(87);return 0;}if(c.arg(0)&&!c.arg(1)){set_last_error(87);return 0;}if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}if(q.value<c.arg(0)&&q.value&&c.arg(1)){if(q.data.size()<q.value+1){set_last_error(87);return 0;}mem.write_bytes(c.arg(1),q.data.data(),uint32_t(q.value+1));}return uint32_t(q.value); });
    reg.add("kernel32.dll", "GetCurrentDirectoryW", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        Host::FileCall q{Host::FileCall::Kind::GetCurrentDirectoryW};q.args[0]=c.arg(0);if(c.arg(0)>(1u<<20)){set_last_error(87);return 0;}if(c.arg(0)&&!c.arg(1)){set_last_error(87);return 0;}if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}if(q.value<c.arg(0)&&q.value&&c.arg(1)){if(q.data.size()<(q.value+1)*2){set_last_error(87);return 0;}mem.write_bytes(c.arg(1),q.data.data(),uint32_t((q.value+1)*2));}return uint32_t(q.value); });
    reg.add("kernel32.dll", "SetCurrentDirectoryA", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        if(!c.arg(0)){set_last_error(87);return 0;}Host::FileCall q{Host::FileCall::Kind::SetCurrentDirectoryA};q.path_a=str(c.arg(0));if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}return 1; });
    reg.add("kernel32.dll", "SetCurrentDirectoryW", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        if(!c.arg(0)){set_last_error(87);return 0;}Host::FileCall q{Host::FileCall::Kind::SetCurrentDirectoryW};q.path_w=wstr(c.arg(0));if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}return 1; });
    auto find_first = [this](const char* name, Host::FileCall::Kind kind, bool wide, bool extended) {
        reg.add("kernel32.dll",name,Conv::Stdcall,extended?6:2,[this,kind,wide,extended](Cpu& c)->uint32_t {
            uint32_t path=c.arg(0),out=c.arg(extended?2:1);if(!path||!out||(extended&&c.arg(4))){set_last_error(87);return 0xffffffffu;}
            Host::FileCall q{kind};if(wide)q.path_w=wstr(path);else q.path_a=str(path);
            if(extended){q.args[0]=c.arg(1);q.args[1]=c.arg(3);q.args[2]=c.arg(5);}
            if(!call_file(q)){set_last_error(q.error?q.error:120);return 0xffffffffu;}
            const uint32_t size=wide?592u:320u;if(q.data.size()!=size){set_last_error(87);return 0xffffffffu;}
            mem.write_bytes(out,q.data.data(),size);set_last_error(q.error);uint32_t h=0x51000000u+(++find_serial);find_handles[h]=q.value;return h;
        });
    };
    find_first("FindFirstFileA",Host::FileCall::Kind::FindFirstA,false,false);
    find_first("FindFirstFileW",Host::FileCall::Kind::FindFirstW,true,false);
    find_first("FindFirstFileExA",Host::FileCall::Kind::FindFirstExA,false,true);
    find_first("FindFirstFileExW",Host::FileCall::Kind::FindFirstExW,true,true);
    auto find_next = [this](const char* name, Host::FileCall::Kind kind, bool wide) {
        reg.add("kernel32.dll",name,Conv::Stdcall,2,[this,kind,wide](Cpu& c)->uint32_t {
            auto it=find_handles.find(c.arg(0));if(it==find_handles.end()){set_last_error(6);return 0;}if(!c.arg(1)){set_last_error(87);return 0;}
            Host::FileCall q{kind};q.handle=it->second;if(!call_file(q)){set_last_error(q.error?q.error:18);return 0;}
            uint32_t size=wide?592u:320u;if(q.data.size()!=size){set_last_error(87);return 0;}mem.write_bytes(c.arg(1),q.data.data(),size);return 1;
        });
    };
    find_next("FindNextFileA",Host::FileCall::Kind::FindNextA,false);
    find_next("FindNextFileW",Host::FileCall::Kind::FindNextW,true);
    reg.add("kernel32.dll","FindClose",Conv::Stdcall,1,[this](Cpu& c)->uint32_t {
        auto it=find_handles.find(c.arg(0));if(it==find_handles.end()){set_last_error(6);return 0;}Host::FileCall q{Host::FileCall::Kind::FindClose};q.handle=it->second;if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}find_handles.erase(it);return 1; });
    reg.add("shell32.dll", "DragAcceptFiles", Conv::Stdcall, 2, [](Cpu&) -> uint32_t { return 0; });
    auto guid_read=[this](uint32_t address,uint8_t* bytes)->bool {
        if(!address)return false;
        auto value=mem.read_bytes(address,16);std::memcpy(bytes,value.data(),16);return true;
    };
    auto guid_equal=[](const uint8_t* left,const uint8_t* right)->bool { return std::memcmp(left,right,16)==0; };
    auto guid_parse=[](const std::u16string& text,uint8_t* out)->bool {
        auto hex=[](char16_t c)->int { if(c>=u'0'&&c<=u'9')return int(c-u'0');if(c>=u'a'&&c<=u'f')return int(c-u'a'+10);if(c>=u'A'&&c<=u'F')return int(c-u'A'+10);return -1; };
        size_t at=0;if(text.size()==38&&text.front()==u'{'&&text.back()==u'}')at=1;else if(text.size()!=36)return false;
        const unsigned groups[]={8,4,4,4,12};size_t pos=at;unsigned byte=0;
        for(unsigned group=0;group<5;++group){if(group&&text[pos++]!=u'-')return false;for(unsigned i=0;i<groups[group];i+=2){int high=hex(text[pos++]),low=hex(text[pos++]);if(high<0||low<0)return false;out[byte++]=uint8_t((high<<4)|low);}}
        if((at==1&&pos!=text.size()-1)||(!at&&pos!=text.size()))return false;
        uint8_t swap=out[0];out[0]=out[3];out[3]=swap;swap=out[1];out[1]=out[2];out[2]=swap;
        swap=out[4];out[4]=out[5];out[5]=swap;swap=out[6];out[6]=out[7];out[7]=swap;
        return true;
    };
    auto guid_string=[](const uint8_t* bytes)->std::u16string {
        uint32_t d1=uint32_t(bytes[0])|uint32_t(bytes[1])<<8|uint32_t(bytes[2])<<16|uint32_t(bytes[3])<<24;
        uint16_t d2=uint16_t(bytes[4])|uint16_t(bytes[5])<<8,d3=uint16_t(bytes[6])|uint16_t(bytes[7])<<8;
        char text[39];std::snprintf(text,sizeof(text),"{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",d1,d2,d3,bytes[8],bytes[9],bytes[10],bytes[11],bytes[12],bytes[13],bytes[14],bytes[15]);
        std::u16string result;for(unsigned i=0;i<38;++i)result.push_back(char16_t(uint8_t(text[i])));return result;
    };
    auto com_init=[this](uint32_t value,uint32_t model)->uint32_t {
        if(value)return 0x80070057u;
        uint32_t tid=mem.r32(cur_teb+0x24);if(!tid)tid=1;auto it=com_apartments.find(tid);
        if(it!=com_apartments.end()){if(it->second.first!=model)return 0x80010106u;++it->second.second;return 1;}com_apartments[tid]={model,1};return 0;
    };
    reg.add("ole32.dll","CoCreateInstance",Conv::Stdcall,5,[this,guid_read,guid_equal](Cpu& c)->uint32_t {
        // DirectInput8 (#340) first: SDL2's default joystick path creates it.
        if (c.arg(0) && c.arg(3) && c.arg(4)) {
            const uint32_t result = dinput8_cocreate(host.com, c);
            if (result != 0x80040154u) return result;
            const uint32_t engine = xact::cocreate(host.com, c);  // XACT 3.7 engine stand-in, see x86_xact.h
            if (engine != 0x80040154u) return engine;
            const uint32_t xa2 = xaudio2::cocreate(host.com, c);  // XAudio2 2.0-2.7 stand-in, see x86_xaudio2.h
            if (xa2 != 0x80040154u) return xa2;
            const uint32_t dx = dxdiag::cocreate(host.com, c);  // DxDiag provider stand-in, see x86_dxdiag.h
            if (dx != 0x80040154u) return dx;
        }
        static const uint8_t clsid_sound8[]={0x3f,0xcc,0x01,0x39,0xb5,0x84,0xa4,0x4f,0xba,0x35,0xaa,0x81,0x72,0xb8,0xa0,0x9b};
        static const uint8_t clsid_sound[]={0x46,0xd9,0xd4,0x47,0xe8,0x62,0xcf,0x11,0x93,0xbc,0x44,0x45,0x53,0x54,0x00,0x00};
        static const uint8_t iid_unknown[]={0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
        static const uint8_t iid_sound[]={0x83,0xfa,0x9a,0x27,0x81,0x49,0xce,0x11,0xa5,0x21,0,0x20,0xaf,0x0b,0xe5,0x60};
        static const uint8_t iid_sound8[]={0x93,0x7e,0x0a,0xc5,0x95,0xf3,0x34,0x48,0x9e,0xf6,0x7f,0xa9,0x9d,0xe5,0x09,0x66};
        if(!c.arg(4)||!c.arg(3)||!c.arg(0)){if(c.arg(4))mem.w32(c.arg(4),0);set_last_error(87);return 0x80004003u;}mem.w32(c.arg(4),0);if(c.arg(1))return 0x80040110u;
        uint8_t clsid[16],iid[16];if(!guid_read(c.arg(0),clsid)||!guid_read(c.arg(3),iid))return 0x80004003u;
        if(!guid_equal(clsid,clsid_sound8)&&!guid_equal(clsid,clsid_sound))return 0x80040154u;
        if(!guid_equal(iid,iid_unknown)&&!guid_equal(iid,iid_sound)&&!guid_equal(iid,iid_sound8))return 0x80004002u;
#if defined(_WIN32)
        if(!host.dsound_factory)return 0x80004001u;
        uint32_t guest=dsound_wrap_device(host.com,c,host,nullptr);if(!guest)return 0x80004001u;c.mem.w32(c.arg(4),guest);return 0;
#else
        return 0x80004001u;
#endif
    });
    reg.add("ole32.dll","CoSetProxyBlanket",Conv::Stdcall,8,[](Cpu&) -> uint32_t {
        return 0x80004001u; // E_NOTIMPL: the x86 guest has no proxy manager
    });
    reg.add("ole32.dll","CoInitialize",Conv::Stdcall,1,[com_init](Cpu& c)->uint32_t { return com_init(c.arg(0),2); });
    reg.add("ole32.dll","CoInitializeEx",Conv::Stdcall,2,[com_init](Cpu& c)->uint32_t {
        uint32_t flags=c.arg(1);if(flags&~0xEu)return 0x80070057u;return com_init(c.arg(0),flags&2u);
    });
    reg.add("ole32.dll","CoUninitialize",Conv::Stdcall,0,[this](Cpu&)->uint32_t {
        uint32_t tid=mem.r32(cur_teb+0x24);if(!tid)tid=1;auto it=com_apartments.find(tid);if(it!=com_apartments.end()&&!--it->second.second)com_apartments.erase(it);return 0;
    });
    reg.add("ole32.dll","OleInitialize",Conv::Stdcall,1,[com_init](Cpu& c)->uint32_t { return com_init(c.arg(0),2); });
    reg.add("ole32.dll","OleUninitialize",Conv::Stdcall,0,[this](Cpu&)->uint32_t {
        uint32_t tid=mem.r32(cur_teb+0x24);if(!tid)tid=1;auto it=com_apartments.find(tid);if(it!=com_apartments.end()&&!--it->second.second)com_apartments.erase(it);return 0;
    });
    reg.add("ole32.dll","CoTaskMemAlloc",Conv::Stdcall,1,[this](Cpu& c)->uint32_t { return heap.try_alloc(c.arg(0)); });
    reg.add("ole32.dll","CoTaskMemFree",Conv::Stdcall,1,[this](Cpu& c)->uint32_t { if(c.arg(0)&&heap.size_of(c.arg(0)))heap.release(c.arg(0));return 0; });
    reg.add("ole32.dll","CoTaskMemRealloc",Conv::Stdcall,2,[this](Cpu& c)->uint32_t {
        uint32_t old=c.arg(0),size=c.arg(1);if(!old)return size?heap.try_alloc(size):0;if(!heap.size_of(old))return 0;if(!size){heap.release(old);return 0;}return heap.try_realloc(old,size);
    });
    reg.add("ole32.dll","CoCreateGuid",Conv::Stdcall,1,[this](Cpu& c)->uint32_t {
        if(!c.arg(0)){set_last_error(87);return 0x80004003u;}uint8_t bytes[16]{};if(!host.random_bytes||!host.random_bytes(bytes,16))return 0x80004001u;bytes[7]=uint8_t((bytes[7]&0x0f)|0x40);bytes[8]=uint8_t((bytes[8]&0x3f)|0x80);mem.write_bytes(c.arg(0),bytes,16);return 0;
    });
    reg.add("ole32.dll","StringFromGUID2",Conv::Stdcall,3,[this,guid_read,guid_string](Cpu& c)->uint32_t {
        if(!c.arg(0)||!c.arg(1)||c.arg(2)<39){set_last_error(87);return 0;}uint8_t bytes[16];if(!guid_read(c.arg(0),bytes))return 0;auto text=guid_string(bytes);for(size_t i=0;i<text.size();++i)mem.w(c.arg(1)+uint32_t(i*2),text[i],2);mem.w(c.arg(1)+uint32_t(text.size()*2),0,2);return uint32_t(text.size()+1);
    });
    auto guid_from_string=[this,guid_parse](Cpu& c)->uint32_t {
        if(!c.arg(0)||!c.arg(1)){set_last_error(87);return 0x80004003u;}uint8_t bytes[16];if(!guid_parse(wstr(c.arg(0)),bytes))return 0x800401f3u;mem.write_bytes(c.arg(1),bytes,16);return 0;
    };
    reg.add("ole32.dll","CLSIDFromString",Conv::Stdcall,2,guid_from_string);
    reg.add("ole32.dll","IIDFromString",Conv::Stdcall,2,guid_from_string);
    reg.add("ole32.dll","PropVariantClear",Conv::Stdcall,1,[this](Cpu& c)->uint32_t {
        uint32_t address=c.arg(0);if(!address){set_last_error(87);return 0x80004003u;}uint16_t vt=uint16_t(mem.r(address,2));if(vt&0x4000u)return 0x80004001u;
        const uint16_t supported[]={0,1,2,3,4,5,6,7,10,11,16,17,18,19,20,21,22,23,25};for(uint16_t value:supported)if(vt==value){mem.w(address,0,2);return 0;}return 0x80004001u;
    });
    reg.add("oleaut32.dll","SysAllocString",Conv::Stdcall,1,[this](Cpu& c)->uint32_t {
        if(!c.arg(0))return 0;
        const auto text=wstr(c.arg(0));const uint64_t bytes=uint64_t(text.size())*2;
        if(bytes>0x7ffffff0u)return 0;
        const uint32_t base=heap.alloc(uint32_t(bytes+6));mem.w32(base,uint32_t(bytes));
        for(size_t i=0;i<text.size();++i)mem.w(base+4+uint32_t(i*2),text[i],2);
        mem.w(base+4+uint32_t(bytes),0,2);return base+4;
    });
    reg.add_ordinal("oleaut32.dll",2,"SysAllocString");
    reg.add("oleaut32.dll","SysFreeString",Conv::Stdcall,1,[this](Cpu& c)->uint32_t {
        const uint32_t bstr=c.arg(0);if(bstr&&bstr>=4&&heap.size_of(bstr-4))heap.release(bstr-4);return 0;
    });
    reg.add_ordinal("oleaut32.dll",6,"SysFreeString");
    reg.add("oleaut32.dll","VariantInit",Conv::Stdcall,1,[this](Cpu& c)->uint32_t {
        if(!c.arg(0))return 0;
        for(unsigned i=0;i<16;++i)mem.w8(c.arg(0)+i,0);
        return 0;
    });
    reg.add_ordinal("oleaut32.dll",8,"VariantInit");
    reg.add("oleaut32.dll","VariantClear",Conv::Stdcall,1,[this](Cpu& c)->uint32_t {
        const uint32_t address=c.arg(0);if(!address)return 0x80070057u;const uint16_t vt=uint16_t(mem.r(address,2));
        if(vt==0){for(unsigned i=0;i<16;++i)mem.w8(address+i,0);return 0;}
        if(vt==8){const uint32_t bstr=mem.r32(address+8);if(bstr&&bstr>=4&&heap.size_of(bstr-4))heap.release(bstr-4);for(unsigned i=0;i<16;++i)mem.w8(address+i,0);return 0;}
        // POD scalars own no memory: VT_NULL, I2, I4, R4, R8, CY, DATE, ERROR, BOOL, DECIMAL, I1, UI1, UI2, UI4, I8, UI8, INT, UINT.
        const uint16_t pod[]={1,2,3,4,5,6,7,10,11,14,16,17,18,19,20,21,22,23};
        for(uint16_t value:pod)if(vt==value){for(unsigned i=0;i<16;++i)mem.w8(address+i,0);return 0;}
        return 0x80004001u;
    });
    reg.add_ordinal("oleaut32.dll",9,"VariantClear");
    // SysAllocStringLen copies `len` characters (embedded NULs included), or leaves them zeroed for a NULL source, and always
    // terminates; SysStringLen reads the byte-length prefix. Ordinals #4 and #7 are oleaut32.dll's.
    reg.add("oleaut32.dll","SysAllocStringLen",Conv::Stdcall,2,[this](Cpu& c)->uint32_t {
        const uint64_t bytes=uint64_t(c.arg(1))*2;if(bytes>0x7ffffff0u)return 0;
        const uint32_t base=heap.alloc(uint32_t(bytes+6));if(!base)return 0;mem.w32(base,uint32_t(bytes));
        std::vector<uint8_t> text=c.arg(0)&&bytes?mem.read_bytes(c.arg(0),uint32_t(bytes)):std::vector<uint8_t>(size_t(bytes),0);
        if(bytes)mem.write_bytes(base+4,text.data(),uint32_t(bytes));
        mem.w(base+4+uint32_t(bytes),0,2);return base+4;
    });
    reg.add_ordinal("oleaut32.dll",4,"SysAllocStringLen");
    reg.add("oleaut32.dll","SysStringLen",Conv::Stdcall,1,[this](Cpu& c)->uint32_t { return c.arg(0)>=4?mem.r32(c.arg(0)-4)/2:0; });
    reg.add_ordinal("oleaut32.dll",7,"SysStringLen");
    reg.add("kernel32.dll", "DeleteFileA", Conv::Stdcall, 1, [this,guard_file,narrow_path](Cpu& c) -> uint32_t {
        if(!c.arg(0)){set_last_error(87);return 0;}Host::FileCall q{Host::FileCall::Kind::AttributesA};q.operation=Host::FileCall::Operation::DeleteA;q.path_a=str(c.arg(0));
        if(!guard_file("DeleteFileA",narrow_path(q.path_a)))return 0;
        if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}return 1; });
    reg.add("kernel32.dll", "DeleteFileW", Conv::Stdcall, 1, [this,guard_file](Cpu& c) -> uint32_t {
        if(!c.arg(0)){set_last_error(87);return 0;}Host::FileCall q{Host::FileCall::Kind::AttributesA};q.operation=Host::FileCall::Operation::DeleteW;q.path_w=wstr(c.arg(0));
        if(!guard_file("DeleteFileW",q.path_w))return 0;
        if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}return 1; });
    // File operations cross into Play's native kernel32_core layer through host HANDLEs;
    // guest pointers are decoded here, and no synthetic success is returned off-Play.
    reg.add("kernel32.dll", "CreateFileA", Conv::Stdcall, 7, [this,guard_file,narrow_path](Cpu& c) -> uint32_t {
        if(!c.arg(0)){set_last_error(87);return 0xffffffffu;}Host::FileCall q{Host::FileCall::Kind::CreateA}; q.path_a=str(c.arg(0));
        // FILE_FLAG_OVERLAPPED and FILE_FLAG_NO_BUFFERING stay in the guest: the host file layer is synchronous.
        q.args[0]=c.arg(1);q.args[1]=c.arg(2);q.args[2]=c.arg(4);q.args[3]=c.arg(5)&~0x60000000u;
        const uint32_t writes=0x40000000u|0x10000000u|0x02000000u|0x00000002u|0x00000004u|0x00000010u|0x00000100u|0x00010000u;
        if(((q.args[0]&writes)||q.args[2]==2||q.args[2]==5||(q.args[3]&0x04000000u))&&!guard_file("CreateFileA",narrow_path(q.path_a)))return 0xffffffffu;
        if(c.arg(6)){auto it=file_handles.find(c.arg(6));if(it==file_handles.end()){set_last_error(6);return 0xffffffffu;}q.template_handle=it->second;}
        if(!call_file(q)||q.value==UINT64_MAX){set_last_error(q.error?q.error:120);return 0xffffffffu;}set_last_error(q.error);return add_file_handle(q.value,(q.args[0]&0x52000006u)!=0); });
    reg.add("kernel32.dll", "CreateFileW", Conv::Stdcall, 7, [this,guard_file](Cpu& c) -> uint32_t {
        if(!c.arg(0)){set_last_error(87);return 0xffffffffu;}Host::FileCall q{Host::FileCall::Kind::CreateW}; q.path_w=wstr(c.arg(0));
        // FILE_FLAG_OVERLAPPED and FILE_FLAG_NO_BUFFERING stay in the guest: the host file layer is synchronous.
        q.args[0]=c.arg(1);q.args[1]=c.arg(2);q.args[2]=c.arg(4);q.args[3]=c.arg(5)&~0x60000000u;
        const uint32_t writes=0x40000000u|0x10000000u|0x02000000u|0x00000002u|0x00000004u|0x00000010u|0x00000100u|0x00010000u;
        if(((q.args[0]&writes)||q.args[2]==2||q.args[2]==5||(q.args[3]&0x04000000u))&&!guard_file("CreateFileW",q.path_w))return 0xffffffffu;
        if(c.arg(6)){auto it=file_handles.find(c.arg(6));if(it==file_handles.end()){set_last_error(6);return 0xffffffffu;}q.template_handle=it->second;}
        if(!call_file(q)||q.value==UINT64_MAX){set_last_error(q.error?q.error:120);return 0xffffffffu;}set_last_error(q.error);return add_file_handle(q.value,(q.args[0]&0x52000006u)!=0); });
    reg.add("kernel32.dll", "ReadFile", Conv::Stdcall, 5, [this,native_file,overlapped_ok,finish_overlapped](Cpu& c) -> uint32_t {
        // Windows has no ReadFile size cap: a whole-file read of a module over
        // 16 MiB must succeed. The host read goes in 16 MiB chunks until EOF.
        uint32_t n=c.arg(2),out=c.arg(3),done=0; const uint32_t ov=c.arg(4);
        if((!out&&!ov)||uint64_t(c.arg(1))+n>(1ull<<32)||(n&&!mem.range_accessible(c.arg(1),n,PROT_W))||(out&&!mem.range_accessible(out,4,PROT_W))||(ov&&!overlapped_ok(ov))){set_last_error(87);return 0;}
        if(ov){
            // Synchronous OVERLAPPED: the read starts at the 64-bit Offset and the file position is restored afterwards.
            const auto it=file_handles.find(c.arg(0));if(it==file_handles.end()){set_last_error(6);return 0;}
            const uint64_t pos=uint64_t(mem.r32(ov+8))|(uint64_t(mem.r32(ov+12))<<32);
            std::vector<uint8_t> chunk(std::min(n,1u<<24));
            while(done<n){
                const uint32_t want=std::min(n-done,1u<<24);
                uint32_t got=0,error=0;
                if(!file_read_at(it->second,pos+done,want,chunk.data(),got,error)){if(out)mem.w32(out,done);finish_overlapped(ov,0xC0000001u,done);set_last_error(error?error:120);return 0;}
                if(got)mem.write_bytes(c.arg(1)+done,chunk.data(),got);
                done+=got;if(got<want)break;
            }
            if(done==0&&n>0){  // end of file: STATUS_END_OF_FILE and ERROR_HANDLE_EOF
                if(out)mem.w32(out,0u);
                finish_overlapped(ov,0xC0000011u,0u);set_last_error(38);return 0;
            }
            if(out)mem.w32(out,done);
            finish_overlapped(ov,0u,done);set_last_error(0);return 1;
        }
        do {
        const uint32_t want=std::min(n-done,1u<<24);
        Host::FileCall q{Host::FileCall::Kind::Read};if(!native_file(c.arg(0),q))return 0;q.args[0]=want;
        if(!call_file(q)){if(done){mem.w32(out,done);return 1;}set_last_error(q.error?q.error:120);return 0;}
        if(q.args[1]>want||q.data.size()<q.args[1]){set_last_error(87);return 0;}if(q.args[1])mem.write_bytes(c.arg(1)+done,q.data.data(),q.args[1]);
        done+=q.args[1];if(q.args[1]<want)break;
        } while(done<n);
        mem.w32(out,done);return 1; });
    reg.add("kernel32.dll", "GetFileSize", Conv::Stdcall, 2, [this,native_file](Cpu& c) -> uint32_t {
        Host::FileCall q{Host::FileCall::Kind::Size};if(!native_file(c.arg(0),q))return 0xffffffffu;q.args[0]=c.arg(1)!=0;
        if(!call_file(q)){set_last_error(q.error?q.error:120);return 0xffffffffu;}if(c.arg(1))mem.w32(c.arg(1),q.args[1]);set_last_error(0);return uint32_t(q.value); });
    reg.add("kernel32.dll", "GetFileTime", Conv::Stdcall, 4, [this,native_file](Cpu& c) -> uint32_t {
        Host::FileCall q{Host::FileCall::Kind::Time};if(!native_file(c.arg(0),q))return 0;
        for(unsigned i=0;i<3;++i) q.args[i]=c.arg(i+1)!=0;
        if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}
        for(unsigned i=0;i<3;++i) { uint32_t dst=c.arg(i+1); if(dst) mem.write_bytes(dst,q.data.data()+8*i,8); }
        return 1; });
    reg.add("kernel32.dll", "GetFileAttributesA", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        Host::FileCall q{Host::FileCall::Kind::AttributesA};q.path_a=str(c.arg(0));if(!call_file(q)){set_last_error(q.error?q.error:120);return 0xffffffffu;}return uint32_t(q.value); });
    reg.add("kernel32.dll", "GetFileAttributesW", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        std::u16string wide = wstr(c.arg(0));
        std::string narrow_path; bool ascii = true;
        for (char16_t ch : wide) { if (ch > 0x7f) { ascii = false; break; } narrow_path.push_back(char(ch)); }
        if (host.file_call && ascii) {
            Host::FileCall q{Host::FileCall::Kind::AttributesA}; q.path_a = narrow_path;
            if (call_file(q)) return uint32_t(q.value);
            set_last_error(q.error ? q.error : 120); return 0xFFFFFFFFu;
        }
#if defined(_WIN32)
        using Fn = DWORD (WINAPI*)(LPCWSTR);
        static HMODULE k32 = LoadLibraryExW(L"kernel32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto fn = k32 ? reinterpret_cast<Fn>(GetProcAddress(k32, "GetFileAttributesW")) : nullptr;
        if (!fn) { set_last_error(ERROR_CALL_NOT_IMPLEMENTED); return 0xFFFFFFFFu; }
        std::u16string input = wstr(c.arg(0)); input.push_back(0);
        DWORD attributes = fn(reinterpret_cast<LPCWSTR>(input.data()));
        set_last_error(GetLastError());
        return attributes;
#else
        (void)c;
        set_last_error(120);  // ERROR_CALL_NOT_IMPLEMENTED on the off-device host
        return 0xFFFFFFFFu;
#endif
    });
    reg.add("kernel32.dll", "GetFileAttributesExW", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t {
        std::u16string wide = wstr(c.arg(0));
        std::string narrow_path; bool ascii = true;
        for (char16_t ch : wide) { if (ch > 0x7f) { ascii = false; break; } narrow_path.push_back(char(ch)); }
        if (host.file_call && ascii) {
            Host::FileCall q{Host::FileCall::Kind::AttributesA}; q.path_a = narrow_path;
            q.args[0] = c.arg(1); q.args[1] = 1;
            if (!call_file(q)) { set_last_error(q.error ? q.error : 120); return 0; }
            if (c.arg(2) && !q.data.empty()) mem.write_bytes(c.arg(2), q.data.data(), uint32_t(q.data.size()));
            return 1;
        }
#if defined(_WIN32)
        using Fn = BOOL (WINAPI*)(LPCWSTR, GET_FILEEX_INFO_LEVELS, LPVOID);
        static HMODULE k32 = LoadLibraryExW(L"kernel32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto fn = k32 ? reinterpret_cast<Fn>(GetProcAddress(k32, "GetFileAttributesExW")) : nullptr;
        if (!fn) { set_last_error(ERROR_CALL_NOT_IMPLEMENTED); return 0; }
        std::u16string input = wstr(c.arg(0)); input.push_back(0);
        WIN32_FILE_ATTRIBUTE_DATA data{};
        BOOL ok = fn(reinterpret_cast<LPCWSTR>(input.data()), GET_FILEEX_INFO_LEVELS(c.arg(1)), &data);
        set_last_error(GetLastError());
        if (ok) mem.write_bytes(c.arg(2), &data, sizeof(data));
        return ok != FALSE;
#else
        (void)c;
        set_last_error(120);  // ERROR_CALL_NOT_IMPLEMENTED on the off-device host
        return 0;
#endif
    });
    // Remaining file family. Destructive or creating calls cross guard_file on every path they write or delete;
    // read-only queries do not. Links are refused with ERROR_NOT_SUPPORTED after the new name passes the guard.
    reg.add("kernel32.dll", "GetFileSizeEx", Conv::Stdcall, 2, [this,native_file](Cpu& c) -> uint32_t {
        if(!c.arg(1)){set_last_error(87);return 0;}
        Host::FileCall q{Host::FileCall::Kind::Size};if(!native_file(c.arg(0),q))return 0;q.args[0]=1;
        if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}
        mem.w32(c.arg(1),uint32_t(q.value));mem.w32(c.arg(1)+4,q.args[1]);set_last_error(0);return 1; });
    reg.add("kernel32.dll", "SetFileTime", Conv::Stdcall, 4, [this,native_file](Cpu& c) -> uint32_t {
        Host::FileCall q{Host::FileCall::Kind::SetTime};if(!native_file(c.arg(0),q))return 0;
        for(unsigned i=0;i<3;++i){q.args[i]=c.arg(i+1)!=0;if(c.arg(i+1)){auto b=mem.read_bytes(c.arg(i+1),8);q.data.insert(q.data.end(),b.begin(),b.end());}else q.data.insert(q.data.end(),8,0);}
        if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}set_last_error(0);return 1; });
    reg.add("kernel32.dll", "SetFileAttributesW", Conv::Stdcall, 2, [this,guard_file](Cpu& c) -> uint32_t {
        if(!c.arg(0)){set_last_error(87);return 0;}Host::FileCall q{Host::FileCall::Kind::SetAttributesW};q.path_w=wstr(c.arg(0));q.args[0]=c.arg(1);
        if(!guard_file("SetFileAttributesW",q.path_w))return 0;
        if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}return 1; });
    reg.add("kernel32.dll", "GetFileAttributesExA", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t {
        if(!c.arg(0)||!c.arg(2)||c.arg(1)){set_last_error(87);return 0;}
        Host::FileCall q{Host::FileCall::Kind::AttributesA};q.path_a=str(c.arg(0));q.args[0]=c.arg(1);q.args[1]=1;
        if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}
        mem.write_bytes(c.arg(2),q.data.data(),uint32_t(q.data.size()));set_last_error(0);return 1; });
    reg.add("kernel32.dll", "CopyFileA", Conv::Stdcall, 3, [this,guard_file,narrow_path](Cpu& c) -> uint32_t {
        if(!c.arg(0)||!c.arg(1)){set_last_error(87);return 0;}
        Host::FileCall q{Host::FileCall::Kind::Copy};q.operation=Host::FileCall::Operation::CopyFileA;q.path_a=str(c.arg(0));q.path2_a=str(c.arg(1));q.args[0]=c.arg(2)!=0;
        if(!guard_file("CopyFileA",narrow_path(q.path2_a)))return 0;
        if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}return 1; });
    reg.add("kernel32.dll", "CopyFileW", Conv::Stdcall, 3, [this,guard_file](Cpu& c) -> uint32_t {
        if(!c.arg(0)||!c.arg(1)){set_last_error(87);return 0;}
        Host::FileCall q{Host::FileCall::Kind::Copy};q.operation=Host::FileCall::Operation::CopyFileW;q.path_w=wstr(c.arg(0));q.path2_w=wstr(c.arg(1));q.args[0]=c.arg(2)!=0;
        if(!guard_file("CopyFileW",q.path2_w))return 0;
        if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}return 1; });
    reg.add("kernel32.dll", "MoveFileA", Conv::Stdcall, 2, [this,guard_file,narrow_path](Cpu& c) -> uint32_t {
        if(!c.arg(0)||!c.arg(1)){set_last_error(87);return 0;}
        Host::FileCall q{Host::FileCall::Kind::Move};q.operation=Host::FileCall::Operation::MoveFileA;q.path_a=str(c.arg(0));q.path2_a=str(c.arg(1));
        if(!guard_file("MoveFileA",narrow_path(q.path_a))||!guard_file("MoveFileA",narrow_path(q.path2_a)))return 0;
        if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}return 1; });
    reg.add("kernel32.dll", "MoveFileExA", Conv::Stdcall, 3, [this,guard_file,narrow_path](Cpu& c) -> uint32_t {
        if(!c.arg(0)||!c.arg(1)){set_last_error(87);return 0;}
        Host::FileCall q{Host::FileCall::Kind::Move};q.operation=Host::FileCall::Operation::MoveFileExA;q.path_a=str(c.arg(0));q.path2_a=str(c.arg(1));q.args[0]=c.arg(2);
        if(!guard_file("MoveFileExA",narrow_path(q.path_a))||!guard_file("MoveFileExA",narrow_path(q.path2_a)))return 0;
        if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}return 1; });
    reg.add("kernel32.dll", "MoveFileExW", Conv::Stdcall, 3, [this,guard_file](Cpu& c) -> uint32_t {
        if(!c.arg(0)||!c.arg(1)){set_last_error(87);return 0;}
        Host::FileCall q{Host::FileCall::Kind::Move};q.operation=Host::FileCall::Operation::MoveFileExW;q.path_w=wstr(c.arg(0));q.path2_w=wstr(c.arg(1));q.args[0]=c.arg(2);
        if(!guard_file("MoveFileExW",q.path_w)||!guard_file("MoveFileExW",q.path2_w))return 0;
        if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}return 1; });
    for(bool lock:{true,false}){reg.add("kernel32.dll", lock?"LockFile":"UnlockFile", Conv::Stdcall, 5, [this,native_file,lock](Cpu& c) -> uint32_t {
        Host::FileCall q{lock?Host::FileCall::Kind::Lock:Host::FileCall::Kind::Unlock};if(!native_file(c.arg(0),q))return 0;
        q.args[0]=c.arg(1);q.args[1]=c.arg(2);q.args[2]=c.arg(3);q.args[3]=c.arg(4);
        if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}set_last_error(0);return 1; });}
    reg.add("kernel32.dll", "GetTempPathW", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        if(!c.arg(1)&&c.arg(0)){set_last_error(87);return 0;}
        Host::FileCall q{Host::FileCall::Kind::TempPathW};q.args[0]=c.arg(0);
        if(!call_file(q)||!q.value){set_last_error(q.error?q.error:120);return 0;}
        if(q.value<c.arg(0)){mem.write_bytes(c.arg(1),q.data.data(),uint32_t(q.data.size()));mem.w(c.arg(1)+uint32_t(q.data.size()),0,2);}
        set_last_error(0);return uint32_t(q.value); });
    auto temp_file_target = [](const std::u16string& dir, const std::u16string& pfx, std::u16string& pfx3, std::u16string& target) -> bool {
        if (dir.empty()) return false;
        for (char16_t ch : pfx) if (ch == u'\\' || ch == u'/' || ch == u':') return false;
        pfx3 = pfx.substr(0, 3);
        const bool sep = dir.back() == u'\\' || dir.back() == u'/';
        target = dir + (sep ? u"" : u"\\") + pfx3 + u"0000.TMP";
        return true;
    };
    reg.add("kernel32.dll", "GetTempFileNameW", Conv::Stdcall, 4, [this,guard_file,temp_file_target](Cpu& c) -> uint32_t {
        if(!c.arg(0)||!c.arg(1)||!c.arg(3)){set_last_error(87);return 0;}
        Host::FileCall q{Host::FileCall::Kind::TempFileNameW};q.path_w=wstr(c.arg(0));
        std::u16string pfx3,target;
        if(!temp_file_target(q.path_w,wstr(c.arg(1)),pfx3,target)){set_last_error(123);return 0;}
        q.path2_w=pfx3;q.args[0]=c.arg(2);
        if(!guard_file("GetTempFileNameW",target))return 0;
        if(!call_file(q)||!q.value){set_last_error(q.error?q.error:120);return 0;}
        mem.write_bytes(c.arg(3),q.data.data(),uint32_t(q.data.size()));mem.w(c.arg(3)+uint32_t(q.data.size()),0,2);
        set_last_error(0);return uint32_t(q.value); });
    // ANSI form of GetTempFileNameW: decodes via CP_ACP, guards the effective target, and encodes the result back to ANSI.
    reg.add("kernel32.dll", "GetTempFileNameA", Conv::Stdcall, 4, [this,guard_file,decode_ansi,encode_ansi,temp_file_target](Cpu& c) -> uint32_t {
        if(!c.arg(0)||!c.arg(1)||!c.arg(3)){set_last_error(87);return 0;}
        Host::FileCall q{Host::FileCall::Kind::TempFileNameW};q.path_w=decode_ansi(str(c.arg(0)));
        std::u16string pfx3,target;
        if(!temp_file_target(q.path_w,decode_ansi(str(c.arg(1))),pfx3,target)){set_last_error(123);return 0;}
        q.path2_w=pfx3;q.args[0]=c.arg(2);
        if(!guard_file("GetTempFileNameA",target))return 0;
        if(!call_file(q)||!q.value){set_last_error(q.error?q.error:120);return 0;}
        const uint32_t units=uint32_t(q.data.size()/2);
        std::u16string out_w(units,u'\0');
        if(units)std::memcpy(out_w.data(),q.data.data(),size_t(units)*2);
        const std::string out_a=encode_ansi(out_w);
        if(out_a.size()>=260){
            if(c.arg(2)==0){Host::FileCall del{Host::FileCall::Kind::AttributesA};del.operation=Host::FileCall::Operation::DeleteW;del.path_w=out_w;call_file(del);}
            set_last_error(111);return 0;  // ERROR_BUFFER_OVERFLOW
        }
        if(!out_a.empty())mem.write_bytes(c.arg(3),out_a.data(),uint32_t(out_a.size()));
        mem.w8(c.arg(3)+uint32_t(out_a.size()),0);
        set_last_error(0);return uint32_t(q.value); });
    // A NULL lpRootPathName means the root of the current directory's volume (MSDN), not an invalid parameter.
    auto cwd_root=[this](std::u16string& root)->bool{
        Host::FileCall d{Host::FileCall::Kind::GetCurrentDirectoryW};d.args[0]=32768;
        if(!call_file(d)||d.data.size()<2){set_last_error(d.error?d.error:120);return false;}
        std::u16string cwd;
        for(size_t i=0;i+1<d.data.size();i+=2){uint16_t ch=uint16_t(d.data[i])|uint16_t(d.data[i+1])<<8;if(!ch)break;cwd.push_back(char16_t(ch));}
        if(cwd.size()>=2&&cwd[1]==u':')root=cwd.substr(0,2)+u"\\";
        else if(cwd.size()>=2&&cwd[0]==u'\\'&&cwd[1]==u'\\'){  // UNC: keep \\server\share and add the trailing separator
            const size_t server=cwd.find(u'\\',2),share=server==std::u16string::npos?server:cwd.find(u'\\',server+1);
            root=(share==std::u16string::npos?cwd:cwd.substr(0,share))+u"\\";
        }else root=cwd;
        return true; };
    reg.add("kernel32.dll", "GetDiskFreeSpaceW", Conv::Stdcall, 5, [this,cwd_root](Cpu& c) -> uint32_t {
        Host::FileCall q{Host::FileCall::Kind::DiskFreeW};
        if(c.arg(0))q.path_w=wstr(c.arg(0));else if(!cwd_root(q.path_w))return 0;
        if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}
        for(unsigned i=0;i<4;++i)if(c.arg(i+1))mem.w32(c.arg(i+1),q.args[i]);
        set_last_error(0);return 1; });
    reg.add("kernel32.dll", "GetDiskFreeSpaceA", Conv::Stdcall, 5, [this,decode_ansi,cwd_root](Cpu& c) -> uint32_t {
        Host::FileCall q{Host::FileCall::Kind::DiskFreeW};
        if(c.arg(0))q.path_w=decode_ansi(str(c.arg(0)));else if(!cwd_root(q.path_w))return 0;
        if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}
        for(unsigned i=0;i<4;++i)if(c.arg(i+1))mem.w32(c.arg(i+1),q.args[i]);
        set_last_error(0);return 1; });
    for(bool wide:{false,true}){std::string name=wide?"GetDiskFreeSpaceExW":"GetDiskFreeSpaceExA";reg.add("kernel32.dll", name, Conv::Stdcall, 4, [this,wide,cwd_root](Cpu& c) -> uint32_t {
        // The wide kind serves the NULL root of either variant: the root comes from the wide current directory.
        Host::FileCall q{wide||!c.arg(0)?Host::FileCall::Kind::DiskFreeExW:Host::FileCall::Kind::DiskFreeExA};
        if(!c.arg(0)){if(!cwd_root(q.path_w))return 0;}else if(wide)q.path_w=wstr(c.arg(0));else q.path_a=str(c.arg(0));
        if(!call_file(q)||q.data.size()<24){set_last_error(q.error?q.error:120);return 0;}
        for(unsigned i=0;i<3;++i)if(c.arg(i+1))mem.write_bytes(c.arg(i+1),q.data.data()+8*i,8);
        set_last_error(0);return 1; });}
    reg.add("kernel32.dll", "GetDriveTypeW", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        if(!c.arg(0))return 0;  // DRIVE_UNKNOWN
        Host::FileCall q{Host::FileCall::Kind::DriveTypeW};q.path_w=wstr(c.arg(0));
        if(!call_file(q))return 0;
        return uint32_t(q.value); });
    for(bool wide:{false,true}){
        reg.add("kernel32.dll", wide?"CreateHardLinkW":"CreateHardLinkA", Conv::Stdcall, 3, [this,guard_file,narrow_path,wide](Cpu& c) -> uint32_t {
            if(!c.arg(0)||!c.arg(1)){set_last_error(87);return 0;}
            const bool allowed=wide?guard_file("CreateHardLinkW",wstr(c.arg(0))):guard_file("CreateHardLinkA",narrow_path(str(c.arg(0))));
            if(!allowed)return 0;
            set_last_error(50);return 0; });  // ERROR_NOT_SUPPORTED: the sandbox does not create hard links
        reg.add("kernel32.dll", wide?"CreateSymbolicLinkW":"CreateSymbolicLinkA", Conv::Stdcall, 3, [this,guard_file,narrow_path,wide](Cpu& c) -> uint32_t {
            if(!c.arg(0)||!c.arg(1)){set_last_error(87);return 0;}
            const bool allowed=wide?guard_file("CreateSymbolicLinkW",wstr(c.arg(0))):guard_file("CreateSymbolicLinkA",narrow_path(str(c.arg(0))));
            if(!allowed)return 0;
            set_last_error(50);return 0; });  // ERROR_NOT_SUPPORTED: the sandbox does not create symbolic links
    }
    // A GUI guest has no console, so no handle is a console I/O handle.
    reg.add("kernel32.dll", "VerifyConsoleIoHandle", Conv::Stdcall, 1, [this](Cpu&) -> uint32_t { set_last_error(6); return 0; });
    // Version info. The VS_VERSION_INFO block is the file's RT_VERSION resource, read through the host file layer.
    // Read-only, so no guard_file, like the other query routes (GetFileAttributesA, CreateFile reads).
    auto version_block=[this](uint32_t namep,bool wide,std::vector<uint8_t>& block,uint32_t& error)->bool{
        constexpr uint32_t kMaxImage=64u*1024u*1024u;
        if(!namep){error=87;return false;}
        Host::FileCall open{Host::FileCall::Kind::CreateW};
        if(wide)open.path_w=wstr(namep);else{std::string path=str(namep);open.path_w.assign(path.begin(),path.end());}
        open.args[0]=0x80000000u;open.args[1]=3;open.args[2]=3;open.args[3]=0x80;
        if(!call_file(open)){error=open.error?open.error:120;return false;}
        const uint64_t handle=open.value;std::vector<uint8_t> image;bool ok=false;
        Host::FileCall size{Host::FileCall::Kind::Size};size.handle=handle;
        if(call_file(size)&&size.args[1]==0&&size.value<=kMaxImage){
            Host::FileCall read{Host::FileCall::Kind::Read};read.handle=handle;read.args[0]=uint32_t(size.value);
            ok=call_file(read)&&read.args[1]==size.value;if(ok)image=read.data;else error=read.error?read.error:5;
        }else error=size.error?size.error:223;  // ERROR_FILE_TOO_LARGE
        Host::FileCall close{Host::FileCall::Kind::Close};close.handle=handle;if(!call_file(close)&&ok){ok=false;error=close.error?close.error:5;}
        if(!ok)return false;
        uint32_t offset=0,length=0,why=0;
        if(!x86_version::find_version_resource(image,offset,length,why)){error=why;return false;}
        block.assign(image.begin()+offset,image.begin()+offset+length);return true;};
    auto get_version=[this,version_block](uint32_t namep,bool wide,uint32_t len,uint32_t data)->uint32_t{
        std::vector<uint8_t> block;uint32_t error=0;
        if(!version_block(namep,wide,block,error)){set_last_error(error);return 0;}
        if(!data||len<block.size()){set_last_error(122);return 0;}  // ERROR_INSUFFICIENT_BUFFER
        mem.write_bytes(data,block.data(),uint32_t(block.size()));set_last_error(0);return 1;};
    auto query_value=[this](uint32_t blockp,uint32_t subp,uint32_t out,uint32_t lenp,bool wide)->uint32_t{
        if(!blockp||!subp||!out){set_last_error(87);return 0;}
        const uint32_t total=mem.r(blockp,2);
        if(total<6){set_last_error(87);return 0;}
        const std::vector<uint8_t> block=mem.read_bytes(blockp,total);
        std::u16string sub;
        if(wide)sub=wstr(subp);else{for(unsigned char ch:str(subp))sub.push_back(char16_t(ch));}
        size_t value=0;uint32_t value_len=0;bool text=false;
        if(!x86_version::query(block,sub,value,value_len,text)){set_last_error(1813);return 0;}
        uint32_t address=blockp+uint32_t(value);
        if(!wide&&text){
            // ANSI callers get a narrow copy in the guest heap; the UTF-16 block itself is never rewritten.
            auto it=version_text.find(address);
            if(it==version_text.end()){
                std::string narrow;for(uint32_t i=0;i<value_len;++i){uint16_t ch=uint16_t(mem.r(address+2*i,2));narrow.push_back(ch<=0xff?char(ch):'?');}
                uint32_t copy=heap.alloc(uint32_t(narrow.size()));mem.write_bytes(copy,narrow.data(),uint32_t(narrow.size()));
                it=version_text.emplace(address,copy).first;
            }
            address=it->second;
        }
        mem.w32(out,address);if(lenp)mem.w32(lenp,value_len);set_last_error(0);return 1;};
    for(bool wide:{false,true}){
        reg.add("kernel32.dll", wide?"GetFileVersionInfoSizeW":"GetFileVersionInfoSizeA", Conv::Stdcall, 2, [version_block,wide,this](Cpu& c) -> uint32_t {
            std::vector<uint8_t> block;uint32_t error=0;
            if(!version_block(c.arg(0),wide,block,error)){set_last_error(error);return 0;}
            if(c.arg(1)){mem.w32(c.arg(1),0);}set_last_error(0);return uint32_t(block.size()); });
        reg.add("kernel32.dll", wide?"GetFileVersionInfoSizeExW":"GetFileVersionInfoSizeExA", Conv::Stdcall, 3, [version_block,wide,this](Cpu& c) -> uint32_t {
            std::vector<uint8_t> block;uint32_t error=0;
            if(!version_block(c.arg(1),wide,block,error)){set_last_error(error);return 0;}
            if(c.arg(2)){mem.w32(c.arg(2),0);}set_last_error(0);return uint32_t(block.size()); });
        reg.add("kernel32.dll", wide?"GetFileVersionInfoW":"GetFileVersionInfoA", Conv::Stdcall, 4, [get_version,wide](Cpu& c) -> uint32_t {
            return get_version(c.arg(0),wide,c.arg(2),c.arg(3)); });
        reg.add("kernel32.dll", wide?"GetFileVersionInfoExW":"GetFileVersionInfoExA", Conv::Stdcall, 5, [get_version,wide](Cpu& c) -> uint32_t {
            return get_version(c.arg(1),wide,c.arg(3),c.arg(4)); });
        reg.add("kernel32.dll", wide?"VerQueryValueW":"VerQueryValueA", Conv::Stdcall, 4, [query_value,wide](Cpu& c) -> uint32_t {
            return query_value(c.arg(0),c.arg(1),c.arg(2),c.arg(3),wide); });
    }
    // VerFindFile does no lookup: the file is taken as absent from the current, app and Windows directories (no
    // VFF_CURNEDEST or VFF_FILEINUSE). Shared files (VFFF_ISSHAREDFILE) target System32; private files target the app directory.
    for(bool wide:{false,true}){
        reg.add("kernel32.dll", wide?"VerFindFileW":"VerFindFileA", Conv::Stdcall, 8, [this,wide,decode_ansi,encode_ansi](Cpu& c) -> uint32_t {
            auto put=[this,wide,encode_ansi](uint32_t out,uint32_t lenp,const std::u16string& text)->uint32_t{
                const uint32_t cap=mem.r32(lenp);
                if(wide){
                    const uint32_t need=uint32_t(text.size())+1;
                    const uint32_t flags=cap<need?4u:0u;  // VFF_BUFFTOOSMALL
                    if(out&&cap){
                        const uint32_t fit=std::min(cap-1,uint32_t(text.size()));
                        for(uint32_t i=0;i<fit;++i)mem.w(out+2*i,text[i],2);
                        mem.w(out+2*fit,0,2);}
                    mem.w32(lenp,need);return flags;
                }
                const std::string narrow=encode_ansi(text);
                const uint32_t need=uint32_t(narrow.size())+1;
                const uint32_t flags=cap<need?4u:0u;  // VFF_BUFFTOOSMALL
                if(out&&cap){
                    const uint32_t fit=std::min(cap-1,uint32_t(narrow.size()));
                    if(fit)mem.write_bytes(out,narrow.data(),fit);
                    mem.w8(out+fit,0);}
                mem.w32(lenp,need);return flags;};
            const bool shared=(c.arg(0)&1u)!=0;  // VFFF_ISSHAREDFILE
            const std::u16string dest=shared?std::u16string(u"C:\\Windows\\System32")
                :(c.arg(3)?(wide?wstr(c.arg(3)):decode_ansi(str(c.arg(3)))):std::u16string());
            uint32_t flags=0;
            if(c.arg(6)&&c.arg(7))flags|=put(c.arg(6),c.arg(7),dest);
            if(c.arg(4)&&c.arg(5))flags|=put(c.arg(4),c.arg(5),std::u16string());
            return flags; });
    }
    reg.add("kernel32.dll", "SetFilePointer", Conv::Stdcall, 4, [this,native_file](Cpu& c) -> uint32_t {
        Host::FileCall q{Host::FileCall::Kind::Seek};if(!native_file(c.arg(0),q))return 0xffffffffu;
        q.args[0]=c.arg(1);q.args[1]=c.arg(2)?mem.r32(c.arg(2)):0;q.args[2]=c.arg(3);q.args[3]=c.arg(2)!=0;
        if(!call_file(q)){set_last_error(q.error?q.error:120);return 0xffffffffu;}if(c.arg(2))mem.w32(c.arg(2),q.args[1]);set_last_error(0);return uint32_t(q.value); });
    // x86 stdcall passes LARGE_INTEGER liDistanceToMove by value in two stack slots:
    // (hFile, distLow, distHigh, lpNewFilePointer, dwMoveMethod) = 20 bytes popped.
    reg.add("kernel32.dll", "SetFilePointerEx", Conv::Stdcall, 5, [this,native_file](Cpu& c) -> uint32_t {
        Host::FileCall q{Host::FileCall::Kind::SeekEx};if(!native_file(c.arg(0),q))return 0;
        q.distance=int64_t(uint64_t(c.arg(1))|(uint64_t(c.arg(2))<<32));q.method=c.arg(4);q.args[0]=c.arg(3)!=0;
        if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}if(c.arg(3)){mem.w32(c.arg(3),uint32_t(q.position));mem.w32(c.arg(3)+4,uint32_t(uint64_t(q.position)>>32));}return 1; });
    reg.add("kernel32.dll", "SetEndOfFile", Conv::Stdcall, 1, [this,native_file](Cpu& c) -> uint32_t {
        Host::FileCall q{Host::FileCall::Kind::End};if(!native_file(c.arg(0),q))return 0;if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}return 1; });
    reg.add("kernel32.dll", "FileTimeToSystemTime", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        Host::FileCall q{Host::FileCall::Kind::TimeConvert};q.data=mem.read_bytes(c.arg(0),8);if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}mem.write_bytes(c.arg(1),q.data.data(),16);return 1; });
    reg.add("kernel32.dll", "FileTimeToLocalFileTime", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        Host::FileCall q{Host::FileCall::Kind::TimeLocal};q.data=mem.read_bytes(c.arg(0),8);if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}mem.write_bytes(c.arg(1),q.data.data(),8);return 1; });
    reg.add("kernel32.dll", "SystemTimeToFileTime", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        if(!c.arg(0)||!c.arg(1)){set_last_error(87);return 0;}Host::FileCall q{Host::FileCall::Kind::TimeConvert};q.operation=Host::FileCall::Operation::SystemToFileTime;q.data=mem.read_bytes(c.arg(0),16);
        if(!call_file(q)){set_last_error(q.error?q.error:87);return 0;}mem.write_bytes(c.arg(1),q.data.data(),8);return 1; });
    reg.add("kernel32.dll", "SystemTimeToTzSpecificLocalTime", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t {
        if(!c.arg(1)||!c.arg(2)){set_last_error(87);return 0;}Host::FileCall q{Host::FileCall::Kind::TimeLocal};q.operation=Host::FileCall::Operation::SystemToTzLocal;q.data=mem.read_bytes(c.arg(1),16);q.args[0]=c.arg(0)!=0;
        if(c.arg(0)){auto tz=mem.read_bytes(c.arg(0),172);q.data.insert(q.data.end(),tz.begin(),tz.end());}
        if(!call_file(q)){set_last_error(q.error?q.error:87);return 0;}mem.write_bytes(c.arg(2),q.data.data(),16);return 1; });
    reg.add("kernel32.dll", "WriteFile", Conv::Stdcall, 5, [this,native_file,overlapped_ok,finish_overlapped](Cpu& c) -> uint32_t {
        uint32_t handle = c.arg(0), buf = c.arg(1), n = c.arg(2), written = c.arg(3), ov = c.arg(4);
        if (handle != Host::H_STDOUT && handle != Host::H_STDERR) {
            // Disk handle: written through the host in 16 MiB chunks, like ReadFile. A 0-byte write still
            // reaches the host so it enforces handle writability.
            if (uint64_t(buf) + n > (1ull << 32) || (n && !mem.range_accessible(buf, n, PROT_R)) || (written && !mem.range_accessible(written, 4, PROT_W)) || (ov && !overlapped_ok(ov))) { set_last_error(87); return 0; }
            if (ov) {
                // Synchronous OVERLAPPED: the write starts at the 64-bit Offset. A 0-byte write is refused on a read-only handle.
                const auto it = file_handles.find(handle);
                if (it == file_handles.end()) { set_last_error(6); return 0; }
                if (!writable_file_handles.count(handle)) { set_last_error(5); return 0; }  // ERROR_ACCESS_DENIED
                const uint64_t pos = uint64_t(mem.r32(ov + 8)) | (uint64_t(mem.r32(ov + 12)) << 32);
                uint32_t done = 0;
                while (done < n) {
                    const uint32_t want = std::min(n - done, 1u << 24);
                    const auto bytes = mem.read_bytes(buf + done, want);
                    uint32_t error = 0;
                    if (!file_write_at(it->second, pos + done, bytes.data(), want, error)) {
                        if (written) mem.w32(written, done);
                        finish_overlapped(ov, 0xC0000001u, done);
                        set_last_error(error ? error : 120); return 0;
                    }
                    done += want;
                }
                if (written) mem.w32(written, done);
                finish_overlapped(ov, 0u, done);
                set_last_error(0); return 1;
            }
            uint32_t done = 0;
            do {
                const uint32_t want = std::min(n - done, 1u << 24);
                Host::FileCall q{Host::FileCall::Kind::Write}; if (!native_file(handle, q)) return 0;
                if (want) q.data = mem.read_bytes(buf + done, want);
                const bool ok = call_file(q);
                const uint32_t got = ok ? std::min(q.args[0], want) : 0u;
                done += got;
                if (!ok) { if (written) mem.w32(written, done); set_last_error(q.error ? q.error : 120); return 0; }
                if (got < want) break;
            } while (done < n);
            if (written) mem.w32(written, done);
            set_last_error(0); return 1;
        }
        if (n > (1u << 24)) { set_last_error(87); return 0; }
        auto bytes = mem.read_bytes(buf, n);
        emit(handle == Host::H_STDOUT ? 1 : 2, std::string(bytes.begin(), bytes.end()));
        if (written) mem.w32(written, n);
        return 1; });
    reg.add("kernel32.dll", "GetFileType", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        uint32_t h = c.arg(0);
        if (h == Host::H_STDIN || h == Host::H_STDOUT || h == Host::H_STDERR) return 2u;  // FILE_TYPE_CHAR
        if (file_handles.count(h)) return 1u;  // FILE_TYPE_DISK
        set_last_error(6);  // ERROR_INVALID_HANDLE
        return 0u;  // FILE_TYPE_UNKNOWN
    });
    reg.add("kernel32.dll", "SetConsoleCtrlHandler", Conv::Stdcall, 2, [](Cpu&) -> uint32_t { return 1; });
    reg.add("kernel32.dll", "FlushFileBuffers", Conv::Stdcall, 1, [](Cpu&) -> uint32_t { return 1; });
    reg.add("kernel32.dll", "CloseHandle", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        auto it=file_handles.find(c.arg(0));if(it!=file_handles.end()){Host::FileCall q{Host::FileCall::Kind::Close};q.handle=it->second;if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}file_handles.erase(it);writable_file_handles.erase(c.arg(0));return 1;}
        if(iocp_ports.erase(c.arg(0))){wake_parked_waiters();set_last_error(0);return 1;}
        if(process_snapshots.erase(c.arg(0)))return 1;
        auto find=find_handles.find(c.arg(0));if(find!=find_handles.end()){Host::FileCall q{Host::FileCall::Kind::FindClose};q.handle=find->second;if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}find_handles.erase(find);return 1;}
        if(process_handles.erase(c.arg(0)))return 1;
        if(close_mapping(c.arg(0)))return 1;
        close_sync(c.arg(0));return 1; });
    // Legacy OpenFile/LZOpenFileA resolve relative paths against cwd for OFSTRUCT/OF_REOPEN and decode once via CP_ACP so guard and host see the exact same wide path.
    auto open_legacy=[this,guard_file,decode_ansi](const char* op,uint32_t namep,uint32_t ofp,uint32_t style)->uint32_t{
        const bool reopen=(style&0x8000u)!=0;
        if(!ofp||(!reopen&&!namep)){set_last_error(87);return 0xffffffffu;}
        const uint32_t rw=style&3u;
        const uint32_t share_bits=style&0x70u;
        if(rw==3u||(share_bits>0x40u)){set_last_error(87);mem.w(ofp+2,87,2);return 0xffffffffu;}
        // Reject unsupported interactive/verify modes rather than silently opening.
        if(style&(0x0400u|0x0800u|0x2000u)){set_last_error(50);mem.w(ofp+2,50,2);return 0xffffffffu;}
        std::string path;
        if(reopen){
            const auto raw=mem.read_bytes(ofp+8,128);
            const auto nul=std::find(raw.begin(),raw.end(),uint8_t(0));
            if(nul==raw.end()||nul==raw.begin()){set_last_error(87);mem.w(ofp+2,87,2);return 0xffffffffu;}
            path.assign(raw.begin(),nul);
        }else{
            path=str(namep);
            if(path.empty()){set_last_error(87);mem.w(ofp+2,87,2);return 0xffffffffu;}
            auto is_sep=[](char ch){return ch=='\\'||ch=='/';};
            const bool has_drive=path.size()>=2&&((path[0]>='A'&&path[0]<='Z')||(path[0]>='a'&&path[0]<='z'))&&path[1]==':';
            const bool drive_abs=has_drive&&path.size()>=3&&is_sep(path[2]);
            const bool unc=path.size()>=2&&is_sep(path[0])&&is_sep(path[1]);
            if(!drive_abs&&!unc){
                Host::FileCall cwd{Host::FileCall::Kind::GetCurrentDirectoryA};cwd.args[0]=260;
                if(!call_file(cwd)||cwd.value==0){
                    const uint32_t error=cwd.error?cwd.error:120;
                    set_last_error(error);mem.w(ofp+2,error,2);return 0xffffffffu;
                }
                if(cwd.value>=260){set_last_error(206);mem.w(ofp+2,206,2);return 0xffffffffu;}
                const size_t n=std::min<size_t>(cwd.data.size(),cwd.value);
                std::string base(reinterpret_cast<const char*>(cwd.data.data()),n);
                while(!base.empty()&&base.back()=='\0')base.pop_back();
                if(base.empty()){set_last_error(120);mem.w(ofp+2,120,2);return 0xffffffffu;}
                const bool base_has_drive=base.size()>=2&&((base[0]>='A'&&base[0]<='Z')||(base[0]>='a'&&base[0]<='z'))&&base[1]==':';
                if(has_drive){  // Drive-relative (e.g. C:foo)
                    auto lower=[](char ch){return ch>='A'&&ch<='Z'?char(ch-'A'+'a'):ch;};
                    if(!base_has_drive||lower(base[0])!=lower(path[0])){
                        set_last_error(50);mem.w(ofp+2,50,2);return 0xffffffffu;
                    }
                    const std::string tail=path.substr(2);
                    path=base+(is_sep(base.back())?"":"\\")+tail;
                }else if(is_sep(path[0])){  // Root-relative (e.g. \foo)
                    if(!base_has_drive){set_last_error(50);mem.w(ofp+2,50,2);return 0xffffffffu;}
                    path=base.substr(0,2)+path;
                }else{
                    path=base+(is_sep(base.back())?"":"\\")+path;
                }
            }
        }
        if(path.size()>=128){set_last_error(206);mem.w(ofp+2,206,2);return 0xffffffffu;}  // ERROR_FILENAME_EXCED_RANGE
        // OFSTRUCT: cBytes, fFixedDisk, nErrCode, Reserved1, Reserved2, szPathName[128]
        mem.w8(ofp,136);mem.w8(ofp+1,1);mem.w(ofp+2,0,2);mem.w32(ofp+4,0);
        mem.write_bytes(ofp+8,path.data(),uint32_t(path.size()));
        mem.w8(ofp+8+uint32_t(path.size()),0);
        if(style&0x0100u){set_last_error(0);return 0;}  // OF_PARSE: fill OFSTRUCT only
        const std::u16string wide_path=decode_ansi(path);
        if(style&0x0200u){  // OF_DELETE
            if(!guard_file(op,wide_path)){mem.w(ofp+2,5,2);return 0xffffffffu;}
            Host::FileCall q{Host::FileCall::Kind::AttributesA};q.operation=Host::FileCall::Operation::DeleteW;q.path_w=wide_path;
            if(!call_file(q)){const uint32_t error=q.error?q.error:120;set_last_error(error);mem.w(ofp+2,error,2);return 0xffffffffu;}
            set_last_error(0);return 0;
        }
        const bool create=(style&0x1000u)!=0,exist=(style&0x4000u)!=0;
        const bool writes=(rw!=0)||create;
        const uint32_t access=create?0xC0000000u:(rw==0?0x80000000u:rw==1?0x40000000u:0xC0000000u);
        const uint32_t share=share_bits==0x10u?0u:share_bits==0x20u?1u:share_bits==0x30u?2u:3u;
        if(writes&&!guard_file(op,wide_path)){mem.w(ofp+2,5,2);return 0xffffffffu;}
        Host::FileCall q{Host::FileCall::Kind::CreateW};q.path_w=wide_path;
        q.args[0]=access;q.args[1]=share;q.args[2]=create?2u:3u;q.args[3]=0x80;
        if(!call_file(q)||q.value==UINT64_MAX){const uint32_t error=q.error?q.error:120;set_last_error(error);mem.w(ofp+2,error,2);return 0xffffffffu;}
        if(exist){  // OF_EXIST: probe without leaking an open handle; return TRUE (1)
            Host::FileCall cl{Host::FileCall::Kind::Close};cl.handle=q.value;call_file(cl);
            set_last_error(0);return 1;
        }
        set_last_error(0);return add_file_handle(q.value,writes); };
    reg.add("kernel32.dll", "OpenFile", Conv::Stdcall, 3, [open_legacy](Cpu& c) -> uint32_t { return open_legacy("OpenFile",c.arg(0),c.arg(1),c.arg(2)); });
    reg.add("kernel32.dll", "LZOpenFileA", Conv::Stdcall, 3, [open_legacy](Cpu& c) -> uint32_t { return open_legacy("LZOpenFileA",c.arg(0),c.arg(1),c.arg(2)); });
    // _lclose and LZClose close a guest file handle through the CloseHandle host call.
    auto lclose=[this](uint32_t h)->uint32_t{
        auto it=file_handles.find(h);
        if(it==file_handles.end()){set_last_error(6);return 0xffffffffu;}  // HFILE_ERROR
        Host::FileCall q{Host::FileCall::Kind::Close};q.handle=it->second;
        if(!call_file(q)){set_last_error(q.error?q.error:120);return 0xffffffffu;}
        file_handles.erase(it);writable_file_handles.erase(h);return 0; };
    reg.add("kernel32.dll", "_lclose", Conv::Stdcall, 1, [lclose](Cpu& c) -> uint32_t { return lclose(c.arg(0)); });
    reg.add("kernel32.dll", "LZClose", Conv::Stdcall, 1, [lclose](Cpu& c) -> uint32_t { lclose(c.arg(0)); return 0; });
    // Uncompressed LZCopy: streams chunks until EOF, refuses LZSS-compressed streams with LZERROR_UNKNOWNALG (-8), and returns distinct LZERROR_* codes.
    reg.add("kernel32.dll", "LZCopy", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        auto src=file_handles.find(c.arg(0));
        if(src==file_handles.end()){set_last_error(6);return 0xffffffffu;}  // LZERROR_BADINHANDLE (-1)
        auto dst=file_handles.find(c.arg(1));
        if(dst==file_handles.end()){set_last_error(6);return 0xfffffffeu;}  // LZERROR_BADOUTHANDLE (-2)
        static const uint8_t szdd[8]={'S','Z','D','D',0x88,0xF0,0x27,0x33};
        static const uint8_t kwaj[8]={'K','W','A','J',0x88,0xF0,0x27,0xD1};
        bool checked=false; std::vector<uint8_t> head; uint64_t total=0;
        auto flush=[&](const std::vector<uint8_t>& buf)->bool{
            if(buf.empty())return true;
            if(total+buf.size()>0x7fffffffu){set_last_error(112);return false;}
            Host::FileCall w{Host::FileCall::Kind::Write};w.handle=dst->second;w.data=buf;
            if(!call_file(w)||w.args[0]!=buf.size()){set_last_error(w.error?w.error:120);return false;}
            total+=buf.size();return true;};
        for(;;){
            Host::FileCall r{Host::FileCall::Kind::Read};r.handle=src->second;r.args[0]=65536u;
            if(!call_file(r)){set_last_error(r.error?r.error:120);return 0xfffffffdu;}  // LZERROR_READ (-3)
            if(r.data.empty())break;
            if(!checked){
                head.insert(head.end(),r.data.begin(),r.data.end());
                if(head.size()<8)continue;
                checked=true;
                if(std::memcmp(head.data(),szdd,8)==0||std::memcmp(head.data(),kwaj,8)==0){
                    set_last_error(50);return 0xfffffff8u;  // LZERROR_UNKNOWNALG (-8)
                }
                if(!flush(head))return 0xfffffffcu;  // LZERROR_WRITE (-4)
                head.clear();
                continue;
            }
            if(!flush(r.data))return 0xfffffffcu;  // LZERROR_WRITE (-4)
        }
        if(!checked&&!head.empty()){
            if(!flush(head))return 0xfffffffcu;  // LZERROR_WRITE (-4)
        }
        set_last_error(0);return uint32_t(total); });
    reg.add("kernel32.dll", "SetHandleCount", Conv::Stdcall, 1, [](Cpu& c) -> uint32_t { return c.arg(0); });

    // d3dx9_36 math: D3DX uses row-major matrices and row-vector transforms.
    auto fp = [](uint32_t v) { float f; std::memcpy(&f, &v, 4); return f; };
    auto fb = [](float f) { uint32_t v; std::memcpy(&v, &f, 4); return v; };
    auto rd = [this, fp](uint32_t p, unsigned n) { std::vector<float> v(n); for (unsigned i = 0; i < n; ++i) v[i] = fp(mem.r32(p + 4 * i)); return v; };
    auto wr = [this, fb](uint32_t p, const float* v, unsigned n) { for (unsigned i = 0; i < n; ++i) mem.w32(p + 4 * i, fb(v[i])); };
    auto matmul = [](const float* a, const float* b, float* o) { for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) { o[i*4+j] = 0; for (int k = 0; k < 4; ++k) o[i*4+j] += a[i*4+k] * b[k*4+j]; } };
    auto mat = [this, fp, fb, rd, wr, matmul](const char* name, unsigned argc, auto build) {
        reg.add("d3dx9_36.dll", name, Conv::Stdcall, argc, [this, fp, fb, rd, wr, matmul, build](Cpu& c) -> uint32_t {
            uint32_t out = c.arg(0); float m[16]; build(c, m, rd, fp, matmul); wr(out, m, 16); return out;
        });
    };
    auto ident = [](float* m) { std::fill(m, m + 16, 0.0f); m[0] = m[5] = m[10] = m[15] = 1; };
    mat("D3DXMatrixLookAtLH", 4, [ident](Cpu& c, float* m, auto rd, auto fp, auto) { auto e=rd(c.arg(1),3), a=rd(c.arg(2),3), u=rd(c.arg(3),3); float z[3],x[3],y[3]; auto norm=[](float* v){float n=std::sqrt(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]);for(int i=0;i<3;++i)v[i]/=n;}; for(int i=0;i<3;++i)z[i]=a[i]-e[i]; norm(z); x[0]=u[1]*z[2]-u[2]*z[1];x[1]=u[2]*z[0]-u[0]*z[2];x[2]=u[0]*z[1]-u[1]*z[0];norm(x); y[0]=z[1]*x[2]-z[2]*x[1];y[1]=z[2]*x[0]-z[0]*x[2];y[2]=z[0]*x[1]-z[1]*x[0]; ident(m); for(int i=0;i<3;++i){m[4*i]=x[i];m[4*i+1]=y[i];m[4*i+2]=z[i];} m[12]=-(x[0]*e[0]+x[1]*e[1]+x[2]*e[2]);m[13]=-(y[0]*e[0]+y[1]*e[1]+y[2]*e[2]);m[14]=-(z[0]*e[0]+z[1]*e[1]+z[2]*e[2]); (void)fp; });
    mat("D3DXMatrixMultiply", 3, [](Cpu& c,float* o,auto rd,auto,auto mul){auto a=rd(c.arg(1),16),b=rd(c.arg(2),16);mul(a.data(),b.data(),o);});
    mat("D3DXMatrixPerspectiveFovLH", 5, [ident](Cpu& c,float* m,auto,auto fp,auto){float y=1/std::tan(fp(c.arg(1))/2),a=fp(c.arg(2)),n=fp(c.arg(3)),f=fp(c.arg(4));std::fill(m,m+16,0.0f);m[0]=y/a;m[5]=y;m[10]=f/(f-n);m[11]=1;m[14]=-n*f/(f-n);(void)ident;});
    auto rotation = [mat](const char* name, unsigned argc, int axis) { mat(name, argc, [axis](Cpu& c,float* m,auto,auto fp,auto){float a=fp(c.arg(1)),s=std::sin(a),v=std::cos(a);std::fill(m,m+16,0.0f);m[15]=1;if(axis==0){m[0]=1;m[5]=m[10]=v;m[6]=s;m[9]=-s;}else if(axis==1){m[5]=1;m[0]=m[10]=v;m[2]=-s;m[8]=s;}else{m[10]=1;m[0]=m[5]=v;m[1]=s;m[4]=-s;}}); };
    rotation("D3DXMatrixRotationX",2,0); rotation("D3DXMatrixRotationY",2,1); rotation("D3DXMatrixRotationZ",2,2);
    mat("D3DXMatrixRotationYawPitchRoll", 4, [](Cpu& c,float* m,auto,auto fp,auto){float y=fp(c.arg(1)),p=fp(c.arg(2)),r=fp(c.arg(3)),sy=sin(y),cy=cos(y),sp=sin(p),cp=cos(p),sr=sin(r),cr=cos(r);float v[16]={cy*cr+sy*sp*sr,sr*cp,-sy*cr+cy*sp*sr,0,-cy*sr+sy*sp*cr,cr*cp,sr*sy+cy*sp*cr,0,sy*cp,-sp,cy*cp,0,0,0,0,1};std::copy(v,v+16,m);});
    mat("D3DXMatrixScaling", 4, [ident](Cpu& c,float* m,auto,auto fp,auto){ident(m);m[0]=fp(c.arg(1));m[5]=fp(c.arg(2));m[10]=fp(c.arg(3));});
    mat("D3DXMatrixTranslation", 4, [ident](Cpu& c,float* m,auto,auto fp,auto){ident(m);m[12]=fp(c.arg(1));m[13]=fp(c.arg(2));m[14]=fp(c.arg(3));});
    auto vec = [this, fp, fb, rd, wr](const char* name,unsigned argc,auto fn){reg.add("d3dx9_36.dll",name,Conv::Stdcall,argc,[this,fp,fb,rd,wr,fn](Cpu& c)->uint32_t{uint32_t out=c.arg(0);fn(c,out,rd,fp,wr);return out;});};
    vec("D3DXVec3Normalize",2,[](Cpu& c,uint32_t o,auto rd,auto,auto wr){auto v=rd(c.arg(1),3);float n=std::sqrt(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]);for(float& x:v)x=n?x/n:0;wr(o,v.data(),3);});
    auto transform = [vec](const char* name,unsigned argc,bool coord,bool array){vec(name,argc,[coord,array](Cpu& c,uint32_t o,auto rd,auto fp,auto wr){uint32_t in=c.arg(array?2:1),mp=c.arg(array?4:2),count=array?c.arg(5):1,os=array?c.arg(1):12,is=array?c.arg(3):12;auto m=rd(mp,16);for(uint32_t n=0;n<count;++n){auto v=rd(in+n*is,3);float q[4]={0,0,0,0};for(int j=0;j<4;++j)q[j]=v[0]*m[j]+v[1]*m[4+j]+v[2]*m[8+j]+m[12+j];if(coord){float d=q[3];for(int j=0;j<3;++j)q[j]/=d;wr(o+n*os,q,3);}else wr(o+n*os,q,4);(void)fp;}});};
    transform("D3DXVec3Transform",3,false,false); transform("D3DXVec3TransformArray",6,false,true);
    transform("D3DXVec3TransformCoord",3,true,false); transform("D3DXVec3TransformCoordArray",6,true,true);
    // These D3DX operations need a native D3D9 resource or shader compiler. Keep
    // their exports resolvable, but report the documented failure rather than
    // claiming to have created or modified a host resource.
    auto d3dx_notimpl = [](Cpu&) -> uint32_t { return 0x80004001u; }; // E_NOTIMPL
    reg.add("d3dx9_36.dll", "D3DXCreateEffect", Conv::Stdcall, 9, d3dx_notimpl);
    reg.add("d3dx9_36.dll", "D3DXCreateFontA", Conv::Stdcall, 12, d3dx_notimpl);
    reg.add("d3dx9_36.dll", "D3DXCreateTexture", Conv::Stdcall, 8, d3dx_notimpl);
    reg.add("d3dx9_36.dll", "D3DXCreateTextureFromFileInMemoryEx", Conv::Stdcall, 15, d3dx_notimpl);
    reg.add("d3dx9_36.dll", "D3DXFillTexture", Conv::Stdcall, 3, d3dx_notimpl);
    reg.add("d3dx9_36.dll", "D3DXGetImageInfoFromFileInMemory", Conv::Stdcall, 3, d3dx_notimpl);
    reg.add("d3dx9_36.dll", "D3DXLoadSurfaceFromSurface", Conv::Stdcall, 8, d3dx_notimpl);
    reg.add("d3dx9_36.dll", "D3DXSaveSurfaceToFileA", Conv::Stdcall, 5, d3dx_notimpl);
    // PathIsDirectory preserves the file guard and derives its Boolean from the real file attributes route.
    reg.add("shlwapi.dll","PathIsDirectoryA",Conv::Stdcall,1,[this,guard_file,narrow_path](Cpu& c)->uint32_t{if(!c.arg(0)){set_last_error(87);return 0;}Host::FileCall q{Host::FileCall::Kind::AttributesA};q.path_a=str(c.arg(0));if(!guard_file("PathIsDirectoryA",narrow_path(q.path_a)))return 0;if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}return (uint32_t(q.value)&0x10u)!=0;});
    // Shlwapi contracts: filename lookup returns a pointer into the input; remove-extension is void; remove-file-spec returns nonzero only when something was removed. See https://learn.microsoft.com/en-us/windows/win32/api/shlwapi/nf-shlwapi-pathfindfilenamea, https://learn.microsoft.com/en-us/windows/win32/api/shlwapi/nf-shlwapi-pathremoveextensiona, and https://learn.microsoft.com/en-us/windows/win32/api/shlwapi/nf-shlwapi-pathremovefilespeca.
    reg.add("shlwapi.dll","PathFindFileNameA",Conv::Stdcall,1,[this](Cpu& c)->uint32_t{uint32_t p=c.arg(0);if(!p)return 0;std::string s=str(p);size_t i=s.find_last_of("\\\\/:");return p+(i==std::string::npos?0:uint32_t(i+1));});
    reg.add("shlwapi.dll","PathRemoveExtensionA",Conv::Stdcall,1,[this](Cpu& c)->uint32_t{uint32_t p=c.arg(0);if(!p)return 0;std::string s=str(p);size_t start=s.find_last_of("\\\\/:"),dot=s.find_last_of('.');if(dot!=std::string::npos&&(start==std::string::npos||dot>start))mem.w8(p+uint32_t(dot),0);return 0;});
    reg.add("shlwapi.dll","PathRemoveFileSpecA",Conv::Stdcall,1,[this](Cpu& c)->uint32_t{uint32_t p=c.arg(0);if(!p)return 0;std::string s=str(p);auto sep=[](char x){return x=='\\'||x=='/';};size_t n=s.size();bool root=n==1&&sep(s[0]);root|=n==3&&s[1]==':'&&sep(s[2]);if(n>=2&&sep(s[0])&&sep(s[1])){size_t a=s.find_first_not_of("\\\\/",2),b=a==std::string::npos?a:s.find_first_of("\\\\/",a),d=b==std::string::npos?b:s.find_first_not_of("\\\\/",b),e=d==std::string::npos?d:s.find_first_of("\\\\/",d);root|=a!=std::string::npos&&b!=std::string::npos&&d!=std::string::npos&&(e==std::string::npos||e==n-1);}if(root)return 0;if(n&&sep(s[n-1])){mem.w8(p+uint32_t(n-1),0);return 1;}size_t i=s.find_last_of("\\\\/");if(i==std::string::npos)return 0;if(i==0)mem.w8(p+1,0);else if(i==2&&s[1]==':')mem.w8(p+3,0);else mem.w8(p+uint32_t(i),0);return 1;});
    reg.add("shlwapi.dll","PathRemoveFileSpecW",Conv::Stdcall,1,[this](Cpu& c)->uint32_t{uint32_t p=c.arg(0);if(!p)return 0;std::u16string s=wstr(p);auto sep=[](char16_t x){return x==u'\\'||x==u'/';};size_t n=s.size();bool root=n==1&&sep(s[0]);root|=n==3&&s[1]==u':'&&sep(s[2]);if(n>=2&&sep(s[0])&&sep(s[1])){size_t a=s.find_first_not_of(u"\\\\/",2),b=a==std::u16string::npos?a:s.find_first_of(u"\\\\/",a),d=b==std::u16string::npos?b:s.find_first_not_of(u"\\\\/",b),e=d==std::u16string::npos?d:s.find_first_of(u"\\\\/",d);root|=a!=std::u16string::npos&&b!=std::u16string::npos&&d!=std::u16string::npos&&(e==std::u16string::npos||e==n-1);}if(root)return 0;if(n&&sep(s[n-1])){mem.w(p+uint32_t((n-1)*2),0,2);return 1;}size_t i=s.find_last_of(u"\\\\/");if(i==std::u16string::npos)return 0;if(i==0)mem.w(p+2,0,2);else if(i==2&&s[1]==u':')mem.w(p+6,0,2);else mem.w(p+uint32_t(i*2),0,2);return 1;});
    auto write_a = [this](uint32_t dst, const std::string& text) { for (size_t i=0;i<=text.size();++i) mem.w8(dst+uint32_t(i),i<text.size()?uint8_t(text[i]):0); };
    auto write_w = [this](uint32_t dst, const std::u16string& text) { for (size_t i=0;i<=text.size();++i) mem.w(dst+uint32_t(i*2),i<text.size()?uint16_t(text[i]):0,2); };
    auto path_file_exists_a = [this](Cpu& c)->uint32_t {
        Host::FileCall q{Host::FileCall::Kind::AttributesA}; q.path_a=str(c.arg(0));  // same guest file mapping as GetFileAttributesA
        return !q.path_a.empty()&&call_file(q);
    };
    auto path_file_exists_w = [this](Cpu& c)->uint32_t {
        // shortcut: non-ASCII paths are refused as GetFileAttributesW's narrow route does; upgrade when file_call takes wide paths
        std::string narrow; for(char16_t ch:wstr(c.arg(0))){if(ch>0x7f)return 0;narrow.push_back(char(ch));}
        Host::FileCall q{Host::FileCall::Kind::AttributesA}; q.path_a=narrow;
        return !narrow.empty()&&call_file(q);
    };
    reg.add("shlwapi.dll","PathFileExistsA",Conv::Stdcall,1,path_file_exists_a);
    reg.add("shlwapi.dll","PathFileExistsW",Conv::Stdcall,1,path_file_exists_w);
    for(bool wide : {false,true}) {
        const std::string suffix=wide?"W":"A";
        reg.add("shlwapi.dll","PathCombine"+suffix,Conv::Stdcall,3,[this,wide,write_a,write_w](Cpu& c)->uint32_t {
            uint32_t dst=c.arg(0);if(!dst)return 0;
            if(wide) {
                std::u16string base=wstr(c.arg(1)),leaf=wstr(c.arg(2)),joined;
                const bool absolute=(!leaf.empty()&&(leaf[0]==u'\\'||leaf[0]==u'/'))||(leaf.size()>1&&leaf[1]==u':');
                if(absolute)joined=leaf;else {joined=base;if(!joined.empty()&&!leaf.empty()&&joined.back()!=u'\\'&&joined.back()!=u'/')joined.push_back(u'\\');joined+=leaf;}
                write_w(dst,joined);
            } else {
                std::string base=str(c.arg(1)),leaf=str(c.arg(2)),joined;
                const bool absolute=(!leaf.empty()&&(leaf[0]=='\\'||leaf[0]=='/'))||(leaf.size()>1&&leaf[1]==':');
                if(absolute)joined=leaf;else {joined=base;if(!joined.empty()&&!leaf.empty()&&joined.back()!='\\'&&joined.back()!='/')joined.push_back('\\');joined+=leaf;}
                write_a(dst,joined);
            }
            return dst;
        });
        // PathAppend skips the leading backslashes of a non-UNC suffix, combines as PathCombine does, fails (emptying the path)
        // at MAX_PATH, then canonicalizes: "." segments drop and ".." removes the segment before it, never the root.
        reg.add("shlwapi.dll","PathAppend"+suffix,Conv::Stdcall,2,[this,wide,write_a,write_w](Cpu& c)->uint32_t {
            uint32_t dst=c.arg(0);if(!dst||!c.arg(1))return 0;
            std::u16string base,leaf;if(wide){base=wstr(dst);leaf=wstr(c.arg(1));}else{for(unsigned char ch:str(dst))base.push_back(ch);for(unsigned char ch:str(c.arg(1)))leaf.push_back(ch);}
            if(!(leaf.size()>1&&leaf[0]==u'\\'&&leaf[1]==u'\\'))leaf.erase(0,std::min(leaf.size(),leaf.find_first_not_of(u'\\')));
            const bool absolute=(!leaf.empty()&&leaf[0]==u'\\')||(leaf.size()>1&&leaf[1]==u':');
            if(absolute)base=leaf;else{if(!base.empty()&&!leaf.empty()&&base.back()!=u'\\')base.push_back(u'\\');base+=leaf;}
            const size_t npos=std::u16string::npos;size_t root=0;
            if(base.size()>1&&base[1]==u':')root=base.size()>2&&base[2]==u'\\'?3:2;
            else if(base.size()>1&&base[0]==u'\\'&&base[1]==u'\\'){size_t share=base.find(u'\\',2);share=share==npos?npos:base.find(u'\\',share+1);root=share==npos?base.size():share+1;}
            else if(!base.empty()&&base[0]==u'\\')root=1;
            std::vector<std::u16string> parts;
            for(size_t i=root;i<base.size();){size_t end=std::min(base.find(u'\\',i),base.size());std::u16string part=base.substr(i,end-i);if(part==u".."){if(!parts.empty())parts.pop_back();}else if(!part.empty()&&part!=u".")parts.push_back(part);i=end+1;}
            std::u16string out=base.substr(0,root);for(size_t i=0;i<parts.size();++i){if(i)out.push_back(u'\\');out+=parts[i];}
            if(base.size()>root&&base.back()==u'\\'&&!parts.empty())out.push_back(u'\\');
            if(out.size()>=260){if(wide)mem.w(dst,0,2);else mem.w8(dst,0);return 0;}
            if(wide)write_w(dst,out);else write_a(dst,std::string(out.begin(),out.end()));
            return 1;
        });
        reg.add("shlwapi.dll","PathFindFileName"+suffix,Conv::Stdcall,1,[this,wide](Cpu& c)->uint32_t {
            uint32_t p=c.arg(0);if(!p)return 0;
            if(wide){auto s=wstr(p);size_t i=s.find_last_of(u"\\\\/:");return p+uint32_t((i==std::u16string::npos?0:i+1)*2);}
            auto s=str(p);size_t i=s.find_last_of("\\\\/:");return p+uint32_t(i==std::string::npos?0:i+1);
        });
        // Wine 10.0 contract: the component after the first backslash, passing one more backslash after it. NULL for NULL or empty input.
        reg.add("shlwapi.dll","PathFindNextComponent"+suffix,Conv::Stdcall,1,[this,wide](Cpu& c)->uint32_t {
            uint32_t p=c.arg(0);if(!p)return 0;
            if(wide){auto s=wstr(p);if(s.empty())return 0;size_t i=s.find(u'\\');if(i==std::u16string::npos)return p+uint32_t(s.size()*2);size_t next=i+1;if(s[i+1]==u'\\')++next;return p+uint32_t(next*2);}
            auto s=str(p);if(s.empty())return 0;size_t i=s.find('\\');if(i==std::string::npos)return p+uint32_t(s.size());size_t next=i+1;if(s[i+1]=='\\')++next;return p+uint32_t(next);
        });
        reg.add("shlwapi.dll","PathFindExtension"+suffix,Conv::Stdcall,1,[this,wide](Cpu& c)->uint32_t {
            uint32_t p=c.arg(0);if(!p)return 0;
            if(wide){auto s=wstr(p);size_t slash=s.find_last_of(u"\\\\/"),dot=s.find_last_of(u'.');return p+uint32_t((dot!=std::u16string::npos&&(slash==std::u16string::npos||dot>slash)?dot:s.size())*2);}
            auto s=str(p);size_t slash=s.find_last_of("\\\\/"),dot=s.find_last_of('.');return p+uint32_t(dot!=std::string::npos&&(slash==std::string::npos||dot>slash)?dot:s.size());
        });
        reg.add("shlwapi.dll","PathIsRelative"+suffix,Conv::Stdcall,1,[this,wide](Cpu& c)->uint32_t {
            if(wide){auto s=wstr(c.arg(0));return s.empty()||((s[0]!=u'\\'&&s[0]!=u'/')&&!(s.size()>1&&s[1]==u':'));}
            auto s=str(c.arg(0));return s.empty()||((s[0]!='\\'&&s[0]!='/')&&!(s.size()>1&&s[1]==':'));
        });
        reg.add("shlwapi.dll","StrCmpI"+suffix,Conv::Stdcall,2,[this,wide](Cpu& c)->uint32_t {
            if(wide){auto a=wstr(c.arg(0)),b=wstr(c.arg(1));for(auto& ch:a)if(ch>=u'A'&&ch<=u'Z')ch+=u'a'-u'A';for(auto& ch:b)if(ch>=u'A'&&ch<=u'Z')ch+=u'a'-u'A';return a<b?uint32_t(-1):a>b?1u:0u;}
            auto a=str(c.arg(0)),b=str(c.arg(1));for(char& ch:a)if(ch>='A'&&ch<='Z')ch=char(ch+'a'-'A');for(char& ch:b)if(ch>='A'&&ch<='Z')ch=char(ch+'a'-'A');return a<b?uint32_t(-1):a>b?1u:0u;
        });
        reg.add("shlwapi.dll","StrStrI"+suffix,Conv::Stdcall,2,[this,wide](Cpu& c)->uint32_t {
            uint32_t p=c.arg(0),q=c.arg(1);if(!p||!q)return 0;
            if(wide){auto hay=wstr(p),needle=wstr(q);auto lower=[](char16_t x){return x>=u'A'&&x<=u'Z'?char16_t(x+u'a'-u'A'):x;};for(size_t i=0;i+needle.size()<=hay.size();++i){size_t j=0;for(;j<needle.size()&&lower(hay[i+j])==lower(needle[j]);++j){}if(j==needle.size())return p+uint32_t(i*2);}return 0;}
            auto hay=str(p),needle=str(q);auto lower=[](unsigned char x){return x>='A'&&x<='Z'?static_cast<unsigned char>(x+'a'-'A'):x;};for(size_t i=0;i+needle.size()<=hay.size();++i){size_t j=0;for(;j<needle.size()&&lower(uint8_t(hay[i+j]))==lower(uint8_t(needle[j]));++j){}if(j==needle.size())return p+uint32_t(i);}return 0;
        });
    }

    // msvcrt: CRT startup, heap, strings, stdio
    reg.add("msvcrt.dll", "_lock", Conv::Cdecl, 1, [](Cpu&) -> uint32_t { return 0; });
    reg.add("msvcrt.dll", "_unlock", Conv::Cdecl, 1, [](Cpu&) -> uint32_t { return 0; });
    reg.add("msvcrt.dll", "wcslen", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t {
        uint32_t n = 0; while (mem.r(c.arg(0) + n * 2, 2)) ++n; return n; });
    reg.add("msvcrt.dll", "strerror", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t {
        static const char* msgs[] = {"No error", "Operation not permitted", "No such file or directory", "No such process"};
        uint32_t e = c.arg(0); return put_str(e < 4 ? msgs[e] : "Unknown error"); });
    reg.add("msvcrt.dll", "localeconv", Conv::Cdecl, 0, [this](Cpu&) -> uint32_t {
        // struct lconv: 10 char* fields then 8 chars; all but the decimal point are "".
        uint32_t p = heap.alloc(48); std::vector<uint8_t> z(48, 0); mem.write_bytes(p, z.data(), 48);
        uint32_t empty = put_str(""), dot = put_str(".");
        for (int i = 0; i < 10; ++i) mem.w32(p + uint32_t(i * 4), i == 0 ? dot : empty);
        return p; });
    // setlocale(category, locale): the only locale this surface implements is
    // "C"/"" (the process default), so a query or a request for it answers
    // "C" and anything else answers NULL, as msvcrt does for an unavailable
    // locale. mingw's CRT calls it from its startup path.
    reg.add("msvcrt.dll", "setlocale", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t {
        uint32_t name = c.arg(1);
        if (name) {
            std::string want = str(name);
            if (!want.empty() && want != "C" && want != "POSIX") return 0;
        }
        return put_str("C"); });
    // Stage 3: guest DLL loading. `table` is captured so a LoadLibrary from
    // guest code can add thunks for the new module's imports.
    reg.add("kernel32.dll", "ResolveDelayLoadedAPI", Conv::Stdcall, 6, [this](Cpu& c) -> uint32_t {
        return resolve_delay_loaded(c);
    });
    reg.add("kernel32.dll", "GetProcAddress", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        uint32_t module = c.arg(0), name = c.arg(1);
        if (!module || !name) { set_last_error(126); return 0; }
        return get_proc_address(module, name, c.thunks); });
    reg.add("kernel32.dll", "LoadLibraryA", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        return load_guest_dll(&c, str(c.arg(0)), c.thunks); });
    reg.add("kernel32.dll", "LoadLibraryW", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        // UTF-16 in, UTF-8 out: the module names this surface serves are ASCII.
        uint32_t p = c.arg(0); std::string n;
        for (uint32_t i = 0;; ++i) { uint16_t w = uint16_t(mem.r(p + i * 2, 2)); if (!w) break; n.push_back(char(w & 0xff)); }
        return load_guest_dll(&c, n, c.thunks); });
    reg.add("kernel32.dll", "LoadLibraryExA", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t {
        return load_guest_library_ex(c, str(c.arg(0)), c.arg(2)); });
    reg.add("kernel32.dll", "LoadLibraryExW", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t {
        uint32_t p = c.arg(0); std::string n;
        for (uint32_t i = 0;; ++i) { uint16_t w = uint16_t(mem.r(p + i * 2, 2)); if (!w) break; n.push_back(char(w & 0xff)); }
        return load_guest_library_ex(c, n, c.arg(2)); });
    reg.add("kernel32.dll", "GetModuleHandleW", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        if (!c.arg(0)) return image_base;
        std::string n;
        for (uint32_t i = 0;; ++i) { uint16_t w = uint16_t(mem.r(c.arg(0) + i * 2, 2)); if (!w) break; n.push_back(char(w & 0xff)); }
        return module_by_name(n, c.thunks); });
    reg.add("msvcrt.dll", "__set_app_type", Conv::Cdecl, 1, [](Cpu&) -> uint32_t { return 0; });
    reg.add("msvcrt.dll", "__setusermatherr", Conv::Cdecl, 1, [](Cpu&) -> uint32_t { return 0; });
    reg.add("msvcrt.dll", "_amsg_exit", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t { do_exit(c, c.arg(0)); return 0; });
    reg.add("msvcrt.dll", "__p___initenv", Conv::Cdecl, 0, [this](Cpu&) -> uint32_t { return initenv; });
    reg.add("msvcrt.dll", "__p__commode", Conv::Cdecl, 0, [this](Cpu&) -> uint32_t { return commode; });
    reg.add("msvcrt.dll", "__p__fmode", Conv::Cdecl, 0, [this](Cpu&) -> uint32_t { return fmode; });
    reg.add("msvcrt.dll", "__p___mb_cur_max", Conv::Cdecl, 0, [this](Cpu&) -> uint32_t { return mb_cur_max; });
    reg.add("msvcrt.dll", "_errno", Conv::Cdecl, 0, [this](Cpu&) -> uint32_t { return errno_ptr; });
    reg.add("msvcrt.dll", "__p__iob", Conv::Cdecl, 0, [this](Cpu&) -> uint32_t { return iob_addr; });
    // CRT startup: __getmainargs fills _argc/_argv/_environ and the startupinfo
    // pointer. argv[0] is the exe path, as on Windows.
    reg.add("msvcrt.dll", "__getmainargs", Conv::Cdecl, 5, [this](Cpu& c) -> uint32_t {
        uint32_t argc_p = c.arg(0), argv_p = c.arg(1), env_p = c.arg(2), si_p = c.arg(4);
        if (!argc_p || !argv_p) return 0xFFFFFFFFu;
        uint32_t name = put_str(exe_path);
        uint32_t argv = heap.alloc(8); mem.w32(argv, name); mem.w32(argv + 4, 0);
        mem.w32(argc_p, 1); mem.w32(argv_p, argv); if (env_p) mem.w32(env_p, env_ptr);
        if (si_p) mem.w32(si_p, startupinfo);
        return 0; });
    reg.add("msvcrt.dll", "__wgetmainargs", Conv::Cdecl, 5, [this](Cpu& c) -> uint32_t {
        uint32_t argc_p = c.arg(0), argv_p = c.arg(1), env_p = c.arg(2), si_p = c.arg(4);
        if (!argc_p || !argv_p) return 0xFFFFFFFFu;
        uint32_t name = put_wstr(std::u16string(exe_path.begin(), exe_path.end()));
        uint32_t argv = heap.alloc(8); mem.w32(argv, name); mem.w32(argv + 4, 0);
        mem.w32(argc_p, 1); mem.w32(argv_p, argv); if (env_p) mem.w32(env_p, env_ptr);
        if (si_p) mem.w32(si_p, startupinfo);
        return 0; });
    reg.add("msvcrt.dll", "_get_osfhandle", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t {
        uint32_t fd = c.arg(0);
        return fd == 0 ? Host::H_STDIN : fd == 1 ? Host::H_STDOUT : fd == 2 ? Host::H_STDERR : 0xFFFFFFFFu; });
    reg.add("msvcrt.dll", "_set_fmode", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t { mem.w32(fmode, c.arg(0)); return 0; });
    reg.add("msvcrt.dll", "_initterm", Conv::Cdecl, 2, [](Cpu& c) -> uint32_t {
        uint32_t p = c.arg(0), end = c.arg(1);
        for (; p < end; p += 4) { uint32_t fn = c.mem.r32(p); if (fn) c.call(fn, {}); }
        return 0; });
    reg.add("msvcrt.dll", "_initterm_e", Conv::Cdecl, 2, [](Cpu& c) -> uint32_t {
        uint32_t p = c.arg(0), end = c.arg(1);
        for (; p < end; p += 4) { uint32_t fn = c.mem.r32(p); if (fn) { uint32_t r = c.call(fn, {}); if (r) return r; } }
        return 0; });
    reg.add("msvcrt.dll", "atexit", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t { atexit_fns.push_back(c.arg(0)); return 0; });
    reg.add("msvcrt.dll", "_onexit", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t { atexit_fns.push_back(c.arg(0)); return c.arg(0); });
    reg.add("msvcrt.dll", "_cexit", Conv::Cdecl, 0, [this](Cpu& c) -> uint32_t { run_atexit(c); return 0; });
    reg.add("msvcrt.dll", "exit", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t { do_exit(c, c.arg(0)); return 0; });
    reg.add("msvcrt.dll", "_exit", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t { c.exited = true; c.exit_code = c.arg(0); return 0; });
    reg.add("msvcrt.dll", "abort", Conv::Cdecl, 0, [this](Cpu& c) -> uint32_t { c.exited = true; c.exit_code = 3; return 0; });
    reg.add("msvcrt.dll", "signal", Conv::Cdecl, 2, [](Cpu&) -> uint32_t { return 0; });
    reg.add("msvcrt.dll", "setvbuf", Conv::Cdecl, 4, [](Cpu&) -> uint32_t { return 0; });
    reg.add("msvcrt.dll", "fflush", Conv::Cdecl, 1, [](Cpu&) -> uint32_t { return 0; });
    // heap
    reg.add("msvcrt.dll", "malloc", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t { return heap.alloc(c.arg(0)); });
    reg.add("msvcrt.dll", "calloc", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t {
        uint32_t n = c.arg(0), sz = c.arg(1); uint64_t total = uint64_t(n) * sz;
        if (total > 0x10000000ull) return 0;
        uint32_t p = heap.alloc(uint32_t(total));
        if (total) { auto z = std::vector<uint8_t>(size_t(total), 0); mem.write_bytes(p, z.data(), uint32_t(total)); }
        return p; });
    reg.add("msvcrt.dll", "free", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t { heap.release(c.arg(0)); return 0; });
    reg.add("msvcrt.dll", "realloc", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t { return heap.try_realloc(c.arg(0), c.arg(1)); });
    reg.add("msvcrt.dll", "_malloc", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t { return heap.alloc(c.arg(0)); });
    reg.add("msvcrt.dll", "_free", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t { heap.release(c.arg(0)); return 0; });
    // rotate intrinsics the MSVC CRT exports (games call them via _lrotl)
    reg.add("msvcrt.dll", "_lrotl", Conv::Cdecl, 2, [](Cpu& c) -> uint32_t { uint32_t v = c.arg(0), n = c.arg(1) & 31; return n ? (v << n) | (v >> (32 - n)) : v; });
    reg.add("msvcrt.dll", "_lrotr", Conv::Cdecl, 2, [](Cpu& c) -> uint32_t { uint32_t v = c.arg(0), n = c.arg(1) & 31; return n ? (v >> n) | (v << (32 - n)) : v; });
    // strings/memory
    reg.add("msvcrt.dll", "strlen", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t { return uint32_t(str(c.arg(0)).size()); });
    reg.add("msvcrt.dll", "strnlen", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t {
        std::string s = str(c.arg(0)); return uint32_t(s.size()) < c.arg(1) ? uint32_t(s.size()) : c.arg(1); });
    reg.add("msvcrt.dll", "strcmp", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t {
        std::string a = str(c.arg(0)), b = str(c.arg(1)); int r = a.compare(b); return uint32_t(r < 0 ? -1 : r > 0 ? 1 : 0); });
    reg.add("msvcrt.dll", "strncmp", Conv::Cdecl, 3, [this](Cpu& c) -> uint32_t {
        std::string a = str(c.arg(0)), b = str(c.arg(1)); uint32_t n = c.arg(2);
        int r = a.compare(0, n, b, 0, n); return uint32_t(r < 0 ? -1 : r > 0 ? 1 : 0); });
    reg.add("msvcrt.dll", "strcpy", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t {
        std::string s = str(c.arg(1)); mem.write_bytes(c.arg(0), s.c_str(), uint32_t(s.size() + 1)); return c.arg(0); });
    reg.add("msvcrt.dll", "strncpy", Conv::Cdecl, 3, [this](Cpu& c) -> uint32_t {
        std::string s = str(c.arg(1)); uint32_t n = c.arg(2);
        std::vector<uint8_t> b(n, 0); for (uint32_t i = 0; i < n && i < s.size(); ++i) b[i] = uint8_t(s[i]);
        mem.write_bytes(c.arg(0), b.data(), n); return c.arg(0); });
    reg.add("msvcrt.dll", "strcat", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t {
        std::string a = str(c.arg(0)), b = str(c.arg(1)); a += b;
        mem.write_bytes(c.arg(0), a.c_str(), uint32_t(a.size() + 1)); return c.arg(0); });
    // strchr(s, 0) returns the terminator, so the search covers the NUL that
    // read_cstr drops.
    reg.add("msvcrt.dll", "strchr", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t {
        std::string s = str(c.arg(0)); char ch = char(c.arg(1));
        size_t p = ch ? s.find(ch) : s.size();
        return p == std::string::npos ? 0u : c.arg(0) + uint32_t(p); });
    reg.add("msvcrt.dll", "strrchr", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t {
        std::string s = str(c.arg(0)); char ch = char(c.arg(1));
        size_t p = ch ? s.rfind(ch) : s.size();
        return p == std::string::npos ? 0u : c.arg(0) + uint32_t(p); });
    reg.add("msvcrt.dll", "strstr", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t {
        std::string s = str(c.arg(0)), n = str(c.arg(1));
        size_t p = s.find(n); return p == std::string::npos ? 0u : c.arg(0) + uint32_t(p); });
    reg.add("msvcrt.dll", "memcpy", Conv::Cdecl, 3, [this](Cpu& c) -> uint32_t {
        uint32_t d = c.arg(0), s = c.arg(1), n = c.arg(2);
        if (n) mem.write_bytes(d, mem.read_bytes(s, n).data(), n);
        return d; });
    reg.add("msvcrt.dll", "memmove", Conv::Cdecl, 3, [this](Cpu& c) -> uint32_t {
        uint32_t d = c.arg(0), s = c.arg(1), n = c.arg(2);
        if (n) { auto b = mem.read_bytes(s, n); mem.write_bytes(d, b.data(), n); } return d; });
    reg.add("msvcrt.dll", "memset", Conv::Cdecl, 3, [this](Cpu& c) -> uint32_t {
        uint32_t d = c.arg(0), n = c.arg(2); uint8_t v = uint8_t(c.arg(1));
        std::vector<uint8_t> b(n, v); if (n) mem.write_bytes(d, b.data(), n); return d; });
    reg.add("msvcrt.dll", "memcmp", Conv::Cdecl, 3, [this](Cpu& c) -> uint32_t {
        uint32_t n = c.arg(2); auto a = mem.read_bytes(c.arg(0), n), b = mem.read_bytes(c.arg(1), n);
        int r = n ? std::memcmp(a.data(), b.data(), n) : 0; return uint32_t(r < 0 ? -1 : r > 0 ? 1 : 0); });
    reg.add("msvcrt.dll", "memchr", Conv::Cdecl, 3, [this](Cpu& c) -> uint32_t {
        uint32_t n = c.arg(2); auto b = mem.read_bytes(c.arg(0), n); uint8_t v = uint8_t(c.arg(1));
        for (uint32_t i = 0; i < n; ++i) if (b[i] == v) return c.arg(0) + i;
        return 0; });
    reg.add("msvcrt.dll", "atoi", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t { return uint32_t(std::atoi(str(c.arg(0)).c_str())); });
    reg.add("msvcrt.dll", "atol", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t { return uint32_t(std::atol(str(c.arg(0)).c_str())); });
    reg.add("msvcrt.dll", "toupper", Conv::Cdecl, 1, [](Cpu& c) -> uint32_t { int v = int(c.arg(0)); return uint32_t(v >= 'a' && v <= 'z' ? v - 32 : v); });
    reg.add("msvcrt.dll", "tolower", Conv::Cdecl, 1, [](Cpu& c) -> uint32_t { int v = int(c.arg(0)); return uint32_t(v >= 'A' && v <= 'Z' ? v + 32 : v); });
    reg.add("msvcrt.dll", "_stricmp", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t {
        std::string a = str(c.arg(0)), b = str(c.arg(1));
        for (auto& ch : a) ch = char(tolower((unsigned char)ch));
        for (auto& ch : b) ch = char(tolower((unsigned char)ch));
        int r = a.compare(b); return uint32_t(r < 0 ? -1 : r > 0 ? 1 : 0); });
    // stdio
    reg.add("msvcrt.dll", "printf", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t {
        std::string s = format_stack(c, str(c.arg(0)), 1); emit(1, s); return uint32_t(s.size()); });
    reg.add("msvcrt.dll", "vprintf", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t {
        uint32_t ap = c.arg(1);
        std::string s = format_va(str(c.arg(0)), ap); emit(1, s); return uint32_t(s.size()); });
    reg.add("msvcrt.dll", "fprintf", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t {
        int fi = file_index(c.arg(0)); if (fi < 0) return 0xFFFFFFFFu;
        std::string s = format_stack(c, str(c.arg(1)), 2); emit(fi, s); return uint32_t(s.size()); });
    reg.add("msvcrt.dll", "vfprintf", Conv::Cdecl, 3, [this](Cpu& c) -> uint32_t {
        int fi = file_index(c.arg(0)); if (fi < 0) return 0xFFFFFFFFu;
        uint32_t ap = c.arg(2);  // an i386 va_list is a pointer to the first vararg
        std::string s = format_va(str(c.arg(1)), ap); emit(fi, s); return uint32_t(s.size()); });
    // The non-v forms take their varargs on the stack (first one at arg 2 or 3);
    // only the v* forms receive a va_list pointer.
    reg.add("msvcrt.dll", "sprintf", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t {
        return uint32_t(format_stack_to(c, c.arg(1), 2, c.arg(0), -1, true)); });
    reg.add("msvcrt.dll", "_snprintf", Conv::Cdecl, 3, [this](Cpu& c) -> uint32_t {
        return uint32_t(format_stack_to(c, c.arg(2), 3, c.arg(0), int(c.arg(1)), true)); });
    reg.add("msvcrt.dll", "snprintf", Conv::Cdecl, 3, [this](Cpu& c) -> uint32_t {
        return uint32_t(format_stack_to(c, c.arg(2), 3, c.arg(0), int(c.arg(1)), true)); });
    reg.add("msvcrt.dll", "vsprintf", Conv::Cdecl, 3, [this](Cpu& c) -> uint32_t {
        return uint32_t(format_va_to(c.arg(1), c.arg(2), c.arg(0), -1, true)); });
    reg.add("msvcrt.dll", "_vsnprintf", Conv::Cdecl, 4, [this](Cpu& c) -> uint32_t {
        return uint32_t(format_va_to(c.arg(2), c.arg(3), c.arg(0), int(c.arg(1)), true)); });
    // ntdll's _vsnprintf writes min(len, cap) bytes, appends NUL only when len < cap, and returns len when len <= cap else -1.
    reg.add("ntdll.dll", "_vsnprintf", Conv::Cdecl, 4, [this](Cpu& c) -> uint32_t {
        const uint32_t dst = c.arg(0), cap = c.arg(1);
        uint32_t ap = c.arg(3);
        const std::string s = format_va(str(c.arg(2)), ap);
        if (!dst && !cap) return uint32_t(s.size());
        if (!dst) return 0xffffffffu;
        const uint32_t put = uint32_t(std::min<size_t>(s.size(), cap));
        if (put) mem.write_bytes(dst, s.data(), put);
        if (s.size() < cap) { mem.w8(dst + put, 0); return uint32_t(s.size()); }
        if (s.size() == cap) return uint32_t(s.size());
        return 0xffffffffu; });
    reg.add("msvcrt.dll", "puts", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t {
        std::string s = str(c.arg(0)); emit(1, s + "\n"); return uint32_t(s.size() + 1); });
    reg.add("msvcrt.dll", "fputs", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t {
        int fi = file_index(c.arg(1)); if (fi < 0) return 0xFFFFFFFFu;
        emit(fi, str(c.arg(0))); return 0; });
    reg.add("msvcrt.dll", "putchar", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t {
        emit(1, std::string(1, char(c.arg(0)))); return c.arg(0) & 0xff; });
    reg.add("msvcrt.dll", "fputc", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t {
        int fi = file_index(c.arg(1)); if (fi < 0) return 0xFFFFFFFFu;
        emit(fi, std::string(1, char(c.arg(0)))); return c.arg(0) & 0xff; });
    reg.add("msvcrt.dll", "fwrite", Conv::Cdecl, 4, [this](Cpu& c) -> uint32_t {
        int fi = file_index(c.arg(3)); if (fi < 0) return 0;
        uint32_t sz = c.arg(1), n = c.arg(2), total = sz * n;
        if (total) { auto b = mem.read_bytes(c.arg(0), total); emit(fi, std::string(b.begin(), b.end())); }
        return n; });
    reg.add("msvcrt.dll", "fread", Conv::Cdecl, 4, [this](Cpu&) -> uint32_t { return 0; });
    reg.add("msvcrt.dll", "ferror", Conv::Cdecl, 1, [](Cpu&) -> uint32_t { return 0; });
    reg.add("msvcrt.dll", "feof", Conv::Cdecl, 1, [](Cpu&) -> uint32_t { return 1; });
    reg.add("msvcrt.dll", "_fileno", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t { int fi = file_index(c.arg(0)); return fi < 0 ? 0xFFFFFFFFu : uint32_t(fi); });
    reg.add("msvcrt.dll", "_isatty", Conv::Cdecl, 1, [](Cpu&) -> uint32_t { return 1; });
    reg.add("msvcrt.dll", "setbuf", Conv::Cdecl, 2, [](Cpu&) -> uint32_t { return 0; });
    reg.add("msvcrt.dll", "_setmode", Conv::Cdecl, 2, [](Cpu&) -> uint32_t { return 0; });
    // The remaining FILE*-based stdio the C++ streams layer calls on the three
    // standard streams. There is no filesystem: fopen answers NULL (the C++
    // fixture never opens files), and the position/character calls on the
    // standard streams behave like their unbuffered counterparts above.
    reg.add("msvcrt.dll", "fopen", Conv::Cdecl, 2, [this](Cpu&) -> uint32_t { set_last_error(2); return 0; });  // ENOENT
    reg.add("msvcrt.dll", "_wfopen", Conv::Cdecl, 2, [this](Cpu&) -> uint32_t { set_last_error(2); return 0; });
    reg.add("msvcrt.dll", "fclose", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t { return file_index(c.arg(0)) < 0 ? 0xFFFFFFFFu : 0u; });
    reg.add("msvcrt.dll", "getc", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t { (void)c; return 0xFFFFFFFFu; });  // EOF: no input
    reg.add("msvcrt.dll", "putc", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t {
        int fi = file_index(c.arg(1)); if (fi < 0) return 0xFFFFFFFFu;
        emit(fi, std::string(1, char(c.arg(0)))); return c.arg(0) & 0xff; });
    reg.add("msvcrt.dll", "getwc", Conv::Cdecl, 1, [](Cpu&) -> uint32_t { return 0xFFFFFFFFu; });
    reg.add("msvcrt.dll", "putwc", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t {
        int fi = file_index(c.arg(1)); if (fi < 0) return 0xFFFFFFFFu;
        uint16_t w = uint16_t(c.arg(0)); emit(fi, std::string(1, char(w & 0xff))); return w; });
    reg.add("msvcrt.dll", "ungetc", Conv::Cdecl, 2, [this](Cpu&) -> uint32_t { return 0xFFFFFFFFu; });
    reg.add("msvcrt.dll", "ungetwc", Conv::Cdecl, 2, [](Cpu&) -> uint32_t { return 0xFFFFFFFFu; });
    reg.add("msvcrt.dll", "fgetpos", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t {
        // fpos_t on i386 msvcrt is a 64-bit value; a console stream has no position.
        if (c.arg(1)) { mem.w32(c.arg(1), 0); mem.w32(c.arg(1) + 4, 0); } return 0; });
    reg.add("msvcrt.dll", "fsetpos", Conv::Cdecl, 2, [this](Cpu&) -> uint32_t { set_last_error(9); return 0xFFFFFFFFu; });  // EBADF
    reg.add("msvcrt.dll", "_lseeki64", Conv::Cdecl, 4, [this](Cpu& c) -> uint32_t { set_last_error(9); c.reg[EDX] = 0xFFFFFFFFu; return 0xFFFFFFFFu; });  // -1LL in EDX:EAX
    reg.add("msvcrt.dll", "_read", Conv::Cdecl, 3, [this](Cpu& c) -> uint32_t {
        if (auto r = msvcrt_ext2_read(*this, c, int32_t(c.arg(0)), c.arg(1), c.arg(2))) return uint32_t(*r);
        if (c.arg(0) > 2 && errno_ptr) mem.w32(errno_ptr, 9);  // EBADF
        return 0xFFFFFFFFu; });
    reg.add("msvcrt.dll", "_write", Conv::Cdecl, 3, [this](Cpu& c) -> uint32_t {
        uint32_t fd = c.arg(0), buf = c.arg(1), n = c.arg(2);
        if (auto r = msvcrt_ext2_write(*this, c, int32_t(fd), buf, n)) return uint32_t(*r);
        if (fd != 1 && fd != 2) { set_last_error(9); return 0xFFFFFFFFu; }
        if (n) { auto b = mem.read_bytes(buf, n); emit(int(fd), std::string(b.begin(), b.end())); }
        return n; });
    reg.add("msvcrt.dll", "_fdopen", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t {
        uint32_t fd = c.arg(0); return fd <= 2 ? file_ptr(int(fd)) : 0u; });
    // File stat/length on a handle we do not serve: fail like the real API.
    // All three names the mingw line imports: _fstati64 (nix), _fstat64
    // (Debian mingw 13) and _fstat (the 32-bit form CI's runner hit).
    reg.add("msvcrt.dll", "_fstati64", Conv::Cdecl, 2, [this](Cpu&) -> uint32_t { set_last_error(9); return 0xFFFFFFFFu; });
    reg.add("msvcrt.dll", "_fstat64", Conv::Cdecl, 2, [this](Cpu&) -> uint32_t { set_last_error(9); return 0xFFFFFFFFu; });
    reg.add("msvcrt.dll", "_fstat", Conv::Cdecl, 2, [this](Cpu&) -> uint32_t { set_last_error(9); return 0xFFFFFFFFu; });
    // Length of a descriptor the CRT layer owns (_open and _sopen). Any other descriptor is EBADF; a length above INT_MAX
    // is EINVAL for _filelength, which returns a 32-bit long, and _filelengthi64 carries it in EDX:EAX.
    reg.add("msvcrt.dll", "_filelength", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t {
        const auto size = msvcrt_ext2_filelength(*this, int32_t(c.arg(0)));
        if (!size && errno_ptr) mem.w32(errno_ptr, 9);  // EBADF
        if (!size || *size < 0) return 0xFFFFFFFFu;
        if (*size > 0x7fffffffll) { if (errno_ptr) mem.w32(errno_ptr, 22); return 0xFFFFFFFFu; }  // EINVAL
        return uint32_t(*size); });
    reg.add("msvcrt.dll", "_filelengthi64", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t {
        const auto size = msvcrt_ext2_filelength(*this, int32_t(c.arg(0)));
        if (!size && errno_ptr) mem.w32(errno_ptr, 9);  // EBADF
        if (!size || *size < 0) { c.reg[EDX] = 0xFFFFFFFFu; return 0xFFFFFFFFu; }  // -1LL in EDX:EAX
        c.reg[EDX] = uint32_t(uint64_t(*size) >> 32);
        return uint32_t(*size); });
    // wide ctype / collation: the "C" locale answers ASCII-only tables.
    reg.add("msvcrt.dll", "iswctype", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t {
        uint16_t w = uint16_t(c.arg(0)); uint32_t t = c.arg(1);
        // _SPACE=0x1 _PRINT=0x2 _LOWER=0x4 _UPPER=0x8 _DIGIT=0x10 _ALPHA=0x100
        int r = 0;
        if (w == ' ' || (w >= 9 && w <= 13)) r |= 0x1;
        if (w >= 0x20 && w < 0x7f) r |= 0x2;
        if (w >= 'a' && w <= 'z') r |= 0x4 | 0x100;
        if (w >= 'A' && w <= 'Z') r |= 0x8 | 0x100;
        if (w >= '0' && w <= '9') r |= 0x10 | 0x100;
        return uint32_t(t & 0x1ff ? (r & t ? 1 : 0) : 0); });
    reg.add("msvcrt.dll", "towlower", Conv::Cdecl, 1, [](Cpu& c) -> uint32_t {
        uint16_t w = uint16_t(c.arg(0)); return uint32_t(w >= 'A' && w <= 'Z' ? w + 32 : w); });
    reg.add("msvcrt.dll", "towupper", Conv::Cdecl, 1, [](Cpu& c) -> uint32_t {
        uint16_t w = uint16_t(c.arg(0)); return uint32_t(w >= 'a' && w <= 'z' ? w - 32 : w); });
    // strcoll/wcscoll/strxfrm/wcsxfrm: the "C" locale collates by strcmp order.
    reg.add("msvcrt.dll", "strcoll", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t {
        std::string a = str(c.arg(0)), b = str(c.arg(1)); int r = a.compare(b); return uint32_t(r < 0 ? -1 : r > 0 ? 1 : 0); });
    reg.add("msvcrt.dll", "wcscoll", Conv::Cdecl, 2, [this](Cpu& c) -> uint32_t {
        auto wa = wstr(c.arg(0)), wb = wstr(c.arg(1)); int r = wa < wb ? -1 : wb < wa ? 1 : 0; return uint32_t(r); });
    reg.add("msvcrt.dll", "strxfrm", Conv::Cdecl, 3, [this](Cpu& c) -> uint32_t {
        std::string s = str(c.arg(1)); uint32_t n = c.arg(2);
        if (c.arg(0) && n) { uint32_t put = uint32_t(s.size()) < n ? uint32_t(s.size()) : n - 1;
            mem.write_bytes(c.arg(0), s.data(), put); mem.w8(c.arg(0) + put, 0); }
        return uint32_t(s.size()); });
    reg.add("msvcrt.dll", "wcsxfrm", Conv::Cdecl, 3, [this](Cpu& c) -> uint32_t {
        auto w = wstr(c.arg(1)); uint32_t n = c.arg(2);
        if (c.arg(0) && n) { uint32_t put = uint32_t(w.size()) < n ? uint32_t(w.size()) : n - 1;
            for (uint32_t i = 0; i < put; ++i) { mem.w8(c.arg(0) + i * 2, uint8_t(w[i])); mem.w8(c.arg(0) + i * 2 + 1, uint8_t(w[i] >> 8)); }
            mem.w8(c.arg(0) + put * 2, 0); mem.w8(c.arg(0) + put * 2 + 1, 0); }
        return uint32_t(w.size()); });
    reg.add("msvcrt.dll", "strftime", Conv::Cdecl, 4, [this](Cpu& c) -> uint32_t {
        // size_t strftime(char *dest, size_t maxsize, const char *format,
        // const struct tm *tm) — dest/maxsize first (time.h), format third.
        // A real (deterministic) formatter: reads the guest struct tm
        // (int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday,
        // tm_yday, tm_isdst — the layout time.h has had since 1989) and
        // renders the common specifiers. With the old arg order (format read
        // from the destination) the output was garbage, which the fixture's
        // exact comparison discriminates.
        uint32_t out = c.arg(0), cap = c.arg(1);
        std::string fmt = str(c.arg(2));
        uint32_t tm_p = c.arg(3);
        static const char* wday_names[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
        static const char* mon_names[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                          "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
        int sec = 0, minute = 0, hour = 0, mday = 1, mon = 0, year = 1970, wday = 4, yday = 0;
        if (tm_p) {
            sec = int32_t(mem.r32(tm_p)); minute = int32_t(mem.r32(tm_p + 4));
            hour = int32_t(mem.r32(tm_p + 8)); mday = int32_t(mem.r32(tm_p + 12));
            mon = int32_t(mem.r32(tm_p + 16)); year = int32_t(mem.r32(tm_p + 20));
            wday = int32_t(mem.r32(tm_p + 24)); yday = int32_t(mem.r32(tm_p + 28));
        }
        std::string r;
        char num[12];
        for (size_t i = 0; i < fmt.size(); ++i) {
            if (fmt[i] != '%') { r.push_back(fmt[i]); continue; }
            if (++i >= fmt.size()) break;
            switch (fmt[i]) {
            case 'Y': snprintf(num, sizeof num, "%d", year + 1900); r += num; break;
            case 'm': snprintf(num, sizeof num, "%02d", mon + 1); r += num; break;
            case 'd': snprintf(num, sizeof num, "%02d", mday); r += num; break;
            case 'H': snprintf(num, sizeof num, "%02d", hour); r += num; break;
            case 'M': snprintf(num, sizeof num, "%02d", minute); r += num; break;
            case 'S': snprintf(num, sizeof num, "%02d", sec); r += num; break;
            case 'a': if (wday >= 0 && wday < 7) r += wday_names[wday]; break;
            case 'b': case 'h': if (mon >= 0 && mon < 12) r += mon_names[mon]; break;
            case 'j': snprintf(num, sizeof num, "%03d", yday + 1); r += num; break;
            case '%': r.push_back('%'); break;
            default: r.push_back('%'); r.push_back(fmt[i]); break;  // unknown: keep both, like a failed conversion
            }
        }
        if (out && cap && r.size() < cap) {
            mem.write_bytes(out, r.data(), uint32_t(r.size()));
            mem.w8(out + uint32_t(r.size()), 0);
            return uint32_t(r.size());
        }
        if (out && cap) mem.w8(out, 0);  // too big: empty string, as the CRT answers
        return 0; });
    // size_t wcsftime(wchar_t *dest, size_t maxsize, const wchar_t *format,
    // const struct tm *tm) — the wide form; a failed conversion answers 0,
    // which the CRT treats as "no time string" (a legal answer).
    reg.add("msvcrt.dll", "wcsftime", Conv::Cdecl, 4, [this](Cpu&) -> uint32_t { return 0; });
    reg.add("msvcrt.dll", "strtoul", Conv::Cdecl, 3, [this](Cpu& c) -> uint32_t {
        std::string s = str(c.arg(0)); char* e = nullptr;
        unsigned long v = std::strtoul(s.c_str(), &e, int(c.arg(2)));
        if (c.arg(1)) mem.w32(c.arg(1), c.arg(0) + uint32_t(e ? e - s.c_str() : 0));
        return uint32_t(v); });
    // Returns a pointer into the ANSI environment block, valid until the next environment change.
    reg.add("msvcrt.dll", "getenv", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t {
        if (!c.arg(0)) return 0;
        const std::string key = env_key(str(c.arg(0)));
        if (!env_ptr || !guest_environment.count(key)) return 0;
        for (uint32_t p = env_ptr; ; ) {
            const std::string entry = mem.read_cstr(p, 32768);
            if (entry.empty()) break;
            const size_t eq = entry.find('=');
            if (eq != std::string::npos && env_key(entry.substr(0, eq)) == key) return p + uint32_t(eq + 1);
            p += uint32_t(entry.size() + 1);
        }
        return 0;
    });
    reg.add("msvcrt.dll", "clock", Conv::Cdecl, 0, [](Cpu&) -> uint32_t { return 0; });
    reg.add("msvcrt.dll", "time", Conv::Cdecl, 1, [this](Cpu& c) -> uint32_t {
        uint32_t v = 1760000000u; if (c.arg(0)) mem.w32(c.arg(0), v); return v; });
    reg.add("msvcrt.dll", "qsort", Conv::Cdecl, 4, [](Cpu& c) -> uint32_t {
        uint32_t base = c.arg(0), n = c.arg(1), size = c.arg(2), cmp = c.arg(3);
        if (size == 0 || size > 4096 || uint64_t(n) * size > (1u << 26)) throw Fault(FaultKind::AccessViolation, c.eip, base, "qsort: bad size");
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

    // ntdll: the primitives a fully static mingw C++ runtime leans on.
    // Keyed events are NT's futex: a single-threaded surface acquires and
    // releases without contention, so both waits answer "woke" and both
    // releases succeed. Everything here matches what mcfgthread's static
    // build and the CRT's once-init call at startup and exit.
    // The mem family: real ntdll.dll exports memcpy/memmove/memset/memchr
    // (msvcrt forwards to it there), so a guest forwarder naming
    // "ntdll.memcpy" resolves to the same behaviour as msvcrt's.
    reg.add("ntdll.dll", "memcpy", Conv::Cdecl, 3, [this](Cpu& c) -> uint32_t {
        uint32_t d = c.arg(0), s = c.arg(1), n = c.arg(2);
        if (n) mem.write_bytes(d, mem.read_bytes(s, n).data(), n);
        return d; });
    reg.add("ntdll.dll", "memmove", Conv::Cdecl, 3, [this](Cpu& c) -> uint32_t {
        uint32_t d = c.arg(0), s = c.arg(1), n = c.arg(2);
        if (n) { auto b = mem.read_bytes(s, n); mem.write_bytes(d, b.data(), n); } return d; });
    reg.add("ntdll.dll", "memset", Conv::Cdecl, 3, [this](Cpu& c) -> uint32_t {
        uint32_t d = c.arg(0), n = c.arg(2); uint8_t v = uint8_t(c.arg(1));
        std::vector<uint8_t> b(n, v); if (n) mem.write_bytes(d, b.data(), n); return d; });
    reg.add("ntdll.dll", "NtWaitForKeyedEvent", Conv::Stdcall, 4, [this](Cpu& c) -> uint32_t {
        run_pending_threads(c); return 0; });
    reg.add("ntdll.dll", "NtReleaseKeyedEvent", Conv::Stdcall, 4, [this](Cpu& c) -> uint32_t {
        run_pending_threads(c); return 0; });
    reg.add("ntdll.dll", "NtWaitForSingleObject", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t {
        run_pending_threads(c); return 0; });  // STATUS_WAIT_0
    reg.add("ntdll.dll", "NtDelayExecution", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        run_pending_threads(c); return 0; });  // STATUS_SUCCESS: a delay is a yield point
    reg.add("ntdll.dll", "NtClose", Conv::Stdcall, 1, [](Cpu&) -> uint32_t { return 0; });
    reg.add("ntdll.dll", "NtDuplicateObject", Conv::Stdcall, 7, [](Cpu&) -> uint32_t { return 0; });
    // Section objects: NtCreateSection/NtMapViewOfSection back a shared
    // memory block (mcfgthread's globals arena). One process, so a section is
    // just a zero-filled guest mapping; the handle records its size.
    // (Section mapping itself backs the loader's memory module path; this
    // surface maps images itself, so an unmapped-section answer keeps callers
    // off that path.)
    // images itself, so an unmapped section answer keeps callers off that path.
    // NtCreateSection(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PLARGE_INTEGER,
    // ULONG, ULONG, HANDLE) — seven parameters (winnt.h/winternl.h); the size
    // pointer is the 4th.
    reg.add("ntdll.dll", "NtCreateSection", Conv::Stdcall, 7, [this](Cpu& c) -> uint32_t {
        uint32_t out = c.arg(0), size_p = c.arg(3);
        uint64_t size = size_p ? (uint64_t(mem.r32(size_p + 4)) << 32) | mem.r32(size_p) : 0x10000u;
        if (!size || size > 0x10000000ull) return 0xC0000043u;  // invalid page protection/size
        if (!out) return 0xC000000Du;  // invalid parameter
        uint32_t h = 0x61000000u + ++section_serial;
        sections[h] = uint32_t(size);
        mem.w32(out, h);
        return 0; });
    reg.add("ntdll.dll", "NtMapViewOfSection", Conv::Stdcall, 10, [this](Cpu& c) -> uint32_t {
        auto s = sections.find(c.arg(0));
        if (s == sections.end()) return 0xC0000008u;  // invalid handle
        uint32_t base_out = c.arg(2), view_size_out = c.arg(6);
        uint32_t size = (s->second + 0xfffu) & ~0xfffu;
        if (section_top + size < section_top) return 0xC0000017u;  // no memory
        uint32_t a = section_top; section_top += size;
        mem.map(a, size, PROT_R | PROT_W);
        auto z = std::vector<uint8_t>(size, 0); mem.write_bytes(a, z.data(), size);
        if (base_out) mem.w32(base_out, a);
        if (view_size_out) mem.w32(view_size_out, s->second);
        return 0; });
    reg.add("ntdll.dll", "NtUnmapViewOfSection", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t { unmap_view(c.arg(1)); return 0; });
    reg.add("ntdll.dll", "NtQuerySystemTime", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t {
        if (c.arg(0)) { mem.w32(c.arg(0), 0x00A8B800u); mem.w32(c.arg(0) + 4, 0x01DC0000u); } return 0; });
    reg.add("ntdll.dll", "NtQueryInformationFile", Conv::Stdcall, 5, [](Cpu&) -> uint32_t { return 0xC0000008u; });  // invalid handle
    reg.add("ntdll.dll", "NtRaiseHardError", Conv::Stdcall, 6, [this](Cpu& c) -> uint32_t { do_exit(c, 3); return 0; });
    // NtSetInformationThread(handle, class, info, length). ThreadHideFromDebugger (0x11) takes no buffer:
    // NULL/0 succeeds (no debugger here, so nothing to hide from), anything else is STATUS_INFO_LENGTH_MISMATCH.
    // Other classes have no thread state behind them here: STATUS_NOT_IMPLEMENTED, never a silent success.
    reg.add("ntdll.dll", "NtSetInformationThread", Conv::Stdcall, 4, [](Cpu& c) -> uint32_t {
        if (c.arg(1) != 0x11) return 0xC0000002u;
        return c.arg(2) || c.arg(3) ? 0xC0000004u : 0u; });
    reg.add("ntdll.dll", "RtlDllShutdownInProgress", Conv::Stdcall, 0, [](Cpu&) -> uint32_t { return 0; });
    // RtlWaitOnAddress(address, compare, size, timeout): STATUS_SUCCESS once the bytes differ from compare or a
    // wake arrives, STATUS_TIMEOUT (0x102) when the timeout passes first. size is 1, 2, 4 or 8; timeout is a
    // LARGE_INTEGER in 100 ns units (negative relative, positive absolute), NULL waits forever.
    reg.add("ntdll.dll", "RtlWaitOnAddress", Conv::Stdcall, 4, [this](Cpu& c) -> uint32_t {
        const uint32_t address = c.arg(0), compare = c.arg(1), size = c.arg(2), timeout_ptr = c.arg(3);
        if (size != 1 && size != 2 && size != 4 && size != 8) return 0xC000000Du;  // STATUS_INVALID_PARAMETER
        uint32_t timeout = 0xffffffffu;
        if (timeout_ptr) { uint64_t ms = due_tick(read_filetime(timeout_ptr)) - tick_now(); timeout = ms >= 0xfffffffeu ? 0xfffffffeu : uint32_t(ms); }
        auto differs = [this, address, compare, size]() { return mem.read_bytes(address, size) != mem.read_bytes(compare, size); };
        return queue_wait(c, address_queues, address, timeout, "RtlWaitOnAddress", differs) ? 0u : 0x102u; });
    reg.add("ntdll.dll", "RtlWakeAddressSingle", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t { queue_wake(address_queues, c.arg(0), false); return 0; });
    reg.add("ntdll.dll", "RtlWakeAddressAll", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t { queue_wake(address_queues, c.arg(0), true); return 0; });
    // RTL_BITMAP is { SizeOfBitMap, Buffer }; bit i is bit i%32 of the DWORD at Buffer + 4*(i/32). Pure guest memory.
    reg.add("ntdll.dll", "RtlInitializeBitMap", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t {
        if (!c.arg(0)) return 0;
        mem.w32(c.arg(0), c.arg(2)); mem.w32(c.arg(0) + 4, c.arg(1)); return 0; });
    // Whole-range test: FALSE when the range is empty or leaves the bitmap (matching Windows/Wine ntdll).
    auto bits_all=[this](uint32_t map,uint32_t start,uint32_t len,uint32_t want)->uint32_t{
        if (!map || !len || start + len < start || start + len > mem.r32(map)) return 0;
        const uint32_t buf = mem.r32(map + 4);
        for (uint32_t i = start; i < start + len; ++i)
            if (((mem.r32(buf + 4 * (i / 32)) >> (i % 32)) & 1u) != want) return 0;
        return 1; };
    reg.add("ntdll.dll", "RtlAreBitsClear", Conv::Stdcall, 3, [bits_all](Cpu& c) -> uint32_t { return bits_all(c.arg(0), c.arg(1), c.arg(2), 0); });
    reg.add("ntdll.dll", "RtlAreBitsSet", Conv::Stdcall, 3, [bits_all](Cpu& c) -> uint32_t { return bits_all(c.arg(0), c.arg(1), c.arg(2), 1); });
    reg.add("ntdll.dll", "RtlSetBits", Conv::Stdcall, 3, [this](Cpu& c) -> uint32_t {
        const uint32_t map = c.arg(0), start = c.arg(1), len = c.arg(2);
        if (!map || start + len < start || start + len > mem.r32(map)) return 0;  // out of range: nothing is set
        const uint32_t buf = mem.r32(map + 4);
        for (uint32_t i = start; i < start + len; ++i) {
            const uint32_t a = buf + 4 * (i / 32);
            mem.w32(a, mem.r32(a) | (1u << (i % 32))); }
        return 0; });
    // FILETIME-style 100 ns ticks since 1601 to seconds since 1970; FALSE when the result does not fit a ULONG.
    reg.add("ntdll.dll", "RtlTimeToSecondsSince1970", Conv::Stdcall, 2, [this](Cpu& c) -> uint32_t {
        if (!c.arg(0) || !c.arg(1)) return 0;
        const uint64_t ticks = uint64_t(mem.r32(c.arg(0))) | (uint64_t(mem.r32(c.arg(0) + 4)) << 32);
        const uint64_t secs = ticks / 10000000u;
        if (secs < 11644473600ull || secs - 11644473600ull > 0xffffffffull) return 0;
        mem.w32(c.arg(1), uint32_t(secs - 11644473600ull)); return 1; });
    // Wine-built CRT donors use Wine's private debug ABI, not a Windows ntdll
    // API. Keep every channel disabled: no host logging is fabricated, and the
    // header's -1 tells Wine's debug macros not to format a line.
    const uint32_t wine_debug_empty = put_str("");
    // Wine's macros test the channel's flags byte inline and only call in while
    // it still holds the lazy-init bit (0x80) it is compiled with. Like ntdll
    // under WINEDEBUG=-all, store the resolved 0 so later checks skip the call
    // and the argument formatting.
    auto quiet_channel = [this](uint32_t channel) {
        if (channel && mem.range_accessible(channel, 1, PROT_R) && mem.range_accessible(channel, 1, PROT_W) && (mem.r8(channel) & 0x80u))
            mem.w8(channel, 0);
        return 0u;
    };
    reg.add("ntdll.dll", "__wine_dbg_get_channel_flags", Conv::Cdecl, 1, [quiet_channel](Cpu& c) -> uint32_t { return quiet_channel(c.arg(0)); });
    reg.add("ntdll.dll", "__wine_dbg_header", Conv::Cdecl, 3, [quiet_channel](Cpu& c) -> uint32_t { quiet_channel(c.arg(1)); return uint32_t(-1); });
    reg.add("ntdll.dll", "__wine_dbg_output", Conv::Cdecl, 1, [](Cpu&) -> uint32_t { return 0; });
    reg.add("ntdll.dll", "__wine_dbg_strdup", Conv::Cdecl, 1, [wine_debug_empty](Cpu&) -> uint32_t { return wine_debug_empty; });

    // kernel32/ntdll bridge: the CRT startup asks for the named-object
    // directory handle; a fake handle keeps the caller off the real path.
    // NTSTATUS BaseGetNamedObjectDirectory(HANDLE *directory): one stdcall argument (Wine kernel32.spec).
    reg.add("kernel32.dll", "BaseGetNamedObjectDirectory", Conv::Stdcall, 1, [this](Cpu& c) -> uint32_t { if (c.arg(0)) mem.w32(c.arg(0), 0x60000100u); return 0; });

    // Owned-game import gaps. A call this surface cannot serve fails the way Windows reports that failure.
    // call_route runs a registered route on a synthetic stdcall frame, so an A form reuses its W route.
    auto call_route=[this](Cpu& c,const char* dll,const char* name,std::initializer_list<uint32_t> args)->uint32_t {
        struct EspScope{Cpu& cpu;uint32_t saved;~EspScope(){cpu.reg[ESP]=saved;}} scope{c,c.reg[ESP]};
        c.reg[ESP]-=uint32_t(4+4*args.size());uint32_t i=0;for(uint32_t a:args)mem.w32(c.reg[ESP]+4+4*i++,a);
        return reg.map.at({dll,Registry::key_sym(name)}).fn(c);
    };
    // A wide result narrowed one character per byte; a character above U+00FF becomes '?'.
    auto narrow_out=[this](uint32_t from,uint32_t to,uint32_t chars){for(uint32_t i=0;i<chars;++i){const uint16_t ch=uint16_t(mem.r(from+i*2,2));mem.w8(to+i,uint8_t(ch<0x100?ch:'?'));}};
    // GlobalMemoryStatus cannot fail. The virtual fields are the guest's own 2 GiB address space (free pages between 64 KiB
    // and 0x7FFF0000); the physical and commit fields are the host's, capped at 2 GiB as Windows caps them for a process
    // without /LARGEADDRESSAWARE, and zero where the host does not report them.
    reg.add("kernel32.dll","GlobalMemoryStatus",Conv::Stdcall,1,[this](Cpu& c)->uint32_t {
        const uint32_t p=c.arg(0);if(!p)return 0;
        uint64_t total_phys=0,avail_phys=0,total_commit=0,avail_commit=0;
#if defined(_WIN32)
        struct { DWORD length, load; DWORDLONG total_phys, avail_phys, total_page, avail_page, total_virtual, avail_virtual, avail_extended; } status{};
        status.length=sizeof(status);using Fn=BOOL(WINAPI*)(void*);static HMODULE k32=LoadLibraryExW(L"kernel32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto fn=k32?reinterpret_cast<Fn>(reinterpret_cast<uintptr_t>(GetProcAddress(k32,"GlobalMemoryStatusEx"))):nullptr;
        if(fn&&fn(&status)){total_phys=status.total_phys;avail_phys=status.avail_phys;total_commit=status.total_page;avail_commit=status.avail_page;}
#elif defined(__linux__)
        struct sysinfo info{};
        if(!sysinfo(&info)){const uint64_t unit=info.mem_unit?info.mem_unit:1;total_phys=uint64_t(info.totalram)*unit;avail_phys=uint64_t(info.freeram)*unit;
            total_commit=total_phys+uint64_t(info.totalswap)*unit;avail_commit=avail_phys+uint64_t(info.freeswap)*unit;}
#endif
        auto cap=[](uint64_t v){return uint32_t(v>0x7FFFFFFFull?0x7FFFFFFFull:v);};
        uint32_t free_virtual=0;for(uint32_t a=0x10000u;a<0x7FFF0000u;a+=0x1000u)if(!mem.mapped(a))free_virtual+=0x1000u;
        mem.w32(p,32);mem.w32(p+4,total_phys?uint32_t((total_phys-avail_phys)*100/total_phys):0);
        mem.w32(p+8,cap(total_phys));mem.w32(p+12,cap(avail_phys));mem.w32(p+16,cap(total_commit));mem.w32(p+20,cap(avail_commit));
        mem.w32(p+24,0x7FFE0000u);mem.w32(p+28,free_virtual);return 0;
    });
    // Guest file I/O completes before ReadFile/WriteFile return (a pending OVERLAPPED is completed only by the guest), so a
    // valid handle has nothing outstanding to cancel. No pipe exists (CreatePipe is refused): PeekNamedPipe on a file or
    // console handle is ERROR_INVALID_FUNCTION, as FSCTL_PIPE_PEEK is on a non-pipe device. Unknown handles are invalid.
    auto io_handle=[this](uint32_t h){return file_handles.count(h)||h==Host::H_STDIN||h==Host::H_STDOUT||h==Host::H_STDERR;};
    reg.add("kernel32.dll","CancelIo",Conv::Stdcall,1,[this,io_handle](Cpu& c)->uint32_t{if(io_handle(c.arg(0)))return 1;set_last_error(6);return 0;});
    reg.add("kernel32.dll","PeekNamedPipe",Conv::Stdcall,6,[this,io_handle](Cpu& c)->uint32_t{set_last_error(io_handle(c.arg(0))?1u:6u);return 0;});
    reg.add("kernel32.dll","SetFileAttributesA",Conv::Stdcall,2,[this,guard_file,narrow_path](Cpu& c)->uint32_t {
        if(!c.arg(0)){set_last_error(87);return 0;}Host::FileCall q{Host::FileCall::Kind::SetAttributesW};q.path_w=narrow_path(str(c.arg(0)));q.args[0]=c.arg(1);
        if(!guard_file("SetFileAttributesA",q.path_w))return 0;
        if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}return 1; });
    // MoveFileW is MoveFileWithProgressW(..., MOVEFILE_COPY_ALLOWED): the MoveFileExW host move with that flag.
    reg.add("kernel32.dll","MoveFileW",Conv::Stdcall,2,[this,guard_file](Cpu& c)->uint32_t {
        if(!c.arg(0)||!c.arg(1)){set_last_error(87);return 0;}
        Host::FileCall q{Host::FileCall::Kind::Move};q.operation=Host::FileCall::Operation::MoveFileExW;q.path_w=wstr(c.arg(0));q.path2_w=wstr(c.arg(1));q.args[0]=2;
        if(!guard_file("MoveFileW",q.path_w)||!guard_file("MoveFileW",q.path2_w))return 0;
        if(!call_file(q)){set_last_error(q.error?q.error:120);return 0;}return 1; });
    // GetFullPathNameA runs the GetFullPathNameW route on the widened name and narrows what it writes; the return is the
    // W route's (the length without the terminator, or the size needed with it).
    reg.add("kernel32.dll","GetFullPathNameA",Conv::Stdcall,4,[this,call_route,narrow_out,narrow_path](Cpu& c)->uint32_t {
        if(!c.arg(0)){set_last_error(87);return 0;}
        const uint32_t cap=c.arg(1),out=c.arg(2),part=c.arg(3),wide_cap=std::min(cap,32768u);
        const uint32_t name=put_wstr(narrow_path(str(c.arg(0)))),buffer=wide_cap?heap.alloc(wide_cap*2):0,slot=heap.alloc(4);mem.w32(slot,0);
        const uint32_t result=call_route(c,"kernel32.dll","GetFullPathNameW",{name,wide_cap,buffer,part?slot:0u});
        if(result&&result<wide_cap&&out){narrow_out(buffer,out,result+1);if(part){const uint32_t at=mem.r32(slot);mem.w32(part,at?out+(at-buffer)/2:0);}}
        heap.release(name);if(buffer)heap.release(buffer);heap.release(slot);return result;
    });
    // GetDateFormatA/GetTimeFormatA run the W formatter on the widened picture and narrow its output: the same characters,
    // so the same count, terminator included.
    auto format_locale_a=[this,call_route,narrow_out,narrow_path](Cpu& c,const char* wide_name)->uint32_t {
        const uint32_t out=c.arg(4),chars=c.arg(5),wide_chars=int32_t(chars)>0?std::min(chars,32768u):0;
        const uint32_t format=c.arg(3)?put_wstr(narrow_path(str(c.arg(3)))):0,buffer=out&&wide_chars?heap.alloc(wide_chars*2):0;
        const uint32_t result=call_route(c,"kernel32.dll",wide_name,{c.arg(0),c.arg(1),c.arg(2),format,buffer,buffer?wide_chars:chars});
        if(result&&buffer)narrow_out(buffer,out,result);
        if(format)heap.release(format);
        if(buffer)heap.release(buffer);
        return result;
    };
    reg.add("kernel32.dll","GetDateFormatA",Conv::Stdcall,6,[format_locale_a](Cpu& c)->uint32_t{return format_locale_a(c,"GetDateFormatW");});
    reg.add("kernel32.dll","GetTimeFormatA",Conv::Stdcall,6,[format_locale_a](Cpu& c)->uint32_t{return format_locale_a(c,"GetTimeFormatW");});
    // EnumSystemLocalesW: as EnumSystemLocalesEx above, only the user's default locale is enumerated, here as the
    // eight-hex-digit LCID string ("00000409") the callback receives. Enumeration stops when the callback returns FALSE.
    reg.add("kernel32.dll","EnumSystemLocalesW",Conv::Stdcall,2,[this](Cpu& c)->uint32_t {
        const uint32_t callback=c.arg(0);if(!callback){set_last_error(87);return 0;}
        if(!host.nls_call){set_last_error(120);return 0;}
        Host::NlsRequest name{};name.operation=Host::NlsOperation::GetUserDefaultLocaleName;name.output_capacity=85;name.output_null=false;
        Host::NlsResponse response=host.nls_call(name);if(!response.result){set_last_error(response.last_error);return 0;}
        Host::NlsRequest id{};id.operation=Host::NlsOperation::LocaleNameToLCID;
        for(size_t i=0;i+1<response.output.size();i+=2){const char16_t ch=char16_t(response.output[i]|response.output[i+1]<<8);if(!ch)break;id.locale_name.push_back(ch);}
        Host::NlsResponse lcid=host.nls_call(id);if(!lcid.result){set_last_error(lcid.last_error);return 0;}
        char text[9];std::snprintf(text,sizeof(text),"%08x",lcid.result);
        c.reg[ESP]-=32;const uint32_t buffer=c.reg[ESP];for(uint32_t i=0;i<9;++i)mem.w(buffer+i*2,uint8_t(text[i]),2);
        c.call(callback,{buffer});
        c.reg[ESP]+=32;
        return 1;
    });
    // IsValidLocale: valid when the host NLS can name the locale (GetLocaleInfoW LOCALE_SNAME). The neutral and default
    // pseudo-locales are not locales and answer FALSE, as kernelbase answers them.
    reg.add("kernel32.dll","IsValidLocale",Conv::Stdcall,2,[this](Cpu& c)->uint32_t {
        const uint32_t lcid=c.arg(0);if(lcid==0||lcid==0x400u||lcid==0x800u)return 0;
        if(!host.nls_call){set_last_error(120);return 0;}
        Host::NlsRequest request{};request.operation=Host::NlsOperation::GetLocaleInfoW;request.locale=lcid;request.type=0x5c;request.output_capacity=85;request.output_null=false;
        return host.nls_call(request).result?1u:0u;
    });
    // ExpandEnvironmentStringsA: %NAME% becomes the guest environment's value. An unknown name keeps its leading % and text and
    // its closing % may open the next reference, as RtlExpandEnvironmentStrings does; an unclosed % is copied. The return
    // counts the expansion with its terminator, and a buffer too small for it is left unwritten.
    reg.add("kernel32.dll","ExpandEnvironmentStringsA",Conv::Stdcall,3,[this](Cpu& c)->uint32_t {
        if(!c.arg(0)){set_last_error(87);return 0;}
        const std::string src=str(c.arg(0));std::string out;
        for(size_t i=0;i<src.size();){
            const size_t close=src[i]=='%'?src.find('%',i+1):std::string::npos;
            if(close==std::string::npos){out.push_back(src[i++]);continue;}
            auto value=close>i+1?guest_environment.find(env_key(src.substr(i+1,close-i-1))):guest_environment.end();
            if(value!=guest_environment.end()){out+=value->second;i=close+1;}else{out.append(src,i,close-i);i=close;}
        }
        const uint32_t need=uint32_t(out.size()+1);
        if(c.arg(1)&&c.arg(2)>=need)mem.write_bytes(c.arg(1),out.c_str(),need);
        return need;
    });
    // System and Windows directories are the native ones where kernel32 exposes them; the off-device host has neither.
    auto system_directory_a=[this](Cpu& c,const char* api)->uint32_t {
#if defined(_WIN32)
        using Fn=UINT(WINAPI*)(LPSTR,UINT);static HMODULE k32=LoadLibraryExW(L"kernel32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto fn=k32?reinterpret_cast<Fn>(reinterpret_cast<uintptr_t>(GetProcAddress(k32,api))):nullptr;if(!fn){set_last_error(ERROR_CALL_NOT_IMPLEMENTED);return 0;}
        char path[260]{};const UINT n=fn(path,sizeof(path));if(!n||n>=sizeof(path)){set_last_error(n?122:GetLastError());return 0;}
        const uint32_t out=c.arg(0),cap=c.arg(1);if(!out||cap<=n)return n+1;
        mem.write_bytes(out,path,n+1);return n;
#else
        (void)c;(void)api;set_last_error(120);return 0;
#endif
    };
    reg.add("kernel32.dll","GetSystemDirectoryA",Conv::Stdcall,2,[system_directory_a](Cpu& c)->uint32_t{return system_directory_a(c,"GetSystemDirectoryA");});
    reg.add("kernel32.dll","GetWindowsDirectoryA",Conv::Stdcall,2,[system_directory_a](Cpu& c)->uint32_t{return system_directory_a(c,"GetWindowsDirectoryA");});
    // A LANGID: the low word of what the native call returns (get_lcid reads a DWORD).
    reg.add("kernel32.dll","GetUserDefaultUILanguage",Conv::Stdcall,0,[get_lcid](Cpu& c)->uint32_t{return get_lcid(c,"GetUserDefaultUILanguage")&0xffffu;});
    // Absolute SECURITY_DESCRIPTOR (20 bytes on x86): Revision, Sbz1, Control (WORD), Owner, Group, Sacl, Dacl.
    reg.add("advapi32.dll","InitializeSecurityDescriptor",Conv::Stdcall,2,[this](Cpu& c)->uint32_t {
        if(c.arg(1)!=1){set_last_error(1305);return 0;}  // ERROR_UNKNOWN_REVISION
        if(!c.arg(0)){set_last_error(87);return 0;}
        for(uint32_t i=0;i<20;i+=4)mem.w32(c.arg(0)+i,0);
        mem.w8(c.arg(0),1);
        return 1;
    });
    reg.add("advapi32.dll","SetSecurityDescriptorDacl",Conv::Stdcall,4,[this](Cpu& c)->uint32_t {
        const uint32_t sd=c.arg(0);if(!sd){set_last_error(87);return 0;}
        if(mem.r8(sd)!=1){set_last_error(1305);return 0;}
        uint16_t control=uint16_t(mem.r(sd+2,2));if(control&0x8000u){set_last_error(1338);return 0;}  // SE_SELF_RELATIVE: ERROR_INVALID_SECURITY_DESCR
        if(!c.arg(1)){mem.w(sd+2,control&~0x4u,2);return 1;}  // SE_DACL_PRESENT cleared; the DACL and defaulted flag are ignored
        control=uint16_t((control|0x4u)&~0x8u);if(c.arg(3))control|=0x8u;mem.w(sd+2,control,2);mem.w32(sd+16,c.arg(2));return 1;
    });
    // RegOpenKeyA is RegOpenKeyExA(key, subkey, 0, MAXIMUM_ALLOWED); a NULL or empty subkey hands back the key it was given.
    reg.add("advapi32.dll","RegOpenKeyA",Conv::Stdcall,3,[this,call_route](Cpu& c)->uint32_t {
        const uint32_t key=c.arg(0),subkey=c.arg(1),out=c.arg(2);if(!out)return 87;
        if(subkey&&mem.r8(subkey))return call_route(c,"advapi32.dll","RegOpenKeyExA",{key,subkey,0,0x02000000u,out});
        if(!(key>=0x80000000u&&key<=0x80000003u)&&!registry_handles.count(key)&&!steam_registry_keys.count(key))return 6;
        mem.w32(out,key);return 0;
    });
    // RegEnumKeyA is RegEnumKeyExA with the buffer size in characters and no class or time; a short buffer is ERROR_MORE_DATA.
    reg.add("advapi32.dll","RegEnumKeyA",Conv::Stdcall,4,[this,call_route](Cpu& c)->uint32_t {
        const uint32_t size=heap.alloc(4);mem.w32(size,c.arg(3));
        const uint32_t status=call_route(c,"advapi32.dll","RegEnumKeyExA",{c.arg(0),c.arg(1),c.arg(2),size,0,0,0,0});
        heap.release(size);return status;
    });
    // No drop target is registered for a guest window, so no WM_DROPFILES or HDROP ever reaches the guest: a handle it
    // passes holds no files, and the count query and every index answer 0.
    reg.add("shell32.dll","DragQueryFileA",Conv::Stdcall,4,[](Cpu&)->uint32_t{return 0;});
    // SHGetSpecialFolderLocation resolves the folder through SHGetSpecialFolderPathW and returns a one-item PIDL that carries
    // the path ("XNPD" + UTF-16 text) in a guest heap block CoTaskMemFree releases. SHGetPathFromIDListA reads that item
    // back; any other PIDL names no folder this surface knows and answers FALSE with an empty path.
    reg.add("shell32.dll","SHGetSpecialFolderLocation",Conv::Stdcall,3,[this,call_route](Cpu& c)->uint32_t {
        const uint32_t out=c.arg(2);if(!out)return 0x80070057u;mem.w32(out,0);  // E_INVALIDARG
        const uint32_t buffer=heap.alloc(520);mem.w(buffer,0,2);
        const uint32_t found=call_route(c,"shell32.dll","SHGetSpecialFolderPathW",{0,buffer,c.arg(1),0});
        const std::u16string path=found?wstr(buffer):std::u16string();heap.release(buffer);
        if(path.empty())return 0x80004005u;  // E_FAIL: no folder path for this CSIDL here
        const uint32_t item=uint32_t(6+(path.size()+1)*2),pidl=heap.alloc(item+2);
        mem.w(pidl,item,2);mem.write_bytes(pidl+2,"XNPD",4);
        for(size_t i=0;i<=path.size();++i)mem.w(pidl+6+uint32_t(i*2),i<path.size()?path[i]:0,2);
        mem.w(pidl+item,0,2);mem.w32(out,pidl);return 0;
    });
    reg.add("shell32.dll","SHGetPathFromIDListA",Conv::Stdcall,2,[this](Cpu& c)->uint32_t {
        const uint32_t pidl=c.arg(0),out=c.arg(1);if(!out)return 0;
        const uint32_t item=pidl&&heap.size_of(pidl)?uint32_t(mem.r(pidl,2)):0;
        if(item<8||item+2>heap.size_of(pidl)||mem.r32(pidl+2)!=0x44504E58u){mem.w8(out,0);return 0;}  // "XNPD"
        std::string path;for(uint32_t at=pidl+6;at+1<pidl+item;at+=2){const uint16_t ch=uint16_t(mem.r(at,2));if(!ch)break;path.push_back(char(ch<0x100?ch:'?'));}
        if(path.size()>=260){mem.w8(out,0);return 0;}
        mem.write_bytes(out,path.c_str(),uint32_t(path.size()+1));return 1;
    });
    // CallNtPowerInformation(ProcessorInformation) reports the one processor GetSystemInfo gives the guest, read from the
    // native call where powrprof.dll exists. Other levels, and the off-device host, are STATUS_NOT_IMPLEMENTED.
    reg.add("powrprof.dll","CallNtPowerInformation",Conv::Stdcall,5,[this](Cpu& c)->uint32_t {
        if(c.arg(0)!=11)return 0xC0000002u;
        if(!c.arg(3)||c.arg(4)<24)return 0xC0000023u;  // STATUS_BUFFER_TOO_SMALL: one PROCESSOR_POWER_INFORMATION is 24 bytes
#if defined(_WIN32)
        using Fn=LONG(WINAPI*)(int,PVOID,ULONG,PVOID,ULONG);static HMODULE power=LoadLibraryExW(L"powrprof.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto fn=power?reinterpret_cast<Fn>(reinterpret_cast<uintptr_t>(GetProcAddress(power,"CallNtPowerInformation"))):nullptr;if(!fn)return 0xC0000002u;
        std::vector<uint8_t> info; LONG status = 0;
        for (size_t count = 256; count <= 4096; count *= 2) {
            info.resize(24 * count);
            status = fn(11, nullptr, 0, info.data(), ULONG(info.size()));
            if (status != LONG(0xC0000023u)) break;
        }
        if (status) return uint32_t(status);
        mem.write_bytes(c.arg(3),info.data(),24);mem.w32(c.arg(3),0);return 0;
#else
        return 0xC0000002u;
#endif
    });
    // getaddrinfo answers IPv4 only, from a dotted-quad node or the host's gethostbyname: one addrinfo per address, each in
    // one guest heap block (addrinfo, sockaddr_in, canonical name) that freeaddrinfo releases. A service must be a decimal
    // port: there is no services database here (WSATYPE_NOT_FOUND).
    reg.add("ws2_32.dll","getaddrinfo",Conv::Stdcall,4,[this](Cpu& c)->uint32_t {
        const uint32_t node=c.arg(0),service=c.arg(1),hints=c.arg(2),res=c.arg(3);
        auto fail=[this](uint32_t error){set_last_error(error);return error;};
        if(!res)return fail(11003);  // WSANO_RECOVERY
        mem.w32(res,0);
        if(!host.wsa_startup_count)return fail(10093);  // WSANOTINITIALISED
        const uint32_t flags=hints?mem.r32(hints):0,family=hints?mem.r32(hints+4):0,socktype=hints?mem.r32(hints+8):0,protocol=hints?mem.r32(hints+12):0;
        if(!node&&!service)return fail(11001);  // WSAHOST_NOT_FOUND
        if((flags&2)&&!node)return fail(10022);  // AI_CANONNAME needs a node
        if(family!=0&&family!=2)return fail(10047);  // WSAEAFNOSUPPORT: no IPv6 resolution
        uint32_t port=0;
        if(service){const std::string text=str(service);if(!text.empty()){if(text.size()>5||text.find_first_not_of("0123456789")!=std::string::npos||std::stoul(text)>65535)return fail(10109);port=uint32_t(std::stoul(text));}}
        auto dotted=[](const std::string& text,std::vector<uint8_t>& out)->bool {
            out.clear();size_t at=0;
            for(int part=0;part<4;++part){size_t end=part<3?text.find('.',at):text.size();if(end==std::string::npos||end==at||end-at>3)return false;
                const std::string digits=text.substr(at,end-at);if(digits.find_first_not_of("0123456789")!=std::string::npos||std::stoul(digits)>255)return false;out.push_back(uint8_t(std::stoul(digits)));at=end+1;}
            return true;
        };
        std::vector<std::vector<uint8_t>> addresses;std::string canonical;
        if(!node)addresses.push_back(flags&1?std::vector<uint8_t>{0,0,0,0}:std::vector<uint8_t>{127,0,0,1});  // AI_PASSIVE: INADDR_ANY
        else{
            const std::string name=str(node);std::vector<uint8_t> address;
            if(dotted(name,address)){addresses.push_back(address);canonical=name;}
            else if(flags&4)return fail(11001);  // AI_NUMERICHOST
            else{
                if(!host.socket_call)return fail(11003);
                Host::SocketCall q{};q.kind=Host::SocketCall::Kind::GetHostByName;q.has_addr=true;q.name=name;host.socket_call(q);
                if(!q.supported)return fail(11003);
                if(q.result<0)return fail(q.last_error?q.last_error:11001);
                for(const auto& bytes:q.host_addrs)if(q.host_addrtype==2&&bytes.size()==4)addresses.push_back(bytes);
                if(addresses.empty())return fail(11004);  // WSANO_DATA: no IPv4 address
                canonical=q.name;
            }
        }
        // Without a socket type Windows answers each address once as TCP and once as UDP; a given type keeps its protocol or
        // takes its default (TCP 6, UDP 17, raw 0).
        std::vector<std::pair<uint32_t,uint32_t>> kinds;
        if (socktype == 0) {
            if (protocol == 0) { kinds.push_back({1, 6}); kinds.push_back({2, 17}); }
            else if (protocol == 6) kinds.push_back({1, 6});
            else if (protocol == 17) kinds.push_back({2, 17});
            else return fail(10043);  // WSAEPROTONOSUPPORT
        } else if (socktype == 1 || socktype == 2 || socktype == 3) {
            if ((socktype == 1 && protocol && protocol != 6) || (socktype == 2 && protocol && protocol != 17)) return fail(10043);
            kinds.push_back({socktype, protocol ? protocol : socktype == 1 ? 6u : socktype == 2 ? 17u : 0u});
        } else return fail(10044);  // WSAESOCKTNOSUPPORT
        uint32_t first=0,previous=0;
        for(size_t i=0;i<addresses.size();++i)for(size_t k=0;k<kinds.size();++k){
            const std::string name=i==0&&k==0&&(flags&2)?canonical:std::string();
            const uint32_t block=heap.alloc(uint32_t(48+name.size()+1));const std::vector<uint8_t> zero(48,0);mem.write_bytes(block,zero.data(),48);
            mem.w32(block,0);mem.w32(block+4,2);mem.w32(block+8,kinds[k].first);mem.w32(block+12,kinds[k].second);mem.w32(block+16,16);
            mem.w32(block+20,name.empty()?0:block+48);mem.w32(block+24,block+32);
            mem.w(block+32,2,2);mem.w8(block+34,uint8_t(port>>8));mem.w8(block+35,uint8_t(port));mem.write_bytes(block+36,addresses[i].data(),4);
            if(!name.empty())mem.write_bytes(block+48,name.c_str(),uint32_t(name.size()+1));
            if(previous)mem.w32(previous+28,block);else first=block;
            previous=block;
        }
        mem.w32(res,first);return 0;
    });
    reg.add("ws2_32.dll","freeaddrinfo",Conv::Stdcall,1,[this](Cpu& c)->uint32_t {
        for(uint32_t ai=c.arg(0);ai&&heap.size_of(ai)>=48;){const uint32_t next=mem.r32(ai+28);heap.release(ai);ai=next;}
        return 0;
    });
    register_gdi_advapi_ws2(*this);
    register_owned_win32(*this);
    register_qt_and_misc_routes(*this);
    register_k32_tail(*this);
    register_u32_tail(*this);
    register_dialog_headless(*this);
    register_d3dx_gaps(*this);
    // Keep all route registration inside register_all() so preseed_os_modules
    // snapshots the complete kernel32 export table.
    register_sweep3_routes(*this);
    register_wave4_routes(*this);
    register_msvcrt_ext_routes(*this);
    register_wave5_routes(*this);
    register_msvcrt_ext2_routes(*this);
    register_iocp_desktop_routes(*this);
    register_wave6_routes(*this);
    register_wave6_media_routes(*this);
    register_msvcrt_ext3_routes(*this);
    register_msvcrt_ext4_routes(*this);
    register_wave8_routes(*this);
    register_wave9_routes(*this);
    register_wave10_routes(*this);
    register_wave11_routes(*this);
    register_steam2_routes(*this);
    register_wave12_routes(*this);
    register_wave13_routes(*this);
    register_donor_deps_routes(*this);
    register_wave14_routes(*this);
    register_wave15_routes(*this);
    register_wave16_routes(*this);
    register_ui_shell_routes(*this);
    register_dep_nt_routes(*this);
    register_ddraw_routes(*this);  // overrides wave5/wave9 ddraw.dll stubs with the minimal COM query shim
    register_atl_registrar(*this);
}

}

#include "x86_owned_win32.h"
#include "x86_qt_and_misc_routes.h"
#include "x86_k32_tail.h"
#include "x86_u32_tail.h"
#include "x86_dialog_headless.h"
#include "x86_d3dx_gaps.h"
#include "x86_atl_registrar.h"
#include "x86_sweep3_routes.h"
#include "x86_wave4_routes.h"
#include "x86_msvcrt_ext.h"
#include "x86_wave5_routes.h"
#include "x86_msvcrt_ext2.h"
#include "x86_iocp_desktop.h"
#include "x86_wave6_routes.h"
#include "x86_wave6_media_routes.h"
#include "x86_wave8_routes.h"
#include "x86_wave9_routes.h"
#include "x86_wave10_routes.h"
#include "x86_wave11_routes.h"
#include "x86_steam2_routes.h"
#ifndef X86_DELAY_WAVE12_INCLUDE
#include "x86_wave12_routes.h"
#endif
#include "x86_wave13_routes.h"
#include "x86_donor_deps_routes.h"
#include "x86_wave14_routes.h"
#include "x86_wave15_routes.h"
#include "x86_wave16_routes.h"
#include "x86_ui_shell_routes.h"
#include "x86_dep_nt_routes.h"
#include "x86_ddraw.h"
#ifndef X86_DELAY_EXT3_INCLUDE
#include "x86_msvcrt_ext3.h"
#endif
#if !defined(X86_DELAY_EXT3_INCLUDE) && !defined(X86_DELAY_EXT4_INCLUDE)
#include "x86_msvcrt_ext4.h"
#endif
