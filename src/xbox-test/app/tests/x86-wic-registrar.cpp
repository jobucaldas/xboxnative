// SPDX-License-Identifier: GPL-3.0-or-later
// Contract test for atl100.dll!AtlCreateRegistrar and the guest IRegistrar (x86_atl_registrar.h), plus the automatic
// windowscodecs.dll registration that lets d3dx9 decode images. Default mode needs no donor DLLs: the 13 IRegistrar slots
// run through real guest code (stdcall stack balance), the .rgs grammar writes to an in-memory registry, and
// LoadLibraryW/GetProcAddress find the route. `--with-donors <dir>` also loads the real d3dx9_43.dll and windowscodecs.dll
// from <dir>, proves DllRegisterServer runs once inside one registry batch, and decodes 2x2 PNG, BMP and JPEG images.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "../host/x86/x86_guest.h"
#include "../host/x86/x86_play.h"

using namespace x86;

static int g_checks = 0, g_failures = 0;
#define CHECK(cond, ...) do { ++g_checks; if (!(cond)) { ++g_failures; std::printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

constexpr uint32_t kSOk = 0, kENotImpl = 0x80004001u, kENoInterface = 0x80004002u, kEPointer = 0x80004003u, kEFail = 0x80004005u,
    kWriteFault = 0x8007001Du, kOutOfMemory = 0x8007000Eu, kDispException = 0x80020009u;

// ---- an in-memory registry behind Host::registry_call, with the same refusals as regb: a key with children or an open handle cannot be deleted
struct MemReg {
    struct Value { uint32_t type = 0; std::vector<uint8_t> data; };
    struct Key { std::map<std::u16string, Value> values; };
    std::map<std::u16string, Key> keys;          // lowercase full path "hkcr\clsid\..."
    std::map<uintptr_t, std::u16string> handles;
    uintptr_t next = 0x100;
    int fail_set_at = -1;                        // >= 0: the Set with this index and every later one fails with ERROR_WRITE_FAULT
    int sets = 0;
    static std::u16string lc(std::u16string s) { for (auto& ch : s) if (ch >= u'A' && ch <= u'Z') ch = char16_t(ch + 32); return s; }
    static std::u16string root_path(uintptr_t h) {
        switch (h) { case 0x80000000u: return u"hkcr"; case 0x80000001u: return u"hkcu"; case 0x80000002u: return u"hklm"; case 0x80000003u: return u"hku"; }
        return {};
    }
    static bool is_root(const std::u16string& p) { return p == u"hkcr" || p == u"hkcu" || p == u"hklm" || p == u"hku"; }
    bool resolve(uintptr_t h, std::u16string& path) const {
        std::u16string r = root_path(h);
        if (!r.empty()) { path = r; return true; }
        auto it = handles.find(h);
        if (it == handles.end()) return false;
        path = it->second;
        return true;
    }
    bool exists(const std::u16string& p) const { return is_root(p) || keys.count(p); }
    static std::vector<std::u16string> parts(const std::u16string& sub) {
        std::vector<std::u16string> out; std::u16string cur;
        for (char16_t ch : sub) { if (ch == u'\\') { if (!cur.empty()) out.push_back(cur); cur.clear(); } else cur.push_back(ch); }
        if (!cur.empty()) out.push_back(cur);
        return out;
    }
    std::vector<std::u16string> children(const std::u16string& base) const {
        std::vector<std::u16string> out; const std::u16string prefix = base + u"\\";
        for (const auto& k : keys) if (k.first.compare(0, prefix.size(), prefix) == 0 && k.first.find(u'\\', prefix.size()) == std::u16string::npos) out.push_back(k.first.substr(prefix.size()));
        return out;
    }
    const Value* find(const std::u16string& path, const std::u16string& name = u"") const {
        auto k = keys.find(path); if (k == keys.end()) return nullptr;
        auto v = k->second.values.find(name); return v == k->second.values.end() ? nullptr : &v->second;
    }
    void call(Host::RegistryCall& q) {
        using K = Host::RegistryCall::Kind;
        std::u16string base;
        if (q.kind == K::Open || q.kind == K::Create) {
            if (!resolve(q.root, base)) { q.status = 6; return; }
            std::u16string path = base;
            for (const auto& part : parts(lc(q.subkey))) path += u"\\" + part;
            if (q.kind == K::Open && !exists(path)) { q.status = 2; return; }
            if (q.kind == K::Create) { std::u16string at = base; for (const auto& part : parts(lc(q.subkey))) { at += u"\\" + part; keys[at]; } }
            q.result_handle = next; next += 4; handles[q.result_handle] = path; q.status = 0; return;
        }
        if (q.kind == K::Close) { q.status = handles.erase(q.handle) ? 0 : 6; return; }
        if (!resolve(q.handle, base)) { q.status = 6; return; }
        if (q.kind == K::Set) {
            if (fail_set_at >= 0 && sets++ >= fail_set_at) { q.status = 29; return; }
            keys[base].values[lc(q.name)] = Value{q.type, q.data}; q.status = 0; return;
        }
        if (q.kind == K::EnumKey) {
            auto kids = children(base);
            if (q.index >= kids.size()) { q.status = 259; return; }
            q.name = kids[q.index]; q.status = 0; return;
        }
        if (q.kind == K::DeleteKey) {
            std::u16string path = base;
            for (const auto& part : parts(lc(q.subkey))) path += u"\\" + part;
            if (!keys.count(path)) { q.status = 2; return; }
            if (!children(path).empty()) { q.status = 5; return; }
            for (const auto& h : handles) if (h.second == path) { q.status = 5; return; }
            keys.erase(path); q.status = 0; return;
        }
        if (q.kind == K::Query) {
            const Value* v = find(base, lc(q.name));
            if (!v) { q.status = 2; return; }
            q.type = v->type; q.data = v->data; q.status = 0; return;
        }
        q.status = 120;
    }
};

