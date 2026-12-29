// SPDX-License-Identifier: GPL-3.0-or-later
// atl100.dll!AtlCreateRegistrar for the PE32 x86 guest, and the guest COM IRegistrar it returns. Wine's donor DLLs
// register themselves through __wine_register_resources: LoadLibraryW("atl100.dll"), GetProcAddress("AtlCreateRegistrar"),
// IRegistrar::AddReplacement for MODULE and SystemRoot, then IRegistrar::StringRegister with the WINE_REGISTRY script of
// the DLL. StringRegister here parses the same script grammar as Wine 10.0 dlls/atl/registrar.c and writes through
// Host::registry_call, the registry every guest Reg* route uses.
//
// Grammar: a root (HKCR, HKCU, HKLM, HKU or the HKEY_ long form) followed by a { block }. A block holds keys, optionally
// prefixed by NoRemove (plain open or create), ForceRemove (delete the tree, then create) or Delete (delete the tree), and
// values written `val name = s 'text'`, `= d '42'` or `= b '0A0B'`. `Key = s 'text'` sets the default value of the key and
// `Key { ... }` nests. Words are bare, or 'quoted' with '' for a quote. %NAME% expands an AddReplacement item, %% is a percent.
// Strings are stored as UTF-16 REG_SZ with the trailing NUL, so a 38 character GUID is 78 bytes, which is what Wine's
// windowscodecs reads back (info.c ComponentInfo_GetGUIDValue).
//
// Honest limits: only the slots the registration path needs have a body. ResourceRegisterSz, ResourceUnregisterSz,
// FileRegister, FileUnregister, StringUnregister, ResourceRegister and ResourceUnregister answer E_NOTIMPL with their exact
// stdcall arity. A StringRegister that fails midway leaves the keys it already wrote (Wine tries to unregister them);
// Guest::register_donor_if_needed runs the whole registration in one registry batch that rolls back instead. Replacement
// names compare case-insensitively for ASCII only. Root keys other than the four the guest registry serves parse, and the
// registry call then fails.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "x86_guest.h"
namespace x86 {
namespace atl_registrar {

constexpr uint32_t kSOk = 0u, kENotImpl = 0x80004001u, kENoInterface = 0x80004002u, kEPointer = 0x80004003u,
    kEFail = 0x80004005u, kEOutOfMemory = 0x8007000Eu, kDispException = 0x80020009u;
constexpr uint32_t kErrNotImplemented = 120u, kKeyAllAccess = 0xF003Fu;
constexpr uint32_t kHkcr = 0x80000000u, kLastRoot = 0x80000006u;
constexpr uint32_t kRegSz = 1u, kRegBinary = 3u, kRegDword = 4u;
constexpr size_t kMaxScript = size_t(1) << 24;  // chars of script text, before and after %NAME% expansion
constexpr size_t kMaxReplacements = 4096;
constexpr size_t kMaxReplacementChars = size_t(1) << 20;  // UTF-16 chars of every key and item a registrar holds, together
constexpr unsigned kMaxDepth = 64;              // nested key blocks (a script of N levels needs N * 3 chars)
constexpr uint32_t kMaxChildren = 65536;        // subkeys one delete walks per key
constexpr unsigned kIRegistrarSlots = 13;
// Stack dwords of IRegistrar slots 0..12, this included (atliface.idl: IUnknown, IRegistrarBase, IRegistrar).
constexpr unsigned kArity[kIRegistrarSlots] = {3, 1, 1, 3, 1, 4, 4, 2, 2, 2, 2, 4, 4};
constexpr uint8_t kIidUnknown[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};
constexpr uint8_t kIidRegistrar[16] = {0x3B, 0x05, 0xEC, 0x44, 0x0F, 0x40, 0xD0, 0x11, 0x9D, 0xCD, 0x00, 0xA0, 0xC9, 0x03, 0x91, 0xD3};
constexpr uint8_t kIidRegistrarBase[16] = {0x85, 0x8A, 0x1F, 0xE2, 0x5D, 0xB0, 0x43, 0x42, 0x81, 0x83, 0xC7, 0xCB, 0x40, 0x55, 0x88, 0xF7};
// CATID_WICBitmapDecoders: the first thing Wine's windowscodecs component enumerator opens.
constexpr const char16_t* kWicDecoderCategory = u"CLSID\\{7ED96837-96F0-4812-B211-F13C24117ED3}\\Instance";

constexpr uint32_t hresult_from_win32(uint32_t error) { return error == 0 ? 0u : ((error & 0xFFFFu) | 0x80070000u); }

inline char16_t fold(char16_t ch) { return (ch >= u'A' && ch <= u'Z') ? char16_t(ch + 32) : ch; }
inline bool ieq(std::u16string_view a, std::u16string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t k = 0; k < a.size(); ++k) if (fold(a[k]) != fold(b[k])) return false;
    return true;
}
inline int xdigit(char16_t ch) {
    if (ch >= u'0' && ch <= u'9') return int(ch - u'0');
    if (ch >= u'a' && ch <= u'f') return int(ch - u'a') + 10;
    if (ch >= u'A' && ch <= u'F') return int(ch - u'A') + 10;
    return -1;
}

// ---- the registry the script writes to: Host::registry_call, as the guest advapi32 routes use it
struct RegWriter {
    Host& host;
    explicit RegWriter(Host& h) : host(h) {}
    static bool is_root(uintptr_t key) { return key >= kHkcr && key <= kLastRoot; }
    uint32_t call(Host::RegistryCall& q) {
        if (!host.registry_call) return kErrNotImplemented;
        host.registry_call(q);
        return q.status;
    }
    uint32_t open_key(bool create, uintptr_t parent, const std::u16string& sub, uintptr_t& out) {
        Host::RegistryCall q{};
        q.kind = create ? Host::RegistryCall::Kind::Create : Host::RegistryCall::Kind::Open;
        q.root = static_cast<uint32_t>(parent);
        q.subkey = sub;
        q.access = kKeyAllAccess;
        const uint32_t status = call(q);
        if (status == 0) out = q.result_handle;
        return status;
    }
    void close(uintptr_t key) {
        if (is_root(key)) return;
        Host::RegistryCall q{};
        q.kind = Host::RegistryCall::Kind::Close;
        q.handle = key;
        call(q);
    }
    uint32_t set(uintptr_t key, const std::u16string& value_name, uint32_t type, std::vector<uint8_t> data) {
        Host::RegistryCall q{};
        q.kind = Host::RegistryCall::Kind::Set;
        q.handle = key;
        q.name = value_name;
        q.type = type;
        q.data = std::move(data);
        return call(q);
    }
    // RegDeleteTreeW: children first, then the key. The key's handle is closed before the delete, which the registry
    // refuses while a handle is open on it. A missing key is not an error for the script (Wine ignores the result).
    uint32_t delete_tree(uintptr_t parent, const std::u16string& sub, unsigned depth = 0) {
        uintptr_t key = 0;
        if (uint32_t status = open_key(false, parent, sub, key)) return status;
        std::vector<std::u16string> children;
        if (depth < kMaxDepth) {
            for (uint32_t index = 0; index < kMaxChildren; ++index) {
                Host::RegistryCall q{};
                q.kind = Host::RegistryCall::Kind::EnumKey;
                q.handle = key;
                q.index = index;
                if (call(q) != 0) break;
                children.push_back(q.name);
            }
        }
        for (const std::u16string& child : children) delete_tree(key, child, depth + 1);
        close(key);
        Host::RegistryCall q{};
        q.kind = Host::RegistryCall::Kind::DeleteKey;
        q.handle = parent;
        q.subkey = sub;
        q.name = sub;
        return call(q);
    }
};

// Closes a key the script created at the end of its entry. A `val` entry borrows the parent and owns nothing.
struct KeyHold {
    RegWriter& writer;
    uintptr_t key = 0;
    bool owned = false;
    explicit KeyHold(RegWriter& w) : writer(w) {}
    KeyHold(const KeyHold&) = delete;
    KeyHold& operator=(const KeyHold&) = delete;
    ~KeyHold() { if (owned) writer.close(key); }
};

// ---- Wine get_word over a script
struct Script {
    const std::u16string& text;
    size_t pos = 0;
    explicit Script(const std::u16string& t) : text(t) {}
    static bool is_space(char16_t ch) { return ch == u' ' || (ch >= u'\t' && ch <= u'\r'); }
    bool at_end() const { return pos >= text.size(); }
    char16_t peek(size_t ahead = 0) const { return pos + ahead < text.size() ? text[pos + ahead] : char16_t(0); }
    void skip_space() { while (pos < text.size() && is_space(text[pos])) ++pos; }
    // The next word, with the white space after it consumed. False: a quoted word is missing its closing quote.
    bool word(std::u16string& out) {
        out.clear();
        skip_space();
        if (at_end()) return true;
        if (text[pos] == u'}' || text[pos] == u'=') {
            out.push_back(text[pos++]);
        } else if (text[pos] == u'\'') {
            ++pos;
            for (;;) {
                const size_t quote = text.find(u'\'', pos);
                if (quote == std::u16string::npos) { pos = text.size(); return false; }
                out.append(text, pos, quote - pos);
                if (quote + 1 < text.size() && text[quote + 1] == u'\'') { out.push_back(u'\''); pos = quote + 2; continue; }
                pos = quote + 1;
                break;
            }
        } else {
            const size_t begin = pos;
            while (pos < text.size() && !is_space(text[pos])) ++pos;
            out.append(text, begin, pos - begin);
        }
        skip_space();
        return true;
    }
};

// wcstoul(s, NULL, 10) with a 32-bit unsigned long: white space, an optional sign, digits, saturating on overflow.
inline uint32_t parse_ulong(const std::u16string& value) {
    size_t at = 0;
    while (at < value.size() && Script::is_space(value[at])) ++at;
    bool negative = false;
    if (at < value.size() && (value[at] == u'+' || value[at] == u'-')) negative = value[at++] == u'-';
    uint64_t sum = 0;
    bool overflow = false;
    for (; at < value.size() && value[at] >= u'0' && value[at] <= u'9'; ++at) {
        sum = sum * 10 + uint64_t(value[at] - u'0');
        if (sum > 0xFFFFFFFFull) { overflow = true; sum = 0xFFFFFFFFull; }
    }
    if (overflow) return 0xFFFFFFFFu;
    const uint32_t result = static_cast<uint32_t>(sum);
    return negative ? 0u - result : result;
}

using Replacements = std::vector<std::pair<std::u16string, std::u16string>>;

// %NAME% -> its replacement, %% -> %. An unknown name or a lone % is DISP_E_EXCEPTION, as in Wine.
inline uint32_t preprocess(const Replacements& replacements, const std::u16string& in, std::u16string& out) {
    size_t from = 0;
    for (;;) {
        const size_t percent = in.find(u'%', from);
        if (percent == std::u16string::npos) break;
        out.append(in, from, percent - from);
        const size_t start = percent + 1;
        if (start >= in.size()) return kDispException;
        const size_t end = in.find(u'%', start);
        if (end == std::u16string::npos) return kDispException;
        if (end == start) {
            out.push_back(u'%');
        } else {
            const std::u16string_view name(in.data() + start, end - start);
            const std::u16string* item = nullptr;
            for (const auto& entry : replacements) if (ieq(entry.first, name)) { item = &entry.second; break; }
            if (!item) return kDispException;
            out += *item;
        }
        if (out.size() > kMaxScript) return kEOutOfMemory;
        from = end + 1;
    }
    out.append(in, from, std::u16string::npos);
    return out.size() > kMaxScript ? kEOutOfMemory : kSOk;
}

struct RootName { const char16_t* name; uint32_t key; };
constexpr RootName kRoots[] = {
    {u"HKEY_CLASSES_ROOT", 0x80000000u}, {u"HKEY_CURRENT_USER", 0x80000001u}, {u"HKEY_LOCAL_MACHINE", 0x80000002u},
    {u"HKEY_USERS", 0x80000003u}, {u"HKEY_PERFORMANCE_DATA", 0x80000004u}, {u"HKEY_DYN_DATA", 0x80000006u},
    {u"HKEY_CURRENT_CONFIG", 0x80000005u}, {u"HKCR", 0x80000000u}, {u"HKCU", 0x80000001u}, {u"HKLM", 0x80000002u},
    {u"HKU", 0x80000003u}, {u"HKPD", 0x80000004u}, {u"HKDD", 0x80000006u}, {u"HKCC", 0x80000005u},
};

// Wine do_process_root_key + do_process_key for do_register == TRUE.
struct Registration {
    RegWriter writer;
    Script script;
    std::u16string word;
    Registration(Host& h, const std::u16string& text) : writer(h), script(text) {}

