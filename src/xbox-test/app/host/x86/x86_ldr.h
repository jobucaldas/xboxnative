// SPDX-License-Identifier: GPL-3.0-or-later
// PEB32.Ldr: PEB_LDR_DATA and one LDR_DATA_TABLE_ENTRY32 per module, linked in
// the three module lists a guest walks from fs:[0x30] -> PEB+0x0C. Games and
// protectors read these lists to find kernel32, enumerate their own modules or
// resolve exports without calling GetModuleHandle.
//
// The loader's module tables (Guest::dlls, dll_order, os_modules) stay the
// source of truth; sync() rebuilds the guest-visible lists from a snapshot of
// them, so the lists can never drift from what LoadLibrary/FreeLibrary did.
// Entries live at stable addresses: a module keeps its slot until it is
// removed, so a guest holding an entry pointer sees it survive unrelated loads.
//
// Layouts follow Wine's include/winternl.h (PEB_LDR_DATA, LDR_DATA_TABLE_ENTRY)
// as 32-bit images see them; fields past the ones listed below stay zero.
//   PEB_LDR_DATA32            0x00 Length (0x30)  0x04 Initialized  0x08 SsHandle
//                             0x0C InLoadOrderModuleList  0x14 InMemoryOrderModuleList
//                             0x1C InInitializationOrderModuleList  0x24 EntryInProgress
//   LDR_DATA_TABLE_ENTRY32    0x00 InLoadOrderLinks  0x08 InMemoryOrderLinks
//                             0x10 InInitializationOrderLinks  0x18 DllBase  0x1C EntryPoint
//                             0x20 SizeOfImage  0x24 FullDllName  0x2C BaseDllName
//                             0x34 Flags  0x38 LoadCount(u16)  0x3A TlsIndex(u16)
//                             0x3C HashLinks  0x44 TimeDateStamp
#pragma once
#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>
#include "x86_mem.h"
namespace x86 {
// 256 KiB below the harness's iob page (0x7FFD0000) and the TEB/PEB, far above
// every arena the guest allocator and the DLL loader use.
constexpr uint32_t LDR_ADDR = 0x7FF80000, LDR_REGION_SIZE = 0x40000;
constexpr uint32_t LDR_ENTRY_STRIDE = 0x600, LDR_FIRST_ENTRY = LDR_ADDR + 0x100;
constexpr uint32_t LDR_MAX_MODULES = (LDR_REGION_SIZE - 0x100) / LDR_ENTRY_STRIDE;
// Per entry: the 0x100-byte header, then BaseDllName (0x100 bytes), then FullDllName (0x400 bytes).
constexpr uint32_t LDR_BASE_NAME_OFFSET = 0x100, LDR_BASE_NAME_BYTES = 0x100;
constexpr uint32_t LDR_FULL_NAME_OFFSET = 0x200, LDR_FULL_NAME_BYTES = 0x400;
constexpr uint32_t LDR_LOAD_ORDER_HEAD = LDR_ADDR + 0x0C, LDR_MEMORY_ORDER_HEAD = LDR_ADDR + 0x14,
                   LDR_INIT_ORDER_HEAD = LDR_ADDR + 0x1C;
// LDR_DATA_TABLE_ENTRY32.Flags bits the loader sets on a mapped, attached module.
constexpr uint32_t LDRP_IMAGE_DLL = 0x4, LDRP_ENTRY_PROCESSED = 0x4000, LDRP_PROCESS_ATTACH_CALLED = 0x80000;
struct LdrModule {
    std::u16string base_name, full_name;  // UTF-16 code units; a name longer than its buffer is truncated
    uint32_t base = 0, size = 0, entry = 0;
    uint32_t flags = 0;
    uint16_t load_count = 1;
    // Position in InInitializationOrderModuleList (sorted ascending); negative =
    // not listed there, as for the executable.
    int init_rank = 0;
};
class Ldr {
public:
    // Maps the region and writes an empty PEB_LDR_DATA (all three lists empty).
    // Returns the address to store in PEB+0x0C.
    static uint32_t map(Memory& mem) {
        if (!mem.free_range(LDR_ADDR, LDR_REGION_SIZE)) throw std::runtime_error("PE32 Ldr region is not free");
        mem.map(LDR_ADDR, LDR_REGION_SIZE, PROT_R | PROT_W);
        write_header(mem, {}, {}, {});
        return LDR_ADDR;
    }
    // Rebuilds PEB_LDR_DATA and every entry from `modules`, given in load order
    // (the executable first; an importer precedes the DLLs it pulled in, as the
    // Windows loader maps it first). InMemoryOrder equals load order, as it does
    // for a process whose modules are never rebased after loading.
    // InInitializationOrder holds the modules with a non-negative init_rank,
    // sorted by it: dependencies precede their importers, the order DllMain runs.
    void sync(Memory& mem, const std::vector<LdrModule>& modules) {
        if (modules.size() > LDR_MAX_MODULES) throw std::runtime_error("PE32 Ldr table is full");
        // Slots of modules that are gone are released first, so a freed slot is
        // reused instead of growing the table across load/free cycles.
        std::set<uint32_t> present;
        for (const auto& module : modules) present.insert(module.base);
        for (auto it = slot_by_base.begin(); it != slot_by_base.end();) {
            if (present.count(it->first)) ++it; else it = slot_by_base.erase(it);
        }
        std::vector<uint32_t> load_nodes;
        std::vector<std::pair<int, uint32_t>> ranked;
        for (const auto& module : modules) {
            uint32_t entry = entry_address(slot_for(module.base));
            write_entry(mem, entry, module);
            load_nodes.push_back(entry);
            if (module.init_rank >= 0) ranked.push_back({module.init_rank, entry});
        }
        std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        std::vector<uint32_t> init_nodes;
        for (const auto& item : ranked) init_nodes.push_back(item.second);
        write_header(mem, load_nodes, load_nodes, init_nodes);
    }
    // The entry address of a module base, or 0 when it is not listed.
    uint32_t entry_of(uint32_t base) const {
        auto it = slot_by_base.find(base);
        return it == slot_by_base.end() ? 0 : entry_address(it->second);
    }
private:
    std::map<uint32_t, uint32_t> slot_by_base;
    static uint32_t entry_address(uint32_t slot) { return LDR_FIRST_ENTRY + slot * LDR_ENTRY_STRIDE; }
    uint32_t slot_for(uint32_t base) {
        auto it = slot_by_base.find(base);
        if (it != slot_by_base.end()) return it->second;
        std::set<uint32_t> used;
        for (const auto& kv : slot_by_base) used.insert(kv.second);
        uint32_t slot = 0;
        while (used.count(slot)) ++slot;
        slot_by_base[base] = slot;
        return slot;
    }
    // Writes one circular doubly linked list. `link_offset` is the offset of the
    // LIST_ENTRY inside each entry: the PEB list holds pointers to those fields.
    static void write_list(Memory& mem, uint32_t head, const std::vector<uint32_t>& nodes, uint32_t link_offset) {
        if (nodes.empty()) { mem.w32(head, head); mem.w32(head + 4, head); return; }
        for (size_t i = 0; i < nodes.size(); ++i) {
            uint32_t link = nodes[i] + link_offset;
            uint32_t next = i + 1 < nodes.size() ? nodes[i + 1] + link_offset : head;
            uint32_t prev = i ? nodes[i - 1] + link_offset : head;
            mem.w32(link, next); mem.w32(link + 4, prev);
        }
        mem.w32(head, nodes.front() + link_offset); mem.w32(head + 4, nodes.back() + link_offset);
    }
    static void write_header(Memory& mem, const std::vector<uint32_t>& load, const std::vector<uint32_t>& memory,
                      const std::vector<uint32_t>& init) {
        mem.w32(LDR_ADDR + 0x00, 0x30);  // Length
        mem.w32(LDR_ADDR + 0x04, 1);     // Initialized
        write_list(mem, LDR_LOAD_ORDER_HEAD, load, 0x00);
        write_list(mem, LDR_MEMORY_ORDER_HEAD, memory, 0x08);
        write_list(mem, LDR_INIT_ORDER_HEAD, init, 0x10);
    }
    // UNICODE_STRING32 at `field` over a buffer at `buffer` of `capacity` bytes;
    // Length is bytes without the terminator, MaximumLength includes it.
    static void write_string(Memory& mem, uint32_t field, uint32_t buffer, uint32_t capacity, const std::u16string& text) {
        uint32_t chars = uint32_t(std::min<size_t>(text.size(), capacity / 2 - 1));
        for (uint32_t i = 0; i < chars; ++i) mem.w(buffer + i * 2, text[i], 2);
        mem.w(buffer + chars * 2, 0, 2);
        mem.w(field, chars * 2, 2); mem.w(field + 2, chars * 2 + 2, 2); mem.w32(field + 4, buffer);
    }
    static void write_entry(Memory& mem, uint32_t entry, const LdrModule& module) {
        for (uint32_t offset = 0; offset < LDR_BASE_NAME_OFFSET; offset += 4) mem.w32(entry + offset, 0);
        mem.w32(entry + 0x18, module.base);
        mem.w32(entry + 0x1C, module.entry);
        mem.w32(entry + 0x20, module.size);
        write_string(mem, entry + 0x24, entry + LDR_FULL_NAME_OFFSET, LDR_FULL_NAME_BYTES, module.full_name);
        write_string(mem, entry + 0x2C, entry + LDR_BASE_NAME_OFFSET, LDR_BASE_NAME_BYTES, module.base_name);
        mem.w32(entry + 0x34, module.flags);
        mem.w(entry + 0x38, module.load_count, 2);
        mem.w32(entry + 0x3C, entry + 0x3C); mem.w32(entry + 0x40, entry + 0x3C);  // HashLinks: empty, self-linked
    }
};
}