static std::vector<uint8_t> utf16z(const std::u16string& s) {
    std::vector<uint8_t> out;
    for (char16_t ch : s) { out.push_back(uint8_t(ch & 0xFF)); out.push_back(uint8_t(ch >> 8)); }
    out.push_back(0); out.push_back(0);
    return out;
}

// ---- a guest that has only its OS routes: code page for slot calls, stack, thunk page
constexpr uint32_t kStack = 0x2f000, kCode = 0x40000;
struct Env {
    Memory mem; ThunkTable table; Host host; Registry reg; MemReg registry;
    Guest guest; Cpu cpu;
    Env() : guest(mem, host, reg), cpu(mem, table) {
        mem.map(0x1000, 0x30000, PROT_R | PROT_W);
        mem.map(kCode, 0x1000, PROT_R | PROT_W);
        map_thunk_page(mem, table);
        host.registry_call = [this](Host::RegistryCall& q) { registry.call(q); };
        guest.cur_teb = 0x1000;
        guest.register_all();
        cpu.reg[ESP] = kStack; cpu.fs_base = 0x1000;
    }
    // Calls a host route the way the interpreter would hand it arguments.
    uint32_t api(const char* dll, const char* name, std::initializer_list<uint32_t> args) {
        uint32_t addr = guest.os_export_addr(table, dll, name);
        CHECK(addr != 0, "missing export %s!%s", dll, name);
        const Thunk* t = addr ? table.at(addr) : nullptr;
        if (!t) return 0;
        std::vector<uint32_t> a(args);
        uint32_t esp0 = cpu.reg[ESP], sp = esp0;
        for (auto it = a.rbegin(); it != a.rend(); ++it) { sp -= 4; mem.w32(sp, *it); }
        sp -= 4; mem.w32(sp, table.sentinel());
        cpu.reg[ESP] = sp; cpu.eip = addr; cpu.exited = false;
        uint32_t ret = t->fn(cpu);
        cpu.reg[ESP] = esp0;
        return ret;
    }
    // Runs `push args; push this; call [vtable + slot*4]` as guest code. `delta` is ESP after minus ESP before: 0 when the stub
    // popped exactly the stdcall arguments of its slot.
    uint32_t slot(uint32_t obj, unsigned index, std::initializer_list<uint32_t> args, int* delta = nullptr) {
        const uint32_t fn = mem.r32(mem.r32(obj) + index * 4);
        std::vector<uint8_t> code;
        auto push = [&code](uint32_t v) { code.push_back(0x68); for (int i = 0; i < 4; ++i) code.push_back(uint8_t(v >> (8 * i))); };
        std::vector<uint32_t> a(args);
        for (auto it = a.rbegin(); it != a.rend(); ++it) push(*it);
        push(obj);
        code.push_back(0xB8); for (int i = 0; i < 4; ++i) code.push_back(uint8_t(fn >> (8 * i)));  // mov eax, fn
        code.insert(code.end(), {0xFF, 0xD0, 0xF4});                                                // call eax; hlt
        mem.write_bytes(kCode, code.data(), uint32_t(code.size()));
        mem.protect(kCode, 0x1000, PROT_R | PROT_X);
        cpu.eip = kCode; cpu.reg[ESP] = kStack; cpu.exited = false; cpu.depth = 0;
        bool stopped = false;
        try { cpu.run(0); } catch (const Fault& f) { stopped = f.kind == FaultKind::Unsupported; }
        mem.protect(kCode, 0x1000, PROT_R | PROT_W);
        CHECK(stopped, "slot %u did not reach the hlt", index);
        if (delta) *delta = int(cpu.reg[ESP]) - int(kStack);
        return cpu.reg[EAX];
    }
};