    // Writes one value; returns an HRESULT.
    uint32_t write_value(uintptr_t key, const std::u16string& value_name, char16_t type, const std::u16string& text) {
        std::vector<uint8_t> data;
        uint32_t reg_type = kRegSz;
        if (type == u's') {
            data.resize((text.size() + 1) * 2, 0);
            for (size_t k = 0; k < text.size(); ++k) {
                data[k * 2] = uint8_t(text[k] & 0xFFu);
                data[k * 2 + 1] = uint8_t(text[k] >> 8);
            }
        } else if (type == u'd') {
            const uint32_t number = parse_ulong(text);
            reg_type = kRegDword;
            for (unsigned k = 0; k < 4; ++k) data.push_back(uint8_t((number >> (8 * k)) & 0xFFu));
        } else {
            reg_type = kRegBinary;
            for (size_t k = 0; k < (text.size() + 1) / 2; ++k) {
                const int high = xdigit(text[2 * k]);
                const int low = 2 * k + 1 < text.size() ? xdigit(text[2 * k + 1]) : -1;
                if (high < 0 || low < 0) return kEFail;
                data.push_back(uint8_t((high << 4) | low));
            }
        }
        return hresult_from_win32(writer.set(key, value_name, reg_type, std::move(data)));
    }

    // The entries of one { } block. `word` holds the first word on entry and the closing } on a clean return.
    uint32_t key_block(uintptr_t parent, unsigned depth) {
        if (depth > kMaxDepth) return kDispException;
        if (!script.word(word)) return kDispException;
        std::u16string value_name;
        while (word != u"}") {
            if (word.empty() && script.at_end()) return kDispException;  // an unterminated block (Wine would loop)
            enum class Kind { Normal, NoRemove, ForceRemove, Val, Delete } kind = Kind::Normal;
            if (ieq(word, u"NoRemove")) kind = Kind::NoRemove;
            else if (ieq(word, u"ForceRemove")) kind = Kind::ForceRemove;
            else if (ieq(word, u"val")) kind = Kind::Val;
            else if (ieq(word, u"Delete")) kind = Kind::Delete;
            if (kind != Kind::Normal && !script.word(word)) return kDispException;

            KeyHold entry(writer);
            value_name.clear();
            if (kind == Kind::Val) {
                entry.key = parent;
                value_name = word;
            } else if (kind == Kind::Delete) {
                writer.delete_tree(parent, word);
            } else {
                if (kind == Kind::ForceRemove) writer.delete_tree(parent, word);
                uintptr_t created = 0;
                if (uint32_t status = writer.open_key(true, parent, word, created)) return hresult_from_win32(status);
                entry.key = created;
                entry.owned = true;
            }

            if (kind != Kind::Delete && script.peek() == u'=') {
                ++script.pos;
                if (!script.word(word) || word.size() != 1) return kDispException;
                const char16_t type = word[0];
                if (type != u's' && type != u'd' && type != u'b') return kDispException;
                if (!script.word(word)) return kDispException;
                if (uint32_t hr = write_value(entry.key, value_name, type, word)) return hr;
            } else if (kind == Kind::Val) {
                return kDispException;  // a val needs its = type 'data'
            }

            if (kind != Kind::Val && kind != Kind::Delete && script.peek() == u'{' && Script::is_space(script.peek(1))) {
                if (!script.word(word)) return kDispException;
                if (uint32_t hr = key_block(entry.key, depth + 1)) return hr;
            }
            if (!script.word(word)) return kDispException;
        }
        return kSOk;
    }

