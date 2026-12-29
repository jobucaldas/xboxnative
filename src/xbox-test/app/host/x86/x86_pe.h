// SPDX-License-Identifier: GPL-3.0-or-later
// PE32 -> guest address space: maps a relocated image (via the existing, bounds
// checked wxl::Pe32 mapper) at its ImageBase, applies per-section protections,
// binds the IAT to host thunk stubs from an explicit allowlist, and builds the
// minimal TEB32/PEB32 + stack a CRT-free entry point needs. Imports outside the
// allowlist are bound to stubs that Fault when *called* (never silently stubbed).
#pragma once
#include <atomic>
#include <map>
#include <tuple>
#include "../../gap_summary.h"
#include "../wxl_pe32.h"
#include "x86_cpu.h"
#include "x86_ldr.h"
#include "x86_steam.h"
#include "apiset.h"
namespace x86 {
// Guest layout (all fixed, outside every ImageBase a normal exe uses).
constexpr uint32_t STACK_TOP = 0x00300000, STACK_SIZE = 0x00100000, STACK_RESERVE_CAP = 0x00200000;
constexpr uint32_t TEB_ADDR = 0x7FFDE000, PEB_ADDR = 0x7FFDF000;
struct Registry {  // (lowercase dll, lowercase symbol) -> thunk definition
    // Symbol keys are stored lowercase: Windows' loader matches export names
    // case-insensitively, and a guest forward string ("kernel32.Sleep") is
    // lowercased by read_exports before the lookup. The thunk keeps the
    // canonical SDK casing for fault labels ("kernel32!Sleep").
    std::map<std::pair<std::string, std::string>, Thunk> map;
    // Data imports: (lowercase dll, lowercase symbol) -> guest address of the variable.
    // A data import's IAT slot holds the variable's guest address, not a thunk
    // (msvcrt's __initenv/__mb_cur_max/_iob are imported as data by mingw's
    // CRT startup; reading them is a plain memory load).
    std::map<std::pair<std::string, std::string>, uint32_t> data;
    std::map<std::pair<std::string, uint16_t>, std::string> ordinals;
    static std::string key_sym(const std::string& name) {
        std::string l = name; for (auto& ch : l) ch = char(std::tolower((unsigned char)ch));
        return l;
    }
    void add(const std::string& dll, const std::string& name, Conv conv, unsigned argc, std::function<uint32_t(Cpu&)> fn) {
        map[{dll, key_sym(name)}] = Thunk{dll, name, conv, argc, std::move(fn)};
    }
    void add_data(const std::string& dll, const std::string& name, uint32_t addr) {
        data[{dll, key_sym(name)}] = addr;
    }
    void add_ordinal(const std::string& dll, uint16_t ordinal, const std::string& name) {
        ordinals[{dll, ordinal}] = key_sym(name);
    }
};
struct Image {
    uint32_t base = 0, size = 0, entry = 0, stack_reserve = 0, stack_commit = 0;
    // The entry point as an RVA: `entry` is absolute (base + RVA), so a DLL
    // whose AddressOfEntryPoint is 0 would still show a nonzero `entry` (the
    // image base) and look like it has code to run. Everything that decides
    // "does this module have an entry point" must test the RVA (Bugbot
    // 4559749424); only the call itself uses the absolute address.
    uint32_t entry_rva = 0;
    unsigned relocations = 0, imports = 0, bound = 0;
    std::vector<std::string> unresolved;
    std::vector<std::tuple<std::string, std::string, gap_summary::Outcome>> gap_imports;
    // Implicit TLS (IMAGE_DIRECTORY_ENTRY_TLS): the fields are absolute VAs as
    // they stand after relocation, since they are read from the mapped image.
    struct Tls {
        bool present = false;
        uint32_t start = 0, end = 0, index_ptr = 0, callbacks = 0, zero_fill = 0;
    } tls;
    bool is_dll = false;  // IMAGE_FILE_DLL in the file header: only such an image has a DllMain to call
    uint32_t zero_exec_pages = 0;  // full 4 KiB pages of executable sections whose file bytes are all zero
    uint16_t dll_characteristics = 0;  // optional header DllCharacteristics (0x0100 = NX_COMPAT)
    // FirstThunk entries as the file held them, keyed by their RVA, for import
    // descriptors with OriginalFirstThunk == 0. load_pe32 overwrites those slots
    // with thunk stubs, and load_dll's guest-DLL rebind still needs the names.
    std::map<uint32_t, uint32_t> unbound_thunks;
    // Export table of a mapped image (guest addresses): name/ordinal -> RVA.
    // Filled from the PE's export directory so GetProcAddress can serve guest
    // modules without a second copy of the file.
    std::map<std::string, uint32_t> exports;          // lowercase name -> RVA
    std::map<std::string, std::string> forwarded;     // lowercase name -> "dll.symbol"
    std::vector<std::pair<uint32_t, uint32_t>> ordinals;  // ordinal -> RVA
    std::map<uint32_t, std::string> forwarded_by_ord;     // ordinal -> "dll.symbol"
    uint32_t ordinal_base = 0;
    // TLS callbacks (absolute guest addresses), run with DLL_PROCESS_ATTACH
    // before the entry point, as the Windows loader does.
    std::vector<uint32_t> tls_callbacks;
};
// stdcall argument bytes of an unresolved import are unknown; the stub faults before returning.
inline uint32_t u32(const std::vector<uint8_t>& b, size_t p) { return wxl::Pe32::read(b, p); }
inline uint32_t u32(const std::vector<uint8_t>& b, size_t p, unsigned n) { return wxl::Pe32::read(b, p, n); }
// NUL-terminated string at offset `p` of a flat PE image (RVA == index).
inline std::string pe_str(const std::vector<uint8_t>& b, size_t p) {
    if (p >= b.size()) throw std::runtime_error("PE32 string bounds");
    size_t e = p; while (e < b.size() && b[e]) ++e;
    if (e >= b.size()) throw std::runtime_error("PE32 unterminated string");
    return std::string(b.begin() + p, b.begin() + e);
}
// Reads the export directory of a mapped image. `bytes` is the flat image
// (RVA == index); every export address is an RVA, rebased by the caller.
inline void read_exports(Image& img, const std::vector<uint8_t>& bytes) {
    size_t nt = u32(bytes, 0x3c), opt = nt + 24;
    uint32_t exp_rva = u32(bytes, opt + 96 + 0);  // data directory 0: export table
    if (!exp_rva) return;
    // The forwarder test's range is the export directory's own Size
    // (IMAGE_DATA_DIRECTORY[0].Size), not a guessed 64 KiB: a small DLL whose
    // code sits right after the export table would have a real function RVA
    // inside [exp_rva, exp_rva+0x10000) and be misread as ASCII (Bugbot
    // 4560048276). Windows' LdrGetProcedureAddress test is exactly
    // "RVA within the directory's bounds".
    uint32_t exp_size = u32(bytes, opt + 96 + 4);
    auto is_forwarder = [&](uint32_t fn_rva) {
        return exp_size && fn_rva >= exp_rva && fn_rva - exp_rva < exp_size;
    };
    img.ordinal_base = u32(bytes, exp_rva + 16);
    uint32_t n_names = u32(bytes, exp_rva + 24), n_funcs = u32(bytes, exp_rva + 20);
    uint32_t names_rva = u32(bytes, exp_rva + 32), funcs_rva = u32(bytes, exp_rva + 28), ords_rva = u32(bytes, exp_rva + 36);
    for (uint32_t i = 0; i < n_names; ++i) {
        uint32_t name_rva = u32(bytes, names_rva + i * 4);
        if (!name_rva) continue;
        std::string name = pe_str(bytes, name_rva);
        // Import lookups lowercase the symbol, so exports are keyed the same
        // way (Windows' own loader matches export names case-insensitively).
        for (auto& ch : name) if (ch >= 'A' && ch <= 'Z') ch += 32;
        uint32_t idx = u32(bytes, ords_rva + i * 2, 2);
        uint32_t fn_rva = u32(bytes, funcs_rva + idx * 4);
        // A forwarded export (RVA inside the export directory) is recorded as-is:
        // the caller resolves the "dll.symbol" string form, as Windows answers.
        if (is_forwarder(fn_rva)) {
            std::string fwd = pe_str(bytes, fn_rva);
            for (auto& ch : fwd) if (ch >= 'A' && ch <= 'Z') ch += 32;
            img.exports[name] = 0;  // marker: forwarded; the name string is kept below
            img.forwarded[name] = fwd;
        } else img.exports[name] = fn_rva;
    }
    for (uint32_t i = 0; i < n_funcs; ++i) {
        uint32_t fn_rva = u32(bytes, funcs_rva + i * 4);
        // A forwarder RVA (inside the export directory) is kept as its string:
        // ordinal lookups must resolve it like name lookups do, never rebase an
        // RVA that is really ASCII text (Bugbot 4559267308).
        if (is_forwarder(fn_rva)) {
            // Lowercase the string exactly like a named forward: an ordinal
            // lookup and a name lookup of the same export must fold the same
            // way, or a mixed-case forward ("DLL-B.value") resolves by name
            // and dead-ends by ordinal (Bugbot 4559749448).
            std::string fwd = pe_str(bytes, fn_rva);
            for (auto& ch : fwd) if (ch >= 'A' && ch <= 'Z') ch += 32;
            img.forwarded_by_ord[img.ordinal_base + i] = fwd;
        }
        img.ordinals.push_back({img.ordinal_base + i, fn_rva});
    }
}
inline Image load_pe32(Memory& mem, ThunkTable& table, const Registry& reg, const std::vector<uint8_t>& file, uint32_t load_base = 0) {
    if (file.size() < 0x40) throw std::runtime_error("PE32 truncated");
    size_t nt = u32(file, 0x3c), opt = nt + 24;
    uint32_t optional_size = u32(file, nt + 20, 2);
    if (optional_size >= 96 + 15 * 8 && u32(file, opt + 92) > 14 &&
        (u32(file, opt + 96 + 14 * 8) || u32(file, opt + 96 + 14 * 8 + 4)))
        throw std::runtime_error("managed (CLR) image: needs a .NET runtime host");
    uint32_t preferred = u32(file, opt + 28);
    wxl::Pe32 pe; pe.map(file, load_base ? load_base : preferred);
    Image img; img.base = pe.logical; img.size = uint32_t(pe.bytes.size()); img.entry_rva = pe.entry; img.entry = pe.logical + pe.entry; img.relocations = pe.relocations;
    img.is_dll = (u32(file, nt + 22, 2) & 0x2000u) != 0;  // IMAGE_FILE_DLL
    if (wxl::Pe32::read(pe.bytes, nt + 20, 2) >= 72) img.dll_characteristics = uint16_t(wxl::Pe32::read(pe.bytes, opt + 70, 2));
    if(optional_size>=80){img.stack_reserve=u32(file,opt+72);img.stack_commit=u32(file,opt+76);}
    // Sections: headers R; each section gets its own page protections.
    mem.map(img.base, img.size, PROT_R | PROT_W);
    mem.write_bytes(img.base, pe.bytes.data(), img.size);
    // Bind imports while the whole image is still writable.
    uint32_t imp = u32(pe.bytes, nt + 24 + 96 + 8);
    if (imp) for (size_t d = imp;; d += 20) {
        uint32_t name = u32(pe.bytes, d + 12);
        if (!name) break;
        std::string dll = pe.string(name); for (auto& c : dll) if (c >= 'A' && c <= 'Z') c += 32;
        size_t src = u32(pe.bytes, d), dst = u32(pe.bytes, d + 16); const bool snapshot = !src || src == dst; if (!src) src = dst;
        for (unsigned j = 0;; ++j) {
            uint32_t t = u32(pe.bytes, src + size_t(j) * 4); if (!t) break;
            if (snapshot) img.unbound_thunks[uint32_t(dst + size_t(j) * 4)] = t;  // the bind below overwrites this slot
            const bool by_ordinal = (t & 0x80000000u) != 0;
            const uint16_t ordinal = uint16_t(t & 65535);
            std::string sym = by_ordinal ? "#" + std::to_string(ordinal) : pe.string(t + 2);
            ++img.imports;
            // The registry keys symbols lowercase (Windows matches export
            // names case-insensitively); the label keeps the import's casing.
            // An API-set contract name binds to the module that serves it (apiset.h);
            // the unresolved label below keeps the name the game imported.
            const std::string served = apiset::served_by(dll, sym);
            auto ordinal_route = by_ordinal ? reg.ordinals.find({served, ordinal}) : reg.ordinals.end();
            const std::string lookup = ordinal_route == reg.ordinals.end() ? sym : ordinal_route->second;
            auto dit = reg.data.find({served, Registry::key_sym(lookup)});
            if (dit != reg.data.end()) { mem.w32(img.base + dst + j * 4, dit->second); ++img.bound; img.gap_imports.emplace_back(dll,sym,gap_summary::Outcome::routed); continue; }
            auto it = reg.map.find({served, Registry::key_sym(lookup)}); uint32_t stub;
            if (it != reg.map.end()) { stub = table.add(it->second); ++img.bound; img.gap_imports.emplace_back(dll,sym,gap_summary::Outcome::routed); }
            else {
                img.unresolved.push_back(dll + "!" + sym);
                img.gap_imports.emplace_back(dll,sym,gap_summary::Outcome::missing);
                std::string label = dll + "!" + sym;
                stub = table.add(Thunk{dll, sym, Conv::Stdcall, 0, [label](Cpu& c) -> uint32_t {
                    throw Fault(FaultKind::UnresolvedImport, c.eip, 0, "call to unresolved import " + label); }});
            }
            mem.w32(img.base + dst + j * 4, stub);
        }
    }
    // Implicit TLS (data directory 9). Parsed after relocation: the directory's
    // fields are absolute VAs and the callbacks array is a VA list, so both must
    // be read from the relocated image. A malformed directory is an error, not a
    // silent skip (a game that ships one expects its TLS to exist).
    {
        uint32_t tls_rva = u32(pe.bytes, nt + 24 + 96 + 9 * 8), tls_sz = u32(pe.bytes, nt + 24 + 96 + 9 * 8 + 4);
        if (tls_rva || tls_sz) {
            if (tls_sz < 24) throw std::runtime_error("PE32 TLS directory shorter than IMAGE_TLS_DIRECTORY32");
            img.tls.present = true;
            img.tls.start = u32(pe.bytes, tls_rva + 0);
            img.tls.end = u32(pe.bytes, tls_rva + 4);
            img.tls.index_ptr = u32(pe.bytes, tls_rva + 8);
            img.tls.callbacks = u32(pe.bytes, tls_rva + 12);
            img.tls.zero_fill = u32(pe.bytes, tls_rva + 16);
            if (img.tls.end < img.tls.start) throw std::runtime_error("PE32 TLS raw data range inverted");
            if (!img.tls.index_ptr) throw std::runtime_error("PE32 TLS directory lacks AddressOfIndex");
        }
    }
    // Section protections (headers stay read-only). Image pages are
    // copy-on-write: Windows maps image sections copy-on-write, so mingw's
    // runtime pseudo-relocator memcpy into .text (and .rdata) promotes the
    // page instead of faulting. PROT_COW gates the promotion; the
    // interpreter's own W^X code pages never carry it.
    size_t ns = wxl::Pe32::read(pe.bytes, nt + 6, 2), secs = opt + wxl::Pe32::read(pe.bytes, nt + 20, 2);
    mem.protect(img.base, img.size, PROT_R | PROT_COW);  // headers and any gap between sections
    for (size_t i = 0; i < ns; ++i) {
        size_t s = secs + 40 * i; uint32_t va = u32(pe.bytes, s + 12), vs = std::max(u32(pe.bytes, s + 8), u32(pe.bytes, s + 16)), ch = u32(pe.bytes, s + 36);
        uint8_t p = PROT_R | PROT_COW | ((ch & 0x80000000u) ? PROT_W : 0) | ((ch & 0x20000000u) ? PROT_X : 0);
        if (ch & 0x20000000u) {  // count full 4 KiB pages of raw bytes that are all zero
            const uint64_t raw = u32(file, s + 20), span = std::min(u32(file, s + 8), u32(file, s + 16));
            for (uint64_t page = 0; (page + 1) * 4096 <= span && raw + (page + 1) * 4096 <= file.size(); ++page) {
                const uint8_t* at = file.data() + raw + page * 4096;
                if (std::all_of(at, at + 4096, [](uint8_t b) { return b == 0; })) ++img.zero_exec_pages;
            }
        }
        if (vs) {
            const uint32_t section_start = (img.base + va) & ~(Memory::PAGE - 1);
            const uint64_t section_end = (uint64_t(img.base) + va + vs + Memory::PAGE - 1) & ~uint64_t(Memory::PAGE - 1);
            mem.protect(section_start, uint32_t(section_end - section_start), p);
        }
    }
    // TLS directory (data dir 9): the callback list a static CRT (mingw's
    // mcfgthread) initializes its globals from. The pointer fields inside the
    // directory are absolute VAs (relocated with the image), so each becomes
    // an RVA by subtracting the load base; the callback list is a
    // NUL-terminated array. The index variable is left alone (one thread, so
    // index 0 is never used).
    uint32_t tls_rva = u32(pe.bytes, opt + 96 + 9 * 8);
    if (tls_rva) {
        uint32_t cb_va = u32(pe.bytes, tls_rva + 12);
        if (cb_va >= img.base && cb_va < img.base + img.size)  // a null/odd list is skipped
            for (uint32_t i = 0; i < 64; ++i) {
                uint32_t fn = u32(pe.bytes, cb_va - img.base + i * 4);
                if (!fn) break;
                if (fn < img.base || fn >= img.base + img.size) break;  // malformed list
                img.tls_callbacks.push_back(fn);
            }
    }
    return img;
}
// DLL search: the host supplies the bytes for a guest LoadLibrary by module
// file name. Returning an empty vector reports "module not found" to the
// guest (ERROR_MOD_NOT_FOUND), matching Windows' loader.
using DllSource = std::function<std::vector<uint8_t>(const std::string&)>;
using DllReader = std::function<std::vector<uint8_t>(const std::string&)>;
using DllOriginLogger = std::function<void(const std::string&, const char*)>;
using DllLoadObserver = std::function<void(const std::string&, const std::vector<std::string>&)>;
inline DllSource make_steam_dll_source(const DllReader& game, const DllReader& staged,
                                      const DllSource& fallback, bool owned, bool steamstub) {
    return [game,staged,fallback,owned,steamstub](const std::string& name) {
        if(name=="steam_api.dll") {
            if(owned&&!steamstub) { auto bytes=staged?staged(name):std::vector<uint8_t>{}; if(!bytes.empty())return bytes; }
            return game?game(name):std::vector<uint8_t>{};
        }
        if(name=="steamclient.dll") {
            if(owned)return staged?staged(name):std::vector<uint8_t>{};   // empty unless the launcher staged one
            return std::vector<uint8_t>{};
        }
        return fallback?fallback(name):std::vector<uint8_t>{};
    };
}
inline bool is_vc110_vc120_dll(const std::string& name) {
    std::string lower=name; for(auto& c:lower)if(c>='A'&&c<='Z')c+=32;
    return lower=="msvcr110.dll"||lower=="msvcp110.dll"||lower=="msvcr120.dll"||lower=="msvcp120.dll";
}
// The VC++ 2005 runtime (msvcr80, msvcp80) as Wine's i386 donors.
inline bool is_vc80_dll(const std::string& name) {
    std::string lower=name; for(auto& c:lower)if(c>='A'&&c<='Z')c+=32;
    return lower=="msvcr80.dll"||lower=="msvcp80.dll";
}
// The VC++ 2008 runtime (msvcr90, msvcp90) as Wine's i386 donors.
inline bool is_vc90_dll(const std::string& name) {
    std::string lower=name; for(auto& c:lower)if(c>='A'&&c<='Z')c+=32;
    return lower=="msvcr90.dll"||lower=="msvcp90.dll";
}
// The VC++ 2010 runtime (msvcr100, msvcp100) as Wine's i386 donors.
inline bool is_vc100_dll(const std::string& name) {
    std::string lower=name; for(auto& c:lower)if(c>='A'&&c<='Z')c+=32;
    return lower=="msvcr100.dll"||lower=="msvcp100.dll";
}
// The VC++ 2015+ runtime (vcruntime140, msvcp140, concrt140) as Wine's i386 donors. The
// api-ms-win-crt-*-l1-1-0 contract names are not files; they map to ucrtbase (apiset.h).
// vcruntime140_1 is x64-only (no i386 build in Wine 10), so it is not a donor here.
inline bool is_vc2015_dll(const std::string& name) {
    std::string lower=name; for(auto& c:lower)if(c>='A'&&c<='Z')c+=32;
    return lower=="vcruntime140.dll"||lower=="msvcp140.dll"||lower=="concrt140.dll";
}
// Modules served from the runtime/x86 donor directory: VC++ 80/90/100/110/120/2015+, Wine's version.dll and cabinet.dll.
inline bool is_x86_runtime_dll(const std::string& name) {
    std::string lower=name; for(auto& c:lower)if(c>='A'&&c<='Z')c+=32;
    return is_vc80_dll(lower)||is_vc90_dll(lower)||is_vc100_dll(lower)||is_vc110_vc120_dll(lower)||is_vc2015_dll(lower)||lower=="version.dll"||lower=="cabinet.dll"||lower=="msvcp60.dll";
}
inline DllSource make_vc110_vc120_source(const DllReader& game, const DllReader& runtime,
                                         const DllOriginLogger& log = nullptr) {
    return [game,runtime,log](const std::string& name) {
        if(!is_x86_runtime_dll(name))return std::vector<uint8_t>{};
        auto bytes=game?game(name):std::vector<uint8_t>{};
        const char* origin="game dir";
        if(bytes.empty()) { bytes=runtime?runtime(name):std::vector<uint8_t>{}; origin="runtime"; }
        if(!bytes.empty()&&log)log(name,origin);
        return bytes;
    };
}
inline bool is_d3dx9_dll(const std::string& name) {
    std::string lower=name; for(auto& c:lower)if(c>='A'&&c<='Z')c+=32;
    if(lower.size()!=12||lower.rfind("d3dx9_",0)!=0||lower.substr(8)!=".dll")return false;
    unsigned version=unsigned(lower[6]-'0')*10u+unsigned(lower[7]-'0');
    return version>=24&&version<=43;
}
inline bool is_d3dx9_donor_dll(const std::string& name) {
    std::string lower=name; for(auto& c:lower)if(c>='A'&&c<='Z')c+=32;
    return is_d3dx9_dll(lower)||lower=="d3dcompiler_47.dll"||lower=="d3dxof.dll"||lower=="ucrtbase.dll"||lower=="windowscodecs.dll";
}
// Windows system modules the host serves itself; an app-local copy never shadows them.
inline bool is_host_served_system_dll(const std::string& lower) {
    static const char* const kSystemDlls[]={
        "advapi32.dll","avrt.dll","bcrypt.dll","cfgmgr32.dll","comctl32.dll","comdlg32.dll",
        "crypt32.dll","d3d10.dll","d3d10_1.dll","d3d10core.dll","d3d11.dll","d3d12.dll",
        "d3d9.dll","dbghelp.dll","dinput8.dll","dsound.dll","dwmapi.dll","dxgi.dll",
        "gdi32.dll","glu32.dll","hid.dll","imm32.dll","iphlpapi.dll","kernel32.dll",
        "kernelbase.dll","mpr.dll","msvcrt.dll","netapi32.dll","ntdll.dll","ole32.dll",
        "oleaut32.dll","opengl32.dll","psapi.dll","rpcrt4.dll","secur32.dll","setupapi.dll",
        "shcore.dll","shell32.dll","shlwapi.dll","ucrtbase.dll","user32.dll","usp10.dll",
        "version.dll","winhttp.dll","wininet.dll","winmm.dll","wldap32.dll","ws2_32.dll",
        "wsock32.dll","wtsapi32.dll","xinput1_3.dll","xinput1_4.dll","xinput9_1_0.dll",
    };
    for(const char* sys:kSystemDlls) if(lower==sys) return true;
    return false;
}
// File names an app-local directory may never supply (API sets, Steam, donors, host-served system modules).
inline bool is_app_local_dll_blocked(const std::string& leaf) {
    std::string lower=leaf; for(auto& c:lower)if(c>='A'&&c<='Z')c+=32;
    return lower.rfind("api-ms-win-",0)==0||lower.rfind("ext-ms-win-",0)==0||lower=="steam_api.dll"||
           lower.rfind("steamclient",0)==0||is_x86_runtime_dll(lower)||is_d3dx9_donor_dll(lower)||
           is_host_served_system_dll(lower);
}
// One file or directory name the Windows loader keeps as written: no trailing dot or
// space (the loader strips them, so "x.dll " would name "x.dll"), no forbidden or
// non-ASCII character, and no reserved device name. The device test drops trailing
// spaces before the first dot, so "nul .dll" is NUL too.
inline bool is_safe_dll_component(const std::string& part) {
    if (part.empty()||part==".."||part.back()=='.'||part.back()==' ') return false;
    for (unsigned char c:part) if (c<0x20||c>=0x7f||std::string("<>\"|?*:").find(char(c))!=std::string::npos) return false;
    std::string stem=part.substr(0,part.find('.'));
    while (!stem.empty()&&stem.back()==' ') stem.pop_back();
    for (auto& c:stem) if (c>='A'&&c<='Z') c+=32;
    if (stem=="con"||stem=="prn"||stem=="aux"||stem=="nul"||stem=="conin$"||stem=="conout$"||
        ((stem.rfind("com",0)==0||stem.rfind("lpt",0)==0)&&stem.size()==4&&stem[3]>='1'&&stem[3]<='9')) return false;
    return true;
}
// How a guest LoadLibrary/GetModuleHandle name relates to the app root.
//   Bare     a plain file name (or a path whose only part is the file): looked up by file name.
//   Nested   a path under the app root; `key` is its lowercase '/'-separated relative form ("platforms/qwindows.dll").
//   External an absolute path outside the app root: looked up by file name only, as before.
//   Rejected traversal, UNC/device, drive-relative, stream (':'), reserved or unsafe components.
struct DllPath { enum Kind { Bare, Nested, External, Rejected } kind; std::string key; };
inline DllPath classify_dll_path(const std::string& requested, const std::string& app_root) {
    const DllPath rejected{DllPath::Rejected,{}};
    if (requested.find_first_of("\\/")==std::string::npos) {
        if (requested.find(':')!=std::string::npos) return rejected;
        if (!requested.empty()&&!is_safe_dll_component(requested)) return rejected;  // "" stays a plain not-found
        return {DllPath::Bare,{}};
    }
    auto norm=[](std::string s){ for(auto& c:s){ if(c=='/')c='\\'; else if(c>='A'&&c<='Z')c+=32; } return s; };
    std::string s=norm(requested), rest=s;
    if (s.rfind("\\\\",0)==0) return rejected;  // UNC and \\?\ device paths
    if (s.size()>=2&&s[1]==':') {
        if (s.size()<3||s[2]!='\\'||s[0]<'a'||s[0]>'z') return rejected;  // drive-relative or malformed
        std::string root=norm(app_root); while(!root.empty()&&root.back()=='\\')root.pop_back();
        if (root.empty()||s.compare(0,root.size(),root)!=0||s.size()<=root.size()||s[root.size()]!='\\')
            return {DllPath::External,{}};
        rest=s.substr(root.size()+1);
    } else if (s[0]=='\\') return rejected;  // rooted without a drive
    if (rest.empty()||rest.back()=='\\') return rejected;  // names a directory
    std::vector<std::string> parts;
    for (size_t at=0;at<=rest.size();) {
        size_t end=rest.find('\\',at); if(end==std::string::npos)end=rest.size();
        std::string part=rest.substr(at,end-at); at=end+1;
        if (part.empty()||part==".") continue;
        if (!is_safe_dll_component(part)) return rejected;
        parts.push_back(part);
    }
    if (parts.empty()) return rejected;
    if (parts.size()==1) return {DllPath::Bare,{}};
    if (parts.back().find('.')==std::string::npos) parts.back()+=".dll";
    std::string key;
    for (const auto& part:parts) key+=(key.empty()?"":"/")+part;
    return {DllPath::Nested,key};
}
// The app-root-relative path ('/'-separated, lowercase) a host may read for a DLL
// request, or empty when the request or its file name is not allowed app-local.
inline std::string app_local_dll_path(const std::string& name) {
    DllPath path=classify_dll_path(name,{});
    std::string rel;
    if (path.kind==DllPath::Nested) rel=path.key;
    else if (path.kind==DllPath::Bare&&name.find_first_of("\\/:")==std::string::npos&&name.find("..")==std::string::npos) rel=name;
    if (rel.empty()) return {};
    for(auto& c:rel)if(c>='A'&&c<='Z')c+=32;
    return is_app_local_dll_blocked(rel.substr(rel.rfind('/')==std::string::npos?0:rel.rfind('/')+1))?std::string():rel;
}
// The lowercase '/'-separated key of an absolute DLL path outside the app root ("c:/temp/mrt1.tmp/foo.dll"), or
// empty when a component is unsafe: "..", "." and empty parts (a double or trailing separator), ':' or a control
// character, a reserved device name, a UNC or device prefix, or a drive-relative form. A file name without an
// extension gets ".dll", as a nested path does.
inline std::string external_dll_key(const std::string& requested) {
    std::string s = requested;
    for (auto& c : s) if (c == '/') c = '\\';
    const bool drive = s.size() >= 4 && ((s[0] >= 'a' && s[0] <= 'z') || (s[0] >= 'A' && s[0] <= 'Z')) && s[1] == ':' && s[2] == '\\';
    if (!drive) return {};
    std::vector<std::string> parts;
    for (size_t at = 3;;) {
        size_t end = s.find('\\', at);
        if (end == std::string::npos) end = s.size();
        std::string part = s.substr(at, end - at);
        if (!is_safe_dll_component(part)) return {};
        parts.push_back(part);
        if (end == s.size()) break;
        at = end + 1;
    }
    if (parts.back().find('.') == std::string::npos) parts.back() += ".dll";
    std::string key(1, char(s[0] >= 'A' && s[0] <= 'Z' ? s[0] + 32 : s[0]));
    key += ':';
    for (auto& part : parts) {
        for (auto& c : part) if (c >= 'A' && c <= 'Z') c += 32;
        key += "/" + part;
    }
    return key;
}
// An allowed folder ("C:\Users\me\AppData\Local\Temp") as the lowercase '/'-separated form external_dll_key uses; empty for a drive root.
inline std::string external_dir_key(const std::string& dir) {
    std::string key = dir;
    for (auto& c : key) { if (c == '\\') c = '/'; else if (c >= 'A' && c <= 'Z') c += 32; }
    while (!key.empty() && key.back() == '/') key.pop_back();
    return key.size() > 3 ? key : std::string();
}
// True when a validated external key lies inside the allowed folder (a component boundary, not a string prefix).
inline bool external_dll_under(const std::string& key, const std::string& dir_key) {
    return !dir_key.empty() && key.size() > dir_key.size() && key.compare(0, dir_key.size(), dir_key) == 0 && key[dir_key.size()] == '/';
}
inline DllSource make_d3dx9_source(const DllReader& game, const DllReader& runtime,
                                   const DllSource& fallback, const DllOriginLogger& log = nullptr) {
    return [game,runtime,fallback,log](const std::string& name) {
        if(!is_d3dx9_donor_dll(name))return fallback?fallback(name):std::vector<uint8_t>{};
        auto bytes=game?game(name):std::vector<uint8_t>{};
        const char* origin="game dir";
        if(bytes.empty()) { bytes=runtime?runtime(name):std::vector<uint8_t>{}; origin="runtime"; }
        if(!bytes.empty()&&log)log(name,origin);
        return bytes;
    };
}
// One loaded DLL: the mapped image plus the LoadLibrary refcount. Guest
// FreeLibrary unmaps the image when this count reaches zero.
// Order in which load_dll reserved modules: an importer is reserved before the
// DLLs it imports, which is the order PEB.Ldr's InLoadOrderModuleList reports.
inline uint64_t next_map_index() { static std::atomic<uint64_t> serial{0}; return ++serial; }
struct Dll {
    Image image;
    unsigned refs = 1;
    uint64_t map_index = 0;
    bool disable_thread_library_calls = false;
    std::string host_name;  // as the guest asked for it, for GetProcAddress diagnostics
};
// Normalizes a forward string's module part for a module-table lookup: Windows
// forward strings carry no extension ("ntdll.memcpy", "MSVCP140.some_fn") while
// module keys are full file names ("ntdll.dll"), and both match
// case-insensitively (pe_str + read_exports already lowercase both parts).
inline std::string forward_module_key(const std::string& mod) {
    std::string l = mod;
    if (l.rfind(".dll") != l.size() - 4) l += ".dll";
    return l;
}
// Resolves `sym` (already lowercase) in a loaded DLL's export table to a guest
// address: an RVA in the image, a forwarded export resolved through the module
// table (one hop, as Windows answers a forward with the target's address), or 0.
// `os_resolve` answers a forward whose target is an OS-served module (e.g.
// "ntdll.memcpy": not in `loaded`); it returns the guest address or 0.
inline uint32_t dll_export_addr(const Dll& dep, const std::string& sym, const std::map<std::string, Dll>& loaded,
                                const std::function<uint32_t(const std::string&, const std::string&)>& os_resolve = nullptr) {
    auto it = dep.image.exports.find(sym);
    if (it == dep.image.exports.end()) return 0;
    auto fwd = dep.image.forwarded.find(sym);
    if (fwd != dep.image.forwarded.end()) {  // "dll.symbol": resolve one hop
        size_t dot = fwd->second.find('.');
        if (dot == std::string::npos) return 0;
        std::string target = forward_module_key(fwd->second.substr(0, dot)), tsym = fwd->second.substr(dot + 1);
        auto m = loaded.find(target);
        if (m != loaded.end()) return dll_export_addr(m->second, tsym, loaded, os_resolve);
        return os_resolve ? os_resolve(target, tsym) : 0;
    }
    return dep.image.base + it->second;  // RVA in the mapped image
}
// Loads a guest PE32 DLL: map at ImageBase, relocations, exports read for
// GetProcAddress, imports bound recursively — a dependency in the registry
// binds to host thunks, one served by `source` loads as another guest DLL
// (depth-capped), anything else stays an UnresolvedImport fault stub. DllMain
// is NOT called here: the caller runs it with the CPU once the thunk page is
// mapped, so a DllMain that itself calls LoadLibrary still works.
// `loaded` is the process module table (lowercase name -> Dll); a dependency
// already loaded is reused and its refcount bumped, as Windows' loader does.
inline Dll load_dll(Memory& mem, ThunkTable& table, const Registry& reg, const std::vector<uint8_t>& file,
                    const DllSource& source, std::map<std::string, Dll>& loaded, unsigned depth = 0,
                    std::vector<std::string>* order = nullptr,
                    const std::function<uint32_t(const std::string&, const std::string&)>& os_resolve = nullptr,
                    const std::string& module_name = {}, const DllLoadObserver& observe = nullptr,
                    const std::function<std::vector<uint8_t>(const std::string&)>& external_source = {}) {
    if (depth > 16) throw std::runtime_error("DLL dependencies nested too deep");
    // A failed load leaves nothing behind (Windows unloads what a failed
    // LoadLibrary mapped). The top-level call remembers the modules and the
    // load order that existed before it, so the rollback can drop the
    // dependencies that an import mapped before the throw.
    std::vector<std::string> loaded_before;
    size_t order_before = order ? order->size() : 0;
    if (depth == 0) for (const auto& kv : loaded) loaded_before.push_back(kv.first);
    // Load at the ImageBase when it is free; otherwise relocate like Windows'
    // loader does for a DLL whose base is taken. Two sizing rules from the
    // Windows loader: (a) the reservation covers SizeOfImage, not the file
    // size — a DLL with large BSS/uninitialised sections maps much more than
    // its bytes on disk, and reserving only the file size lets the next
    // mapping overwrite this image's tail (Bugbot 4559749445); (b) the
    // relocation arena is the dedicated 0x38000000 range, disjoint from the
    // guest heap (0x08000000, grows up), VirtualAlloc (0x60000000, grows up),
    // the section arena (0x64000000) and the OS-module handles (0x68000000) —
    // searching from 0x10000000 handed out the heap's own arena and the load
    // died on "x86 map: overlap" (Bugbot 4559749442).
    constexpr uint32_t kDllArenaBase = 0x38000000u, kDllArenaEnd = 0x60000000u;
    size_t nt0 = u32(file, 0x3c);
    uint32_t preferred = u32(file, nt0 + 24 + 28);
    uint32_t image_size = u32(file, nt0 + 24 + 56);  // SizeOfImage from PE; reserve the page-rounded mapping.
    if (!image_size) throw std::runtime_error("DLL load: SizeOfImage is 0");
    if (image_size > UINT32_MAX - (Memory::PAGE - 1)) throw std::runtime_error("DLL load: SizeOfImage rounding overflow");
    image_size = (image_size + Memory::PAGE - 1) & ~(Memory::PAGE - 1);
    uint32_t load_base = preferred;
    if (!mem.free_range(preferred, image_size)) {
        uint32_t candidate = kDllArenaBase;
        while (candidate < kDllArenaEnd && !mem.free_range(candidate, image_size)) candidate += 0x1000000u;
        if (candidate >= kDllArenaEnd) throw std::runtime_error("DLL load: no free base for relocation");
        load_base = candidate;
    }
    // Windows' loader puts a module in the load table BEFORE walking its
    // imports: a cycle (A imports B imports A) must resolve to the
    // in-progress mapping, not map A a second time. Reserve the slot here
    // with the mapped base and complete it after the import walk; the
    // DllMain pass runs only once, for the module the caller asked for.
    Dll* self = nullptr;
    if (!module_name.empty()) {
        // A name collision (same module loaded twice concurrently) cannot
        // happen through the recursive path: the caller checks `loaded` first.
        self = &loaded[module_name];
        if (self->image.base) return *self;  // already mapped: reuse, as the loader does
        self->image.base = load_base;
        self->refs = 1;
        self->map_index = next_map_index();
    }
    try {
    Image img = load_pe32(mem, table, reg, file, load_base);
    // Export and import RVAs index the mapped image, not the raw file, so
    // both walks below read the flat image load_pe32 produced (relocated,
    // RVA == index), copied back out of guest memory.
    std::vector<uint8_t> flat = mem.read_bytes(img.base, img.size);
    read_exports(img, flat);
    if (self) {  // publish the export tables now: a dependency loading later in
        // this walk (a cycle's back edge) must resolve against them, as Windows
        // resolves against the in-progress module's real export table.
        self->image.exports = img.exports;
        self->image.forwarded = img.forwarded;
        self->image.forwarded_by_ord = img.forwarded_by_ord;
        self->image.ordinals = img.ordinals;
        self->image.ordinal_base = img.ordinal_base;
    }
    // load_pe32 bound registry imports and gave every other one a fault stub.
    // Walk the import directory of the flat image again and rebind the slots
    // a now-loaded guest DLL serves. Only entries whose whole DLL is a guest
    // module are candidates: a DLL partly in the registry keeps its registry
    // bindings (rebinding from the guest image would shadow host thunks).
    size_t nt = u32(flat, 0x3c), opt = nt + 24;
    uint32_t imp = u32(flat, opt + 96 + 8);
    // One CRT per image: when any Universal CRT or VC++ 2015 import is a gap, every API-set CRT
    // import goes to the ucrtbase donor. Mixing the registry's msvcrt answers with the donor's
    // would split FILE*, heap and locale state between two CRTs (fopen from one, fwrite from the
    // other; _strdup's block freed by the other heap). With no such gap the registry keeps them all.
    bool crt_donor = false;
    for (const auto& gap : img.unresolved) {
        const size_t bang = gap.find('!');
        if (bang == std::string::npos) continue;
        const std::string gap_dll = gap.substr(0, bang);
        if (apiset::ucrt_contract(gap_dll) || is_vc2015_dll(gap_dll)) { crt_donor = true; break; }
    }
    if (imp) for (size_t d = imp;; d += 20) {
        uint32_t name = u32(flat, d + 12);
        if (!name) break;
        std::string dll = pe_str(flat, name);
        for (auto& c : dll) if (c >= 'A' && c <= 'Z') c += 32;
        // An API-set CRT name maps to the ucrtbase donor's module (one state for all of them).
        const std::string module = apiset::donor_module(dll);
        const bool aliased = module != dll;
        if (aliased && !crt_donor) continue;  // the registry serves every CRT import of this image
        // An app-local importer under a subdirectory ("bin/a.dll") finds its
        // dependency beside itself first, as the Windows loader searches the
        // importing DLL's directory, then falls back to the bare name. A
        // drive-qualified importer reads its companion through external_source,
        // which keeps the allowed-folder policy of the host.
        auto known = loaded.end();
        const size_t slash = module_name.rfind('/');
        if (!aliased && slash != std::string::npos) {
            const std::string nested = module_name.substr(0, slash + 1) + module;
            const bool drive = module_name.find(':') != std::string::npos;
            known = loaded.find(nested);
            if (known != loaded.end()) known->second.refs++;
            else {
                const auto& reader = drive ? external_source : source;
                std::vector<uint8_t> nbytes = reader ? reader(nested) : std::vector<uint8_t>{};
                if (!nbytes.empty()) {
                    Dll dep = load_dll(mem, table, reg, nbytes, source, loaded, depth + 1, order, os_resolve, nested, observe, external_source);
                    known = loaded.find(nested);  // load_dll reserved the slot (cycles reuse it)
                    known->second.host_name = nested;
                    if (order) order->push_back(nested);
                }
            }
        }
        bool nested_hit = known != loaded.end();  // nested branch resolved (and counted) the module
        if (!nested_hit) known = loaded.find(module);
        if (known == loaded.end()) {
            std::vector<uint8_t> bytes = source ? source(module) : std::vector<uint8_t>{};
            if (bytes.empty() && module.find('/') == std::string::npos) {
                // Nothing at the app root: a bare name answers to the earliest loaded nested module of that file
                // name, as Guest::nested_with_basename does. The app root always wins over such a module.
                const std::string tail = "/" + module;
                for (auto it = loaded.begin(); it != loaded.end(); ++it) {
                    if (it->first.size() <= tail.size() || it->first.compare(it->first.size() - tail.size(), tail.size(), tail) != 0) continue;
                    if (known == loaded.end() || it->second.map_index < known->second.map_index) known = it;
                }
                if (known != loaded.end()) { known->second.refs++; nested_hit = true; }
            }
            if (known == loaded.end()) {
                if (bytes.empty()) continue;  // stays unresolved; the stub faults by name
                Dll dep = load_dll(mem, table, reg, bytes, source, loaded, depth + 1, order, os_resolve, module, observe, external_source);
                known = loaded.find(module);  // load_dll reserved the slot (cycles reuse it)
                known->second.host_name = module;
                if (order) order->push_back(module);  // load order: DllMain runs in reverse at detach
            }
        } else if (!nested_hit) known->second.refs++;
        // Rebind this dependency's IAT: ordinal or name -> export guest address.
        // load_pe32 already applied section protections, so the IAT pages are
        // read-only now; they go writable for the rebind and back afterwards
        // (the IAT is data a guest must not write, as Windows maps it).
        // With OriginalFirstThunk == 0 the names lived in FirstThunk, which load_pe32
        // already overwrote with thunk stubs: read them from its snapshot instead.
        size_t src = u32(flat, d), dst = u32(flat, d + 16); const bool snapshot = !src || src == dst; if (!src) src = dst;
        for (unsigned j = 0;; ++j) {
            uint32_t t;
            if (snapshot) { auto o = img.unbound_thunks.find(uint32_t(dst + size_t(j) * 4)); t = o == img.unbound_thunks.end() ? 0 : o->second; }
            else t = u32(flat, src + size_t(j) * 4);
            if (!t) break;
            uint32_t addr = 0;
            std::string label = dll + "!" + (t & 0x80000000u ? "#" + std::to_string(t & 65535) : pe_str(flat, t + 2));
            if (t & 0x80000000u) {
                uint32_t ord = t & 65535;
                // An ordinal's EAT RVA can be a forwarder string (it lives in
                // the export directory range): resolve it like a name, never
                // add the image base to ASCII (Bugbot 4559267308).
                auto fo = known->second.image.forwarded_by_ord.find(ord);
                if (fo != known->second.image.forwarded_by_ord.end()) {
                    size_t dot = fo->second.find('.');
                    if (dot != std::string::npos) {
                        std::string target = forward_module_key(fo->second.substr(0, dot)), tsym = fo->second.substr(dot + 1);
                        auto m = loaded.find(target);
                        if (m != loaded.end()) addr = dll_export_addr(m->second, tsym, loaded, os_resolve);
                        else if (os_resolve) addr = os_resolve(target, tsym);
                    }
                } else for (auto& o : known->second.image.ordinals) if (o.first == ord) { addr = known->second.image.base + o.second; break; }
            } else {
                std::string sym = pe_str(flat, t + 2);
                for (auto& ch : sym) if (ch >= 'A' && ch <= 'Z') ch += 32;
                addr = dll_export_addr(known->second, sym, loaded, os_resolve);
            }
            if (addr) {
                uint32_t slot = img.base + dst + j * 4;
                mem.protect(slot & ~4095u, 4096, PROT_R | PROT_W);
                mem.w32(slot, addr); ++img.bound;
                mem.protect(slot & ~4095u, 4096, PROT_R);
                // The fault stub from load_pe32 is replaced: drop the entry
                // from the unresolved list so the runner reports only real gaps.
                auto u = std::find(img.unresolved.begin(), img.unresolved.end(), label);
                if (u != img.unresolved.end()) img.unresolved.erase(u);
                for(auto& gap:img.gap_imports) if(std::get<0>(gap)+"!"+std::get<1>(gap)==label)
                    std::get<2>(gap)=gap_summary::Outcome::routed;
            }
        }
    }
    if (observe && !module_name.empty()) observe(module_name, img.unresolved);
    if (self) {  // the reserved slot is completed in place: cycles keep the base
        self->image = std::move(img);
        self->host_name = module_name;
        return *self;
    }
    Dll out; out.image = std::move(img);
    return out;
    } catch (...) {
        // Nothing a failed load mapped stays mapped or in the tables: this
        // level's reservation, and at the top level every module mapped since
        // the call began (dependencies included, mapped before the throw). A
        // module attaches (DllMain) only after a successful LoadLibrary, so none
        // of them ran DllMain and there is nothing to detach.
        mem.unmap(load_base, image_size);
        if (depth == 0) {
            for (auto it = loaded.begin(); it != loaded.end();) {
                if (std::find(loaded_before.begin(), loaded_before.end(), it->first) != loaded_before.end()) { ++it; continue; }
                if (it->second.image.size) mem.unmap(it->second.image.base, it->second.image.size);
                it = loaded.erase(it);
            }
            if (order) order->resize(order_before);
        } else if (self) loaded.erase(module_name);
        throw;
    }
}
// LOAD_LIBRARY_AS_DATAFILE / AS_IMAGE_RESOURCE view: the sections laid out as an
// image (resource lookups walk it by RVA), read-only, at a free base in the DLL
// arena. No relocation, no imports, no TLS and no entry point; the caller keeps
// it out of the module tables, as the Windows loader does for such a view.
inline Dll load_dll_data(Memory& mem, const std::vector<uint8_t>& file) {
    wxl::Pe32 pe; pe.map(file, u32(file, u32(file, 0x3c) + 24 + 28));  // at the preferred base: nothing relocates
    const uint32_t size = uint32_t(pe.bytes.size());
    uint32_t base = 0x38000000u;
    while (base < 0x60000000u && !mem.free_range(base, size)) base += 0x1000000u;
    if (base >= 0x60000000u) throw std::runtime_error("DLL data view: no free base");
    mem.map(base, size, PROT_R | PROT_W);
    mem.write_bytes(base, pe.bytes.data(), size);
    mem.protect(base, size, PROT_R);
    Dll view; view.image.base = base; view.image.size = size; view.map_index = next_map_index();
    return view;
}
// Thunk page (read+execute, never fetched through the interpreter), stack, TEB32, PEB32.
// Mapping the page fixes the table's capacity: the process-return sentinel is
// the LAST slot of the mapped page from then on and never moves, so stubs added
// while a host->guest call is in flight (COM proxy creation inside a callback,
// GetProcAddress) can never land on the address that call is waiting to return
// to. Stubs beyond the capacity are refused by ThunkTable::add.
inline void map_thunk_page(Memory& mem, ThunkTable& table) {
    // Imports added by GetProcAddress and guest-created COM objects arrive after
    // startup, so sizing this mapping only from the current table can exhaust it
    // during ordinary execution. Reserve 1 MiB (65,535 stubs plus the sentinel).
    uint32_t len = 1u << 20;
    if (!table.capacity) table.capacity = len / table.stride - 1;  // last slot: the sentinel
    mem.map(table.base, len, PROT_R | PROT_W);
    std::vector<uint8_t> int3(len, 0xCC); mem.write_bytes(table.base, int3.data(), len);
    mem.protect(table.base, len, PROT_R | PROT_X);
}
inline void init_process(Memory& mem, Cpu& cpu, const Image& img, uint32_t pid = 0x1000, uint32_t tid = 0x1004) {
    uint32_t reserve=img.stack_reserve?img.stack_reserve:STACK_SIZE;
    reserve=std::max(Memory::PAGE,std::min(reserve,STACK_RESERVE_CAP));
    reserve=(reserve+Memory::PAGE-1)&~(Memory::PAGE-1);
    uint32_t commit=img.stack_commit?img.stack_commit:Memory::PAGE;
    commit=std::max(Memory::PAGE,std::min(commit,reserve));
    commit=(commit+Memory::PAGE-1)&~(Memory::PAGE-1);
    const uint32_t stack_limit=STACK_TOP-commit,stack_reserve_base=STACK_TOP-reserve;
    mem.map(stack_limit,commit,PROT_R|PROT_W);
    mem.map(TEB_ADDR, 4096, PROT_R | PROT_W); mem.map(PEB_ADDR, 4096, PROT_R | PROT_W);
    mem.configure_stack(stack_reserve_base,stack_limit,TEB_ADDR+0x08,STACK_TOP);
    mem.w32(TEB_ADDR + 0x00, 0xFFFFFFFFu);        // ExceptionList (empty chain)
    mem.w32(TEB_ADDR + 0x04, STACK_TOP);          // StackBase
    mem.w32(TEB_ADDR + 0x08, stack_limit);       // StackLimit (lowest committed stack page)
    mem.w32(TEB_ADDR + 0x18, TEB_ADDR);           // Self
    mem.w32(TEB_ADDR + 0x20, pid); mem.w32(TEB_ADDR + 0x24, tid);
    mem.w32(TEB_ADDR + 0x30, PEB_ADDR);           // ProcessEnvironmentBlock
    mem.w32(PEB_ADDR + 0x08, img.base);           // ImageBaseAddress
    mem.w32(PEB_ADDR + 0x0C, Ldr::map(mem));      // Ldr: empty lists until Guest::sync_ldr lists the modules
    mem.w32(PEB_ADDR + 0x18, 0x50000000u);        // ProcessHeap (GetProcessHeap pseudo-handle)
    mem.w32(PEB_ADDR + 0xA4, 10); mem.w32(PEB_ADDR + 0xA8, 0);  // OSMajorVersion/OSMinorVersion
    cpu.fs_base = TEB_ADDR; cpu.reg[ESP] = STACK_TOP - 16; cpu.eip = img.entry;
}
// Implicit TLS for the main thread: allocates the module's TLS block (raw data
// copy, then SizeOfZeroFill zero bytes), points TEB32.ThreadLocalStoragePointer
// (0x2C) at a one-slot array and TEB32.TlsSlots stay for the explicit TlsAlloc
// surface, writes the block address into the image's index variable, and runs
// every TLS callback with DLL_PROCESS_ATTACH (the main thread's ReasonCode is
// also DLL_THREAD_ATTACH-less: Windows calls DLL_THREAD_ATTACH only for threads
// created after the callback registration). Returns the index (0).
// Callbacks are called like the loader does: (handle, reason, reserved) with
// handle = image base, reason = DLL_PROCESS_ATTACH (1), reserved = NULL. Their
// return value is ignored and a callback that faults propagates: a game's TLS
// initializer failing must not look like a clean start.
// Implicit TLS for the main thread, the way the Windows loader sets it up: the
// per-thread block is a fresh allocation, not the image template — the raw data
// ([StartAddressOfRawData, EndAddressOfRawData) in the mapped image) is copied
// there, SizeOfZeroFill bytes are appended zeroed, TEB32.ThreadLocalStoragePointer
// (fs:[0x2C]) points at a one-slot array holding the block address, and the image's
// index variable gets slot 0. Then every TLS callback in the 0-terminated
// AddressOfCallBacks array runs with DLL_PROCESS_ATTACH (the initial thread gets no
// DLL_THREAD_ATTACH). Callback return values are ignored; a callback that faults
// propagates, so a game's TLS initializer failing never looks like a clean start.
// Returns the index (0).
// The TLS region is anchored to end just below the TEB and grows downward with
// the template size (the free gap between the harness's iob page at 0x7FFD0000
// and the TEB is 52 KiB; a template that does not fit is a load error).
inline uint32_t init_tls(Memory& mem, Cpu& cpu, const Image& img, std::vector<uint32_t>* called = nullptr) {
    if (!img.tls.present) return 0;
    uint32_t raw = img.tls.end - img.tls.start;
    // The template lives in the mapped image; reading it is bounds-checked.
    for (uint32_t a = img.tls.start; raw && a < img.tls.end; a += Memory::PAGE)
        if (!mem.mapped(a)) throw std::runtime_error("PE32 TLS raw data outside the mapped image");
    uint32_t total = raw + img.tls.zero_fill;
    // Slot array at +0, the block at 16.
    uint32_t pages = (16 + total + Memory::PAGE - 1) / Memory::PAGE;
    uint32_t slot_addr = TEB_ADDR - pages * Memory::PAGE;
    mem.map(slot_addr, pages * Memory::PAGE, PROT_R | PROT_W);
    uint32_t block = slot_addr + 16;
    mem.w32(slot_addr, block);              // ThreadLocalStoragePointer[0]
    mem.w32(TEB_ADDR + 0x2C, slot_addr);
    for (uint32_t i = 0; i < raw; ++i) mem.w8(block + i, mem.r8(img.tls.start + i));
    for (uint32_t i = raw; i < total; ++i) mem.w8(block + i, 0);  // SizeOfZeroFill
    // The index variable: implicit TLS is slot 0 for the first module.
    mem.w32(img.tls.index_ptr, 0);
    // TLS callbacks, 0-terminated array of VAs, called (handle, reason, reserved).
    for (uint32_t p = img.tls.callbacks; p; p += 4) {
        uint32_t fn = mem.r32(p);
        if (!fn) break;
        if (called) called->push_back(fn);
        cpu.call(fn, {img.base, 1, 0});     // DLL_PROCESS_ATTACH
    }
    return 0;
}
// Calls the entry point as BaseThreadInitThunk does: a zero saved EBP frame, EBP at it, EAX the entry and EBX the PEB.
inline uint32_t call_entry_point(Cpu& cpu, const Image& img) {
    cpu.push(0);
    cpu.reg[EBP] = cpu.reg[ESP];
    cpu.reg[EAX] = img.entry;
    cpu.reg[EBX] = PEB_ADDR;
    return cpu.call(img.entry, {PEB_ADDR});
}
// Runs the entry point like BaseProcessStart: entry(PEB) and an implicit ExitProcess(eax).
inline uint32_t run_entry(Cpu& cpu, const Image& img) {
    init_tls(cpu.mem, cpu, img);  // implicit TLS block + callbacks before the entry point
    uint32_t r = call_entry_point(cpu, img);
    if (!cpu.exited) { cpu.exited = true; cpu.exit_code = r; }
    return cpu.exit_code;
}
}