static void test_registrar(Env& e) {
    // LoadLibraryW + GetProcAddress find the route, as Wine's register.c does.
    uint32_t name = e.guest.put_wstr(u"atl100.dll");
    uint32_t mod = e.api("kernel32.dll", "LoadLibraryW", {name});
    CHECK(mod != 0, "LoadLibraryW(atl100.dll) failed");
    uint32_t proc = e.api("kernel32.dll", "GetProcAddress", {mod, e.guest.put_str("AtlCreateRegistrar")});
    CHECK(proc != 0 && proc == e.guest.os_export_addr(e.table, "atl100.dll", "AtlCreateRegistrar"), "GetProcAddress(AtlCreateRegistrar) = 0x%08x", proc);

    const uint32_t out = e.guest.heap.alloc(16);
    CHECK(e.api("atl100.dll", "AtlCreateRegistrar", {0}) == kEPointer, "null ppReg");
    CHECK(e.api("atl100.dll", "AtlCreateRegistrar", {0x00001}) == kEPointer, "unmapped ppReg");
    e.mem.w32(out, 0);
    CHECK(e.api("atl100.dll", "AtlCreateRegistrar", {out}) == kSOk, "AtlCreateRegistrar");
    const uint32_t obj = e.mem.r32(out);
    CHECK(obj != 0, "registrar object");
    if (!obj) return;

    // 13 slots: each stub exists, pops its exact stdcall arity (this included) and answers what its slot should.
    const uint32_t vt = e.mem.r32(obj);
    for (unsigned s = 0; s < atl_registrar::kIRegistrarSlots; ++s) {
        const Thunk* t = e.table.at(e.mem.r32(vt + s * 4));
        CHECK(t != nullptr && t->argc == atl_registrar::kArity[s], "slot %u argc %u want %u", s, t ? t->argc : 0u, atl_registrar::kArity[s]);
    }
    int delta = 99;
    const uint32_t iid = e.guest.heap.alloc(16), got = e.guest.heap.alloc(4);
    auto put_iid = [&](const uint8_t (&id)[16]) { e.mem.write_bytes(iid, id, 16); };
    put_iid(atl_registrar::kIidRegistrar);
    e.mem.w32(got, 0);
    CHECK(e.slot(obj, 0, {iid, got}, &delta) == kSOk && delta == 0, "QI IRegistrar (delta %d)", delta);
    CHECK(e.mem.r32(got) == obj, "QI hands back the same object");
    put_iid(atl_registrar::kIidRegistrarBase);
    CHECK(e.slot(obj, 0, {iid, got}, &delta) == kSOk && delta == 0, "QI IRegistrarBase");
    put_iid(atl_registrar::kIidUnknown);
    CHECK(e.slot(obj, 0, {iid, got}, &delta) == kSOk && delta == 0, "QI IUnknown");
    CHECK(e.slot(obj, 1, {}, &delta) == 5u && delta == 0, "AddRef after three QIs (delta %d)", delta);
    const uint8_t other[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    put_iid(other);
    e.mem.w32(got, 0xDEAD);
    CHECK(e.slot(obj, 0, {iid, got}, &delta) == kENoInterface && delta == 0 && e.mem.r32(got) == 0, "QI of an unknown IID clears the out pointer");
    CHECK(e.slot(obj, 0, {iid, 0}) == kEPointer, "QI with a null out pointer");
    for (unsigned want = 4; want >= 1; --want) CHECK(e.slot(obj, 2, {}, &delta) == want && delta == 0, "Release to %u", want);
    for (unsigned s : {5u, 6u, 7u, 8u, 10u, 11u, 12u}) {
        uint32_t r =atl_registrar::kArity[s] == 2 ? e.slot(obj, s, {0}, &delta) : e.slot(obj, s, {0, 0, 0}, &delta);
        CHECK(r == kENotImpl && delta == 0, "slot %u answers E_NOTIMPL and balances the stack (hr 0x%08x delta %d)", s, r, delta);
    }
    CHECK(e.slot(obj, 3, {0, 0}) == kEPointer && e.slot(obj, 9, {0}) == kEPointer, "null strings are E_POINTER");

    auto add = [&](const char16_t* key, const char16_t* item) { return e.slot(obj, 3, {e.guest.put_wstr(key), e.guest.put_wstr(item)}, &delta); };
    auto reg_script = [&](const std::u16string& script) { uint32_t r = e.slot(obj, 9, {e.guest.put_wstr(script)}, &delta); CHECK(delta == 0, "StringRegister balances the stack"); return r; };
    auto value = [&](const char16_t* path, const char16_t* vname = u"") { return e.registry.find(path, vname); };

    // Replacements are case-insensitive, the newest item of a key wins, and %% is a literal percent.
    CHECK(add(u"MODULE", u"C:\\old\\wic.dll") == kSOk && add(u"module", u"C:\\x\\wic.dll") == kSOk, "AddReplacement");
    CHECK(add(u"SystemRoot", u"C:\\Windows") == kSOk, "AddReplacement SystemRoot");
    const std::u16string gcls = u"{389EA17B-5078-4CDE-B6EF-25C15175C751}";
    const std::u16string script = uR"RGS(
HKCR {
    NoRemove CLSID {
        ForceRemove {389EA17B-5078-4CDE-B6EF-25C15175C751} = s 'PNG Decoder' {
            val ContainerFormat = s '{27949969-876A-41D7-9447-568F6A35A4DC}'
            val 'Version' = d '3'
            val Bin = b '0aFF'
            val Quote = s 'it''s 100%%'
            InprocServer32 = s '%Module%' {
                val ThreadingModel = s 'Both'
                val Root = s '%SYSTEMROOT%\system32'
            }
        }
    }
}
HKLM { Software { val A = s 'x' } }
HKEY_CURRENT_USER { Software { val B = d '4294967295' } }
HKU { Software { val C = d '-1' val D = b '' } }
)RGS";
    CHECK(reg_script(script) == kSOk, "StringRegister of the full script");
    const std::u16string clsid = u"hkcr\\clsid\\{389ea17b-5078-4cde-b6ef-25c15175c751}";
    const auto* v = value(clsid.c_str());
    CHECK(v && v->type == 1 && v->data == utf16z(u"PNG Decoder"), "default value of the key");
    v = value(clsid.c_str(), u"containerformat");
    CHECK(v && v->type == 1 && v->data.size() == 78, "a 38 character GUID is 78 bytes with its NUL (%zu)", v ? v->data.size() : 0);
    v = value(clsid.c_str(), u"version");
    CHECK(v && v->type == 4 && v->data == std::vector<uint8_t>({3, 0, 0, 0}), "val d");
    v = value(clsid.c_str(), u"bin");
    CHECK(v && v->type == 3 && v->data == std::vector<uint8_t>({0x0a, 0xff}), "val b");
    v = value(clsid.c_str(), u"quote");
    CHECK(v && v->data == utf16z(u"it's 100%"), "'' is a quote and %% a percent");
    v = value((clsid + u"\\inprocserver32").c_str());
    CHECK(v && v->data == utf16z(u"C:\\x\\wic.dll"), "%%Module%% expands to the newest replacement, any case");
    v = value((clsid + u"\\inprocserver32").c_str(), u"threadingmodel");
    CHECK(v && v->data == utf16z(u"Both"), "nested val");
    v = value((clsid + u"\\inprocserver32").c_str(), u"root");
    CHECK(v && v->data == utf16z(u"C:\\Windows\\system32"), "SystemRoot replacement");
    v = value(u"hklm\\software", u"a");
    CHECK(v && v->data == utf16z(u"x"), "HKLM");
    v = value(u"hkcu\\software", u"b");
    CHECK(v && v->type == 4 && v->data == std::vector<uint8_t>({0xff, 0xff, 0xff, 0xff}), "HKEY_CURRENT_USER, d '4294967295'");
    v = value(u"hku\\software", u"c");
    CHECK(v && v->data == std::vector<uint8_t>({0xff, 0xff, 0xff, 0xff}), "HKU, d '-1'");
    v = value(u"hku\\software", u"d");
    CHECK(v && v->type == 3 && v->data.empty(), "empty b");
    CHECK(e.registry.handles.empty(), "the script leaked %zu registry handles", e.registry.handles.size());

    // NoRemove keeps what is there, ForceRemove drops the old subtree first, Delete removes a tree, and a missing key is no error.
    CHECK(reg_script(u"HKCR { NoRemove CLSID { NoRemove {389EA17B-5078-4CDE-B6EF-25C15175C751} { val Extra = s 'e' } } }") == kSOk, "NoRemove");
    CHECK(value(clsid.c_str(), u"extra") && value(clsid.c_str(), u"containerformat") && e.registry.keys.count(clsid + u"\\inprocserver32"), "NoRemove leaves existing data");
    CHECK(reg_script(u"HKCR { NoRemove CLSID { ForceRemove {389EA17B-5078-4CDE-B6EF-25C15175C751} { val Fresh = s 'f' } } }") == kSOk, "ForceRemove");
    CHECK(value(clsid.c_str(), u"fresh") && !value(clsid.c_str(), u"containerformat") && !e.registry.keys.count(clsid + u"\\inprocserver32"), "ForceRemove drops the old subtree");
    CHECK(reg_script(u"HKCR { NoRemove CLSID { Delete {389EA17B-5078-4CDE-B6EF-25C15175C751} Delete {00000000-0000-0000-0000-000000000000} } }") == kSOk, "Delete");
    CHECK(!e.registry.keys.count(clsid) && e.registry.keys.count(u"hkcr\\clsid"), "Delete removes the tree and no more");
    CHECK(e.registry.handles.empty(), "ForceRemove and Delete leaked %zu registry handles", e.registry.handles.size());

    // Invalid syntax is DISP_E_EXCEPTION (a bad hex digit is E_FAIL), and nothing leaks a handle.
    struct Bad { const char16_t* script; uint32_t hr; const char* what; };
    const Bad bad[] = {
        {u"HKXX { }", kDispException, "unknown root"},
        {u"HKCR Foo", kDispException, "no { after the root"},
        {u"HKCR { Foo { val X = s 'v' }", kDispException, "unterminated block"},
        {u"HKCR { Foo", kDispException, "block never opened or closed"},
        {u"HKCR { Foo = x 'v' }", kDispException, "unknown value type"},
        {u"HKCR { Foo = ss 'v' }", kDispException, "value type of two characters"},
        {u"HKCR { val Foo }", kDispException, "val without ="},
        {u"HKCR { val X = s 'oops }", kDispException, "unterminated quote"},
        {u"HKCR { Foo = b '0A0' }", kEFail, "odd hex length"},
        {u"HKCR { Foo = b '0G' }", kEFail, "bad hex digit"},
        {u"HKCR { Foo = s '%NOPE%' }", kDispException, "unknown replacement"},
        {u"HKCR { Foo = s '50%' }", kDispException, "lone percent"},
    };
    for (const Bad& b : bad) CHECK(reg_script(b.script) == b.hr, "%s", b.what);
    std::u16string deep = u"HKCR { ";
    for (int i = 0; i < 70; ++i) deep += u"a { ";
    CHECK(reg_script(deep) == kDispException, "nesting beyond the depth cap");
    CHECK(reg_script(u"") == kSOk && reg_script(u"  \r\n\t ") == kSOk, "an empty script is fine, as in Wine");
    CHECK(e.registry.handles.empty(), "invalid scripts leaked %zu registry handles", e.registry.handles.size());

    // A failing registry write is its HRESULT, and the handles are still closed.
    e.registry.sets = 0; e.registry.fail_set_at = 0;
    CHECK(reg_script(u"HKCR { Foo { val X = s 'v' } }") == kWriteFault, "ERROR_WRITE_FAULT -> 0x8007001D");
    e.registry.fail_set_at = -1;
    CHECK(e.registry.handles.empty(), "a failed write leaked %zu registry handles", e.registry.handles.size());

    // The registrar holds at most 1 Mi UTF-16 chars of replacements in total: an overwrite swaps its share, Clear resets it.
    {
        const uint32_t key_a = e.guest.put_wstr(u"BigA"), key_b = e.guest.put_wstr(u"BigB"), small = e.guest.put_wstr(u"s");
        const uint32_t big = e.guest.put_wstr(std::u16string(600000, u'a'));
        CHECK(e.slot(obj, 3, {key_a, big}) == kSOk, "600000 chars fit");
        CHECK(e.slot(obj, 3, {key_b, big}) == kOutOfMemory, "a second 600000 chars pass the total cap");
        CHECK(e.slot(obj, 3, {key_a, small}) == kSOk && e.slot(obj, 3, {key_b, big}) == kSOk, "an overwrite gives its share back");
        CHECK(e.slot(obj, 3, {key_a, big}) == kOutOfMemory, "an overwrite that grows past the cap fails");
        CHECK(e.slot(obj, 4, {}) == kSOk && e.slot(obj, 3, {key_a, big}) == kSOk && e.slot(obj, 3, {key_b, big}) == kOutOfMemory, "Clear resets the total");
    }

    // ClearReplacements drops every replacement.
    CHECK(e.slot(obj, 4, {}, &delta) == kSOk && delta == 0, "ClearReplacements");
    CHECK(reg_script(u"HKCR { Foo = s '%MODULE%' }") == kDispException, "a cleared replacement is unknown");

    // The last Release frees the proxy.
    CHECK(e.slot(obj, 2, {}, &delta) == 0 && delta == 0, "final Release");
    CHECK(e.guest.host.com.live() == 0, "%u proxies still live", e.guest.host.com.live());
}