    uint32_t run() {
        if (!script.word(word)) return kDispException;
        while (!script.at_end()) {
            if (word.empty()) return kDispException;
            uintptr_t root = 0;
            for (const RootName& candidate : kRoots) if (ieq(word, candidate.name)) { root = candidate.key; break; }
            if (!root) return kDispException;
            if (!script.word(word) || word != u"{") return kDispException;
            if (uint32_t hr = key_block(root, 0)) return hr;
            if (!script.word(word)) return kDispException;
        }
        return kSOk;
    }
};

inline uint32_t string_register(Host& host, const Replacements& replacements, const std::u16string& data) {
    std::u16string text;
    if (uint32_t hr = preprocess(replacements, data, text)) return hr;
    return Registration(host, text).run();
}

// ---- the guest COM object
struct Registrar {
    Replacements replacements;
    size_t chars = 0;  // key plus item chars over every entry, never above kMaxReplacementChars
};

// A NUL terminated UTF-16 string at a guest address, at most kMaxScript chars. False: null pointer or no terminator in range.
inline bool read_wstr(Cpu& c, uint32_t address, std::u16string& out) {
    out.clear();
    if (!address) return false;
    for (size_t k = 0; k < kMaxScript; ++k) {
        const uint32_t unit = c.mem.r(address + uint32_t(k * 2), 2);
        if (!unit) return true;
        out.push_back(char16_t(unit));
    }
    return false;
}

inline void register_com(ComSpace& space, Host& host) {
    space.interface_("IRegistrar", kIRegistrarSlots);
    auto method = [&space](unsigned slot, Marshaller fn) { space.method("IRegistrar", slot, kArity[slot], std::move(fn)); };
    method(0, [](Proxy& p, Cpu& c) -> uint32_t {
        const uint32_t riid = c.arg(1), out = c.arg(2);
        if (!out || !c.mem.range_accessible(out, 4, PROT_W)) return kEPointer;
        c.mem.w32(out, 0);
        if (!riid || !c.mem.range_accessible(riid, 16, PROT_R)) return kEPointer;
        const std::vector<uint8_t> id = c.mem.read_bytes(riid, 16);
        if (std::memcmp(id.data(), kIidUnknown, 16) && std::memcmp(id.data(), kIidRegistrar, 16) && std::memcmp(id.data(), kIidRegistrarBase, 16))
            return kENoInterface;
        ++p.guest_refs;
        c.mem.w32(out, p.guest);
        return kSOk;
    });
    method(1, [](Proxy& p, Cpu&) -> uint32_t { return ++p.guest_refs; });
    method(2, [](Proxy& p, Cpu&) -> uint32_t { return p.space->guest_release(p); });
    // AddReplacement(this, key, item): a key added twice keeps the newest item, as Wine's newest-first list does.
    method(3, [](Proxy& p, Cpu& c) -> uint32_t {
        std::u16string name, item;
        if (!read_wstr(c, c.arg(1), name) || !read_wstr(c, c.arg(2), item)) return kEPointer;
        Registrar& registrar = *static_cast<Registrar*>(p.host);
        Replacements& list = registrar.replacements;
        for (auto& entry : list) if (ieq(entry.first, name)) {
            const size_t next = registrar.chars - entry.second.size() + item.size();
            if (next > kMaxReplacementChars) return kEOutOfMemory;
            registrar.chars = next;
            entry.second = item;
            return kSOk;
        }
        if (list.size() >= kMaxReplacements || name.size() + item.size() > kMaxReplacementChars - registrar.chars) return kEOutOfMemory;
        registrar.chars += name.size() + item.size();
        list.emplace_back(std::move(name), std::move(item));
        return kSOk;
    });
    method(4, [](Proxy& p, Cpu&) -> uint32_t {
        Registrar& registrar = *static_cast<Registrar*>(p.host);
        registrar.replacements.clear();
        registrar.chars = 0;
        return kSOk;
    });
    method(9, [&host](Proxy& p, Cpu& c) -> uint32_t {
        std::u16string data;
        if (!read_wstr(c, c.arg(1), data)) return kEPointer;
        return string_register(host, static_cast<Registrar*>(p.host)->replacements, data);
    });
    for (unsigned slot : {5u, 6u, 7u, 8u, 10u, 11u, 12u}) method(slot, [](Proxy&, Cpu&) -> uint32_t { return kENotImpl; });
}

// A registry batch around a registration: Begin on construction, Commit or Rollback on finish(), Rollback if an exception
// leaves before finish(). Every Begin is matched, even one that reported failure.
struct BatchScope {
    Host& host;
    bool begun = false, ok = false, commit = false;
    explicit BatchScope(Host& h) : host(h) {
        if (host.registry_batch) { ok = host.registry_batch(Host::RegistryBatch::Begin); begun = true; }
    }
    BatchScope(const BatchScope&) = delete;
    BatchScope& operator=(const BatchScope&) = delete;
    // Ends the batch. True when the writes were committed.
    bool finish() {
        if (!begun) return commit;
        begun = false;
        const bool done = host.registry_batch(commit && ok ? Host::RegistryBatch::Commit : Host::RegistryBatch::Rollback);
        return done && commit && ok;
    }
    ~BatchScope() { if (begun) host.registry_batch(Host::RegistryBatch::Rollback); }
};

// True when the WIC decoder category already opens, so a registration from an earlier run is in the registry.
inline bool wic_registered(Host& host) {
    RegWriter writer(host);
    uintptr_t key = 0;
    if (writer.open_key(false, kHkcr, kWicDecoderCategory, key) != 0) return false;
    writer.close(key);
    return true;
}

inline void diag(Host& host, const char* what, uint32_t code) {
    if (!host.diag) return;
    char line[160];
    std::snprintf(line, sizeof line, "x86 donor registration: windowscodecs.dll %s (0x%08x)", what, static_cast<unsigned>(code));
    host.diag(line);
}

} // namespace atl_registrar