// The batch guard around a registration: Begin, then Commit on success or Rollback on failure or an exception.
static void test_batch_scope() {
    struct Log { std::vector<Host::RegistryBatch> ops; bool begin_ok = true; } log;
    Host host;
    host.registry_batch = [&log](Host::RegistryBatch op) { log.ops.push_back(op); return op != Host::RegistryBatch::Begin || log.begin_ok; };
    using Op = Host::RegistryBatch;
    { atl_registrar::BatchScope scope(host); scope.commit = true; CHECK(scope.finish(), "commit reported"); }
    CHECK((log.ops == std::vector<Op>{Op::Begin, Op::Commit}), "Begin then Commit");
    log.ops.clear();
    { atl_registrar::BatchScope scope(host); CHECK(!scope.finish(), "a failed registration does not report a commit"); }
    CHECK((log.ops == std::vector<Op>{Op::Begin, Op::Rollback}), "Begin then Rollback");
    log.ops.clear();
    try { atl_registrar::BatchScope scope(host); scope.commit = true; throw 1; } catch (int) {}
    CHECK((log.ops == std::vector<Op>{Op::Begin, Op::Rollback}), "an exception rolls back");
    log.ops.clear(); log.begin_ok = false;
    { atl_registrar::BatchScope scope(host); scope.commit = true; CHECK(scope.begun && !scope.ok, "Begin failure is visible"); CHECK(!scope.finish(), "no commit after a failed Begin"); }
    CHECK((log.ops == std::vector<Op>{Op::Begin, Op::Rollback}), "a failed Begin is still balanced");
    Host bare;
    { atl_registrar::BatchScope scope(bare); scope.commit = true; CHECK(!scope.begun && scope.finish(), "no batch callback: writes go through one by one"); }
}

// Donor gating without donors: other DLLs and a missing windowscodecs.dll never open a batch.
static void test_gating(Env& e) {
    int begins = 0;
    e.host.registry_batch = [&begins](Host::RegistryBatch op) { if (op == Host::RegistryBatch::Begin) ++begins; return true; };
    e.guest.register_donor_if_needed(e.cpu, "d3dx9_43.dll");
    e.guest.register_donor_if_needed(e.cpu, "windowscodecs.dll");
    e.guest.register_donor_if_needed(e.cpu, "sub/windowscodecs.dll");
    CHECK(begins == 0, "no batch for other DLLs or a DLL that is not loaded (%d)", begins);
}

// ---- --with-donors: real d3dx9_43.dll and windowscodecs.dll
static const unsigned char kPng2x2[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
    0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x08, 0x02, 0x00, 0x00, 0x00, 0xfd, 0xd4, 0x9a,
    0x73, 0x00, 0x00, 0x00, 0x16, 0x49, 0x44, 0x41, 0x54, 0x78, 0xda, 0x63, 0xf8, 0xcf, 0xc0, 0xc0,
    0xf0, 0x9f, 0x81, 0x91, 0x81, 0xe1, 0xff, 0xff, 0xff, 0x0c, 0x00, 0x1e, 0xf6, 0x04, 0xfd, 0x0b,
    0x31, 0x7c, 0x09, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
};
static const unsigned char kBmp2x2[] = {
    0x42, 0x4d, 0x46, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x36, 0x00, 0x00, 0x00, 0x28, 0x00,
    0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01, 0x00, 0x18, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0xc4, 0x0e, 0x00, 0x00, 0xc4, 0x0e, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0x00, 0x00, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00,
    0xff, 0x00, 0xff, 0x00, 0x00, 0x00,
};
static const unsigned char kJpeg2x2[] = {
    0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01, 0x01, 0x00, 0x00, 0x01,
    0x00, 0x01, 0x00, 0x00, 0xff, 0xdb, 0x00, 0x43, 0x00, 0x28, 0x1c, 0x1e, 0x23, 0x1e, 0x19, 0x28,
    0x23, 0x21, 0x23, 0x2d, 0x2b, 0x28, 0x30, 0x3c, 0x64, 0x41, 0x3c, 0x37, 0x37, 0x3c, 0x7b, 0x58,
    0x5d, 0x49, 0x64, 0x91, 0x80, 0x99, 0x96, 0x8f, 0x80, 0x8c, 0x8a, 0xa0, 0xb4, 0xe6, 0xc3, 0xa0,
    0xaa, 0xda, 0xad, 0x8a, 0x8c, 0xc8, 0xff, 0xcb, 0xda, 0xee, 0xf5, 0xff, 0xff, 0xff, 0x9b, 0xc1,
    0xff, 0xff, 0xff, 0xfa, 0xff, 0xe6, 0xfd, 0xff, 0xf8, 0xff, 0xdb, 0x00, 0x43, 0x01, 0x2b, 0x2d,
    0x2d, 0x3c, 0x35, 0x3c, 0x76, 0x41, 0x41, 0x76, 0xf8, 0xa5, 0x8c, 0xa5, 0xf8, 0xf8, 0xf8, 0xf8,
    0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8,
    0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8,
    0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xf8, 0xff, 0xc0,
    0x00, 0x11, 0x08, 0x00, 0x02, 0x00, 0x02, 0x03, 0x01, 0x22, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11,
    0x01, 0xff, 0xc4, 0x00, 0x15, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0xff, 0xc4, 0x00, 0x1b, 0x10, 0x00, 0x03, 0x00,
    0x02, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02,
    0x03, 0x04, 0x11, 0x21, 0x61, 0xff, 0xc4, 0x00, 0x15, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x04, 0xff, 0xc4, 0x00, 0x17,
    0x11, 0x00, 0x03, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x01, 0x31, 0x02, 0xff, 0xda, 0x00, 0x0c, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11,
    0x00, 0x3f, 0x00, 0xa5, 0xab, 0x8e, 0x1e, 0xa6, 0x16, 0xe2, 0x5b, 0x71, 0x3d, 0xf1, 0xe0, 0x00,
    0x07, 0x49, 0xb5, 0x59, 0xff, 0xd9,
};