inline void register_atl_registrar(Guest& g) {
    atl_registrar::register_com(g.host.com, g.host);
    // atl100.dll!AtlCreateRegistrar(IRegistrar** ppReg)
    g.reg.add("atl100.dll", "AtlCreateRegistrar", Conv::Stdcall, 1, [&g](Cpu& c) -> uint32_t {
        const uint32_t out = c.arg(0);
        if (!out || !c.mem.range_accessible(out, 4, PROT_W)) return atl_registrar::kEPointer;
        auto registrar = std::make_unique<atl_registrar::Registrar>();
        atl_registrar::Registrar* raw = registrar.get();
        const uint32_t proxy = g.host.com.create(c, "IRegistrar", raw, [] {}, [raw] { delete raw; });
        registrar.release();  // owned by the proxy now: its last Release deletes it
        c.mem.w32(out, proxy);
        return atl_registrar::kSOk;
    });
}

// A donor that registers itself through DllRegisterServer is registered once per registry store, right after its
// DllMain(DLL_PROCESS_ATTACH) returned TRUE. Only windowscodecs.dll is handled: d3dx9 image loads fail with
// D3DXERR_INVALIDDATA until its component categories exist. The registration runs in one registry batch, so a failure
// leaves no partial registration, and the guest's last error is the one the loader saw before.
inline void Guest::register_donor_if_needed(Cpu& c, const std::string& name) {
    if (name != "windowscodecs.dll" || !host.registry_call) return;
    if (atl_registrar::wic_registered(host)) return;
    auto found = dlls.find(name);
    if (found == dlls.end()) return;
    const uint32_t entry = dll_export_addr(found->second, "dllregisterserver", dlls);
    if (!entry) return;
    atl_registrar::BatchScope batch(host);
    if (batch.begun && !batch.ok) { atl_registrar::diag(host, "registry batch did not open", 0); return; }
    struct LastErrorKeep {
        Guest& guest;
        uint32_t saved;
        explicit LastErrorKeep(Guest& g) : guest(g), saved(g.last_error()) {}
        ~LastErrorKeep() { try { guest.set_last_error(saved); } catch (...) {} }
    } keep(*this);
    const uint32_t hr = c.call(entry, {});
    batch.commit = hr == atl_registrar::kSOk;  // S_FALSE is not a registration: roll it back
    const bool committed = batch.finish();
    if (!batch.commit) atl_registrar::diag(host, "DllRegisterServer failed", hr);
    else if (!committed) atl_registrar::diag(host, "registration did not commit", 0);
}

} // namespace x86