struct BatchCounts { int begin = 0, commit = 0, rollback = 0; size_t handles_at_commit = SIZE_MAX; };

// One guest process over a shared registry: a stand-in executable image, the donor directory as the DLL source.
struct Process {
    Memory mem; ThunkTable table; Host host; Registry reg; Guest guest; Cpu cpu;
    Process(const std::string& dir, MemReg& registry, BatchCounts& counts) : guest(mem, host, reg), cpu(mem, table) {
        host.registry_call = [&registry](Host::RegistryCall& q) { registry.call(q); };
        host.registry_batch = [&counts, &registry](Host::RegistryBatch op) {
            if (op == Host::RegistryBatch::Begin) ++counts.begin;
            else if (op == Host::RegistryBatch::Commit) { ++counts.commit; counts.handles_at_commit = registry.handles.size(); }
            else ++counts.rollback;
            return true;
        };
        host.diag = [](const std::string& line) { std::printf("  guest: %s\n", line.c_str()); };
        guest.exe_path = "wic-test"; guest.cmdline = guest.exe_path;
        guest.register_all();
        guest.preseed_os_modules(table);
        guest.dll_source = [dir](const std::string& name) {
            std::ifstream f(dir + "/" + name, std::ios::binary);
            return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        };
        map_thunk_page(mem, table);
        mem.map(0x400000, 0x2000, PROT_R | PROT_W);
        Image img; img.base = 0x400000; img.size = 0x2000; img.entry = 0x401000;
        init_process(mem, cpu, img);
        guest.image_base = img.base; guest.image_size = img.size; guest.image_entry = img.entry;
        guest.add_module("wic-test", img.base);
        guest.sync_ldr();
        init_process_parameters(guest);
    }
    uint32_t export_addr(const char* dll, const char* name) {
        auto it = guest.dlls.find(dll);
        return it == guest.dlls.end() ? 0 : dll_export_addr(it->second, name, guest.dlls);
    }
};

static void decode(Process& p, const char* label, const unsigned char* bytes, uint32_t size, uint32_t format) {
    const uint32_t fn = p.export_addr("d3dx9_43.dll", "d3dxgetimageinfofromfileinmemory");
    CHECK(fn != 0, "d3dx9_43 exports D3DXGetImageInfoFromFileInMemory");
    if (!fn) return;
    const uint32_t data = p.guest.heap.alloc(size), info = p.guest.heap.alloc(28);
    p.mem.write_bytes(data, bytes, size);
    uint32_t zeros[7] = {};
    p.mem.write_bytes(info, zeros, 28);
    const uint32_t hr = p.cpu.call(fn, {data, size, info});
    CHECK(hr == 0, "%s: D3DXGetImageInfoFromFileInMemory = 0x%08x (D3D_OK)", label, hr);
    CHECK(p.mem.r32(info) == 2 && p.mem.r32(info + 4) == 2, "%s: size %ux%u", label, p.mem.r32(info), p.mem.r32(info + 4));
    CHECK(p.mem.r32(info + 24) == format, "%s: D3DXIMAGE_FILEFORMAT %u want %u", label, p.mem.r32(info + 24), format);
}

// Runs one donor step; a guest fault is a failed check that names the host route it hit, not an abort.
template <class Step> static bool guarded(Process& p, const char* what, Step&& step) {
    try { step(); return true; }
    catch (const Fault& f) {
        const Thunk* t = p.table.at(f.eip);
        const std::string route = t ? t->dll + "!" + t->name : std::string("guest code");
        CHECK(false, "%s: guest fault in %s: %s", what, route.c_str(), f.what());
        return false;
    }
}

static void test_donors(const std::string& dir) {
    MemReg registry; BatchCounts counts;
    {
        Process p(dir, registry, counts);
        bool loaded = false;
        if (!guarded(p, "load d3dx9_43.dll", [&] { loaded = p.guest.load_guest_dll(&p.cpu, "d3dx9_43.dll", p.table) != 0; })) return;
        CHECK(loaded, "d3dx9_43.dll did not load from %s", dir.c_str());
        CHECK(counts.begin == 0 && registry.keys.empty(), "d3dx9_43.dll alone registers nothing");
        enum { kBmp = 0, kJpg = 1, kPng = 3 };  // D3DXIMAGE_FILEFORMAT
        if (!guarded(p, "decode PNG", [&] { decode(p, "PNG", kPng2x2, sizeof kPng2x2, kPng); })) return;
        CHECK(counts.begin == 1 && counts.commit == 1 && counts.rollback == 0, "DllRegisterServer ran once in one batch (begin %d commit %d rollback %d)", counts.begin, counts.commit, counts.rollback);
        guarded(p, "decode BMP", [&] { decode(p, "BMP", kBmp2x2, sizeof kBmp2x2, kBmp); });
        guarded(p, "decode JPEG", [&] { decode(p, "JPEG", kJpeg2x2, sizeof kJpeg2x2, kJpg); });
        CHECK(counts.begin == 1, "later decodes do not register again (%d batches)", counts.begin);
        CHECK(registry.keys.count(u"hkcr\\clsid\\{6b462062-7cbf-400d-9fdb-813dd10f2778}\\inprocserver32"), "InprocServer32 of the imaging factory");
        const auto* format = registry.find(u"hkcr\\clsid\\{389ea17b-5078-4cde-b6ef-25c15175c751}", u"containerformat");
        CHECK(format && format->type == 1 && format->data.size() == 78, "PNG ContainerFormat is 78 bytes (%zu)", format ? format->data.size() : 0);
        // Sampled when the batch committed: the decode path keeps its own component keys open afterwards, the registration must not.
        CHECK(counts.handles_at_commit == 0, "registration left %zu registry handles open", counts.handles_at_commit);
    }
    // A second process over the same registry finds the decoder category and skips the registration.
    Process again(dir, registry, counts);
    bool reloaded = false;
    guarded(again, "load windowscodecs.dll", [&] { reloaded = again.guest.load_guest_dll(&again.cpu, "windowscodecs.dll", again.table) != 0; });
    CHECK(reloaded, "windowscodecs.dll did not load");
    CHECK(counts.begin == 1, "a second load skips DllRegisterServer (%d batches)", counts.begin);
}

int main(int argc, char** argv) {
    std::string donors;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--with-donors") && i + 1 < argc) donors = argv[++i];
        else { std::printf("usage: x86-wic-registrar [--with-donors <dir>]\n"); return 2; }
    }
    { Env e; test_registrar(e); }
    test_batch_scope();
    { Env e; test_gating(e); }
    if (!donors.empty()) test_donors(donors);
    if (g_failures) { std::printf("X86-WIC-REGISTRAR FAIL: %d of %d checks\n", g_failures, g_checks); return 1; }
    std::printf("X86-WIC-REGISTRAR PASS: %d checks%s\n", g_checks, donors.empty() ? "" : " (with donors)");
    return 0;
}
