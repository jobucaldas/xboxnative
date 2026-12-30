// SPDX-License-Identifier: GPL-3.0-or-later
// End to end test of the wrong-arch P/Invoke bridge on pure Linux. The real SignatureCatalog reads mock Mono
// metadata, the real ThunkPool is bound to exports of a 32-bit fixture DLL, and the real x86::LibrarySession runs
// them through mono_pinvoke_probe.h, the wiring the launcher uses. Thunks are called directly as 64-bit host functions.
// Usage: mono-pinvoke-bridge <dir holding fixture.dll>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include "../host/mono_implmap.h"
#include "../host/mono_pinvoke_probe.h"
#include "../host/x86/x86_library.h"

namespace pin = mono_pinvoke_x86;
namespace probe = mono_pinvoke_probe;
using Thunk = pin::ThunkPool::ThunkFn;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

static std::vector<uint8_t> slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    return std::vector<uint8_t>{std::istreambuf_iterator<char>(f), {}};
}

// Bridge and guest notes in arrival order. The pool logs on the calling thread, the guest tee on the worker.
struct Log {
    std::mutex mutex;
    std::vector<std::string> lines;
    void add(const std::string& text) { std::lock_guard<std::mutex> lock(mutex); lines.push_back(text); }
    std::vector<std::string> snapshot() { std::lock_guard<std::mutex> lock(mutex); return lines; }
    bool has(const std::string& part) {
        for (const auto& line : snapshot()) if (line.find(part) != std::string::npos) return true;
        return false;
    }
    size_t longest() { size_t n = 0; for (const auto& line : snapshot()) n = std::max(n, line.size()); return n; }
};

// ---- is_pe32_i386_header

static std::vector<uint8_t> pe_buffer(uint32_t lfanew, uint16_t machine, size_t size, uint16_t magic = 0x010B,
                                      uint16_t optional_size = 0x00E0) {
    std::vector<uint8_t> b(size, 0);
    auto put = [&b](size_t at, uint32_t v, unsigned n) { for (unsigned i = 0; i < n && at + i < b.size(); ++i) b[at + i] = uint8_t(v >> (8 * i)); };
    put(0, 0x5a4d, 2);
    put(0x3c, lfanew, 4);
    if (uint64_t(lfanew) + 26 <= size) {
        put(lfanew, 0x4550, 4);
        put(size_t(lfanew) + 4, machine, 2);
        put(size_t(lfanew) + 20, optional_size, 2);
        put(size_t(lfanew) + 24, magic, 2);
    }
    return b;
}

// A PE32 i386 image with a 16 entry data directory table whose CLR slot (14) holds rva and size.
static std::vector<uint8_t> pe_with_clr(uint32_t rva, uint32_t size, uint32_t directories = 16, uint16_t optional_size = 0x00E0,
                                        size_t buffer = 0x200) {
    std::vector<uint8_t> b = pe_buffer(0x80, 0x014C, buffer, 0x010B, optional_size);
    auto put = [&b](size_t at, uint32_t v) { for (unsigned i = 0; i < 4 && at + i < b.size(); ++i) b[at + i] = uint8_t(v >> (8 * i)); };
    const size_t optional = 0x80 + 24;
    put(optional + 92, directories);
    put(optional + 96 + 14 * 8, rva);
    put(optional + 96 + 14 * 8 + 4, size);
    return b;
}

static bool pe32(const std::vector<uint8_t>& b) { return probe::is_pe32_i386_header(b.data(), b.size()); }

static void test_header(const std::vector<uint8_t>& real) {
    CHECK(pe32(pe_buffer(0x80, 0x014C, 0x100)));
    const auto full = pe_buffer(0x80, 0x014C, 0x100);
    CHECK(probe::is_pe32_i386_header(full.data(), 0x9A));   // the optional header magic ends exactly at the buffer end
    CHECK(!probe::is_pe32_i386_header(full.data(), 0x99));  // one byte short
    CHECK(!probe::is_pe32_i386_header(full.data(), 0x86));
    CHECK(!probe::is_pe32_i386_header(full.data(), 0x84));
    CHECK(!probe::is_pe32_i386_header(full.data(), 0x80));

    // The optional header: PE32 magic only, and room for it.
    CHECK(!pe32(pe_buffer(0x80, 0x014C, 0x100, 0x020B)));     // i386 Machine with PE32+ magic
    CHECK(!pe32(pe_buffer(0x80, 0x014C, 0x100, 0x0107)));     // ROM image
    CHECK(!pe32(pe_buffer(0x80, 0x014C, 0x100, 0x0000)));
    CHECK(!pe32(pe_buffer(0x80, 0x014C, 0x100, 0x010B, 0)));  // no optional header at all
    CHECK(!pe32(pe_buffer(0x80, 0x014C, 0x100, 0x010B, 1)));
    CHECK(pe32(pe_buffer(0x80, 0x014C, 0x100, 0x010B, 2)));   // just the magic
    CHECK(!pe32(pe_buffer(0x80, 0x8664, 0x100))); // PE32+ x64
    CHECK(!pe32(pe_buffer(0x80, 0xAA64, 0x100))); // arm64
    CHECK(!pe32(pe_buffer(0x80, 0x01C4, 0x100))); // arm
    CHECK(!pe32(pe_buffer(0x80, 0x0000, 0x100)));
    CHECK(pe32(pe_buffer(4, 0x014C, 0x100)));     // the smallest e_lfanew the check accepts
    CHECK(!pe32(pe_buffer(3, 0x014C, 0x100)));
    CHECK(!pe32(pe_buffer(0, 0x014C, 0x100)));

    auto bad_dos = pe_buffer(0x80, 0x014C, 0x100); bad_dos[0] = 'Z'; bad_dos[1] = 'M';
    CHECK(!pe32(bad_dos));
    auto bad_sig = pe_buffer(0x80, 0x014C, 0x100); bad_sig[0x81] = 'X';
    CHECK(!pe32(bad_sig));
    auto bad_tail = pe_buffer(0x80, 0x014C, 0x100); bad_tail[0x83] = 1;
    CHECK(!pe32(bad_tail));

    CHECK(!probe::is_pe32_i386_header(nullptr, 0x100));
    CHECK(!probe::is_pe32_i386_header(nullptr, 0));
    const auto ok = pe_buffer(0x80, 0x014C, 0x100);
    CHECK(!probe::is_pe32_i386_header(ok.data(), 0));
    CHECK(!probe::is_pe32_i386_header(ok.data(), 2));
    CHECK(!probe::is_pe32_i386_header(ok.data(), 63));
    CHECK(!probe::is_pe32_i386_header(ok.data(), 0x3F));
    CHECK(!pe32(pe_buffer(0x80, 0x014C, 64)));    // a DOS header only

    // e_lfanew beyond or wrapping the buffer.
    for (uint32_t lfanew : {0x100u, 0xFAu, 0xFBu, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFF0u, 0xFFFFFFFAu, 0xFFFFFFFBu, 0xFFFFFFFFu}) {
        std::vector<uint8_t> b = pe_buffer(0x80, 0x014C, 0x100);
        for (unsigned i = 0; i < 4; ++i) b[0x3c + i] = uint8_t(lfanew >> (8 * i));
        CHECK(!pe32(b));
    }

    // The fixture DLL as built, and the same bytes patched to x64.
    CHECK(real.size() > 0x200 && pe32(real));
    std::vector<uint8_t> head(real.begin(), real.begin() + 0x400);
    CHECK(pe32(head));
    std::vector<uint8_t> x64 = real;
    const uint32_t nt = uint32_t(x64[0x3c]) | (uint32_t(x64[0x3d]) << 8) | (uint32_t(x64[0x3e]) << 16) | (uint32_t(x64[0x3f]) << 24);
    x64[nt + 4] = 0x64; x64[nt + 5] = 0x86;
    CHECK(!pe32(x64));
}

static bool native(const std::vector<uint8_t>& b) { return probe::is_native_pe32_i386(b.data(), b.size()); }
static bool clr(const std::vector<uint8_t>& b) { return probe::has_clr_header(b.data(), b.size()); }

// An AnyCPU managed assembly is a PE32 i386 image too: only a native one is a P/Invoke target.
static void test_native_check(const std::vector<uint8_t>& real) {
    CHECK(pe32(pe_with_clr(0x2000, 0x48)) && clr(pe_with_clr(0x2000, 0x48)) && !native(pe_with_clr(0x2000, 0x48)));
    CHECK(native(pe_with_clr(0, 0)) && !clr(pe_with_clr(0, 0)));                // an empty CLR slot
    CHECK(native(pe_with_clr(0x2000, 0)) && native(pe_with_clr(0, 0x48)));
    CHECK(native(pe_with_clr(0x2000, 0x48, 14, 0x00E0, 0x100)) && !clr(pe_with_clr(0x2000, 0x48, 14, 0x00E0, 0x100)));  // the table stops before the CLR slot, buffer ends at NumberOfRvaAndSizes
    CHECK(native(pe_with_clr(0x2000, 0x48, 16, 0x60)) && !clr(pe_with_clr(0x2000, 0x48, 16, 0x60)));                     // an optional header too small to hold it
    CHECK(!native(pe_with_clr(0x2000, 0x48, 16, 0x00E0, 0x16F)) && !clr(pe_with_clr(0x2000, 0x48, 16, 0x00E0, 0x16F)));  // the slot is cut off by the buffer: fails closed
    CHECK(!native(pe_buffer(0x80, 0x014C, 0xB0, 0x010B, 0x00E0)) && !clr(pe_buffer(0x80, 0x014C, 0xB0, 0x010B, 0x00E0)));  // NumberOfRvaAndSizes is cut off by the buffer
    CHECK(clr(pe_with_clr(0x2000, 0x48, 16, 0x00E0, 0x178)) && !native(pe_with_clr(0x2000, 0x48, 16, 0x00E0, 0x178)));   // the CLR slot ends exactly at the buffer end
    CHECK(!clr(pe_buffer(0x80, 0x8664, 0x200)) && !native(pe_buffer(0x80, 0x8664, 0x200)));
    CHECK(!clr(std::vector<uint8_t>(10, 0)) && !native(std::vector<uint8_t>(10, 0)));
    CHECK(native(real) && !clr(real));                                          // the fixture is native
    std::vector<uint8_t> managed = real;
    const size_t nt = size_t(managed[0x3c]) | (size_t(managed[0x3d]) << 8);
    const size_t slot = nt + 24 + 96 + 14 * 8;
    if (slot + 8 <= managed.size()) {
        managed[slot] = 0x00; managed[slot + 1] = 0x20; managed[slot + 4] = 0x48;
        CHECK(clr(managed) && !native(managed));                                // the fixture patched into a managed image
    } else {
        CHECK(false);
    }
}

// Which module keys the bridge takes: the app-local policy's, plus the game's own steam_api.dll.
static void test_bridgeable_keys() {
    const auto allowed = [](const std::string& key) { return !x86::app_local_dll_path(key).empty(); };
    CHECK(probe::is_bridgeable_dll_key("fixture.dll", allowed("fixture.dll")));
    CHECK(probe::is_bridgeable_dll_key("native_plugin.dll", allowed("native_plugin.dll")));
    CHECK(!allowed("steam_api.dll"));                                           // the host policy keeps refusing it
    CHECK(probe::is_bridgeable_dll_key("steam_api.dll", allowed("steam_api.dll")));
    CHECK(probe::is_bridgeable_dll_key("steam_api64.dll", allowed("steam_api64.dll")) == allowed("steam_api64.dll"));  // host policy only; an x64 file fails the header check
    CHECK(!probe::is_bridgeable_dll_key("steamclient.dll", allowed("steamclient.dll")));
    CHECK(!probe::is_bridgeable_dll_key("steamclient64.dll", allowed("steamclient64.dll")));
    CHECK(!probe::is_bridgeable_dll_key("api-ms-win-core-file-l1-1-0.dll", allowed("api-ms-win-core-file-l1-1-0.dll")));
    CHECK(!probe::is_bridgeable_dll_key("ext-ms-win-foo-l1-1-0.dll", allowed("ext-ms-win-foo-l1-1-0.dll")));
    CHECK(!probe::is_bridgeable_dll_key("msvcr120.dll", allowed("msvcr120.dll")));
    CHECK(!probe::is_bridgeable_dll_key("d3dx9_43.dll", allowed("d3dx9_43.dll")));
    CHECK(!probe::is_bridgeable_dll_key("kernel32.dll", allowed("kernel32.dll")));
    CHECK(!probe::is_bridgeable_dll_key("user32.dll", allowed("user32.dll")));
    // The predicate alone: the name steam_api.dll opens it, everything else follows the host policy.
    CHECK(probe::is_bridgeable_dll_key("steam_api.dll", false));
    CHECK(!probe::is_bridgeable_dll_key("Steam_Api.dll", false));               // keys arrive lowercase
    CHECK(!probe::is_bridgeable_dll_key("steam_api.dll.dll", false));
    CHECK(probe::is_bridgeable_dll_key("anything.dll", true));
    CHECK(!probe::is_bridgeable_dll_key("anything.dll", false));
}

// ---- mock Mono metadata, enough for the real SignatureCatalog

namespace mock {
struct Type { int raw = 0; bool byref = false; };
struct Sig { std::vector<Type*> params; Type* ret = nullptr; };
struct Method { Sig* sig = nullptr; };
struct Table { std::vector<std::vector<uint32_t>> rows; };
struct Image {
    Table implmap, modref;
    std::vector<std::string> strings{std::string()};
    std::map<uint32_t, Method> methods;
};
struct Assembly { Image* image = nullptr; };

struct World {
    std::deque<Type> types;
    std::deque<Sig> sigs;
    std::deque<Image> images;
    std::deque<Assembly> assemblies;
    Type* type(int raw) { types.push_back(Type{raw, false}); return &types.back(); }
    uint32_t str(Image& image, const std::string& text) {
        image.strings.push_back(text);
        return uint32_t(image.strings.size() - 1);
    }
    // One MethodDef with an ImplMap row into `dll` (a ModuleRef row of its own per import).
    void import(Image& image, uint32_t rid, const std::string& dll, const std::string& name, uint16_t flags,
                std::vector<int> params, int ret) {
        Sig sig;
        for (int raw : params) sig.params.push_back(type(raw));
        sig.ret = type(ret);
        sigs.push_back(std::move(sig));
        image.methods[0x06000000u | rid] = Method{&sigs.back()};
        image.modref.rows.push_back({str(image, dll)});
        image.implmap.rows.push_back({flags, (rid << 1) | 1u, str(image, name), uint32_t(image.modref.rows.size())});
    }
};

void* assembly_get_image(void* assembly) { return static_cast<Assembly*>(assembly)->image; }
const void* image_get_table_info(void* image, int table_id) {
    auto* img = static_cast<Image*>(image);
    return table_id == 0x1C ? static_cast<const void*>(&img->implmap) : table_id == 0x1A ? static_cast<const void*>(&img->modref) : nullptr;
}
int table_info_get_rows(const void* table) { return int(static_cast<const Table*>(table)->rows.size()); }
void metadata_decode_row(const void* table, int idx, uint32_t* res, int res_size) {
    const auto& row = static_cast<const Table*>(table)->rows.at(size_t(idx));
    for (int k = 0; k < res_size; ++k) res[k] = size_t(k) < row.size() ? row[size_t(k)] : 0u;
}
const char* metadata_string_heap(void* image, uint32_t index) {
    auto* img = static_cast<Image*>(image);
    return index < img->strings.size() ? img->strings[index].c_str() : nullptr;
}
void* get_method(void* image, uint32_t token, void*) {
    auto* img = static_cast<Image*>(image);
    auto it = img->methods.find(token);
    return it == img->methods.end() ? nullptr : &it->second;
}
void* method_signature(void* method) { return static_cast<Method*>(method)->sig; }
void* signature_get_params(void* sig, void** iter) {
    const auto* s = static_cast<Sig*>(sig);
    const size_t index = size_t(reinterpret_cast<uintptr_t>(*iter));
    if (index >= s->params.size()) return nullptr;
    *iter = reinterpret_cast<void*>(uintptr_t(index + 1));
    return s->params[index];
}
void* signature_get_return_type(void* sig) { return static_cast<Sig*>(sig)->ret; }
int signature_is_instance(void*) { return 0; }
int type_get_type(void* type) { return static_cast<Type*>(type)->raw; }
int type_is_byref(void* type) { return static_cast<Type*>(type)->byref ? 1 : 0; }
void* type_get_class(void*) { return nullptr; }
int class_is_enum(void*) { return 0; }
void* class_enum_basetype(void*) { return nullptr; }

mono_implmap::MetadataApi api() {
    mono_implmap::MetadataApi a;
    a.assembly_get_image = &assembly_get_image;
    a.image_get_table_info = &image_get_table_info;
    a.table_info_get_rows = &table_info_get_rows;
    a.metadata_decode_row = &metadata_decode_row;
    a.metadata_string_heap = &metadata_string_heap;
    a.get_method = &get_method;
    a.method_signature = &method_signature;
    a.signature_get_params = &signature_get_params;
    a.signature_get_return_type = &signature_get_return_type;
    a.signature_is_instance = &signature_is_instance;
    a.type_get_type = &type_get_type;
    a.type_is_byref = &type_is_byref;
    a.type_get_class = &type_get_class;
    a.class_is_enum = &class_is_enum;
    a.class_enum_basetype = &class_enum_basetype;
    return a;
}
}  // namespace mock

// The managed side of the fixture: a DllImport("fixture") for each export the thunks are bound to.
static void declare_fixture_imports(mock::World& world, mock::Image& image) {
    constexpr uint16_t kCdeclAnsi = 0x0200 | 0x0002;
    constexpr uint16_t kStdcallAnsi = 0x0300 | 0x0002;
    world.import(image, 1, "fixture", "add", kCdeclAnsi, {pin::kMonoI4, pin::kMonoI4}, pin::kMonoI4);
    world.import(image, 2, "fixture", "sum3", kStdcallAnsi, {pin::kMonoI4, pin::kMonoI4, pin::kMonoI4}, pin::kMonoI4);
    world.import(image, 3, "fixture", "cstr_len", kCdeclAnsi, {pin::kMonoString}, pin::kMonoI4);
    world.import(image, 4, "FIXTURE.DLL", "make_u64", kCdeclAnsi, {pin::kMonoU4, pin::kMonoU4}, pin::kMonoU8);
    world.import(image, 5, "fixture", "trigger_fault", kCdeclAnsi, {}, pin::kMonoVoid);
}

// A session over the fixture with a pool wired through mono_pinvoke_probe.h, the way the bridge builds one.
struct Rig {
    Log log;    // the pool's notes
    Log guest;  // guest output and the session's own notes
    mono_implmap::SignatureCatalog catalog;
    std::unique_ptr<x86::LibrarySession> session;
    std::unique_ptr<pin::ThunkPool> pool;
    uint32_t base = 0;

    explicit Rig(const std::string& dir, mock::World& world, mock::Assembly* assembly) {
        x86::LibraryOptions options;
        options.exe_name = "managed-host";
        options.dll_source = [dir](const std::string& name) { return slurp(dir + "/" + name); };
        options.tee = [this](const std::string& text) { guest.add(text); };
        options.scratch_size = 4096;  // small, so a call that never resets the arena runs out quickly
        session = std::make_unique<x86::LibrarySession>(options);
        pool = std::make_unique<pin::ThunkPool>(probe::make_library_backend(*session, [this](const std::string& text) { log.add(text); }));
        (void)world;
        catalog.collect_assembly(mock::api(), assembly);
        base = session->load_dll("fixture.dll");
    }
    ~Rig() {
        pool->deactivate();  // thunks stop before the session does
        session->shutdown();
    }
    Thunk bind(const char* symbol, size_t* slot = nullptr) {
        const auto* entry = catalog.find("fixture", symbol);
        const uint32_t proc = session->get_proc_address(base, symbol);
        if (!entry || !entry->ok || !proc) return nullptr;
        return pool->bind("fixture.dll", symbol, proc, entry->sig, slot);
    }
};

static uint64_t call(Thunk fn, uint64_t a = 0, uint64_t b = 0, uint64_t c = 0) { return fn(a, b, c, 0, 0, 0, 0, 0); }
static uint64_t ptr(const char* text) { return uint64_t(reinterpret_cast<uintptr_t>(text)); }

static void test_catalog(mock::World& world, mock::Assembly* assembly) {
    mono_implmap::SignatureCatalog catalog;
    CHECK(catalog.collect_assembly(mock::api(), assembly) == 5);
    const auto* add = catalog.find("fixture", "add");
    CHECK(add && add->ok && add->sig.conv == pin::CallConv::Cdecl && add->sig.argc == 2 && add->sig.ret == pin::RetKind::I32);
    const auto* sum3 = catalog.find("Fixture.dll", "sum3");
    CHECK(sum3 && sum3->ok && sum3->sig.conv == pin::CallConv::Stdcall && sum3->sig.argc == 3);
    const auto* len = catalog.find("fixture.dll", "cstr_len");
    CHECK(len && len->ok && len->sig.args[0] == pin::ArgKind::AnsiStr);
    const auto* wide = catalog.find("fixture", "make_u64");
    CHECK(wide && wide->ok && wide->sig.ret == pin::RetKind::I64);
    CHECK(catalog.find("fixture", "missing") == nullptr);
    (void)world;
}

static void test_thunks(const std::string& dir, mock::World& world, mock::Assembly* assembly) {
    Rig rig(dir, world, assembly);
    CHECK(rig.session->ready() && !rig.session->broken());
    CHECK(rig.base != 0);
    CHECK(rig.pool->activate());
    CHECK(rig.pool->activate());  // already the active pool

    // A second pool cannot take over while this one is active.
    {
        pin::ThunkPool other{pin::ThunkPool::Backend{}};
        CHECK(!other.activate());
    }

    size_t add_slot = 99;
    Thunk add = rig.bind("add", &add_slot);
    Thunk sum3 = rig.bind("sum3");
    Thunk len = rig.bind("cstr_len");
    Thunk wide = rig.bind("make_u64");
    Thunk fault = rig.bind("trigger_fault");
    CHECK(add && sum3 && len && wide && fault);
    CHECK(add_slot == 0);
    size_t again = 99;
    CHECK(rig.bind("add", &again) == add && again == add_slot);  // the same binding returns the same thunk
    if (!(add && sum3 && len && wide && fault)) return;

    // cdecl and stdcall, including values above 2^31 and a negative sum.
    CHECK(uint32_t(call(add, 2, 3)) == 5);
    CHECK(uint32_t(call(add, uint32_t(-4), 1)) == uint32_t(-3));
    CHECK(uint32_t(call(add, 0x7FFFFFFFu, 1)) == 0x80000000u);
    CHECK(uint32_t(call(sum3, 10, 20, 30)) == 60);
    CHECK(uint32_t(call(sum3, 1, uint32_t(-2), 3)) == 2);  // the stack is restored: a second call still lines up
    CHECK(uint32_t(call(sum3, 100, 200, 300)) == 600);

    // A 64-bit return arrives whole in EDX:EAX.
    CHECK(call(wide, 0x89ABCDEFu, 0x01234567u) == 0x0123456789ABCDEFull);
    CHECK(call(wide, 0, 0) == 0);
    CHECK(call(wide, 0xFFFFFFFFu, 0xFFFFFFFFu) == 0xFFFFFFFFFFFFFFFFull);

    // ANSI strings are copied into the guest, NULL passes through as 0.
    CHECK(uint32_t(call(len, ptr("hello"))) == 5);
    CHECK(uint32_t(call(len, ptr(""))) == 0);
    CHECK(uint32_t(call(len, 0)) == 0xFFFFFFFFu);
    CHECK(uint32_t(call(len, ptr("hello"))) == 5);

    // The arena goes back to where it started after every string call: 200 calls of 64 bytes dwarf the 4 KiB arena.
    const uint32_t start = rig.session->scratch_alloc(8);
    rig.session->scratch_reset();
    CHECK(start != 0);
    const std::string sixty_four(64, 'a');
    bool all_ok = true;
    for (int i = 0; i < 200; ++i) all_ok = all_ok && uint32_t(call(len, ptr(sixty_four.c_str()))) == 64;
    CHECK(all_ok);
    CHECK(rig.session->scratch_alloc(8) == start);
    rig.session->scratch_reset();

    // A string that cannot be copied is refused without breaking anything.
    const std::string huge(5000, 'x');
    CHECK(call(len, ptr(huge.c_str())) == 0);
    CHECK(!rig.session->broken());
    CHECK(rig.log.has("could not be copied"));
    CHECK(uint32_t(call(len, ptr("abc"))) == 3);
    CHECK(rig.session->scratch_alloc(8) == start);
    rig.session->scratch_reset();

    // A guest fault stays inside the thunk: nothing escapes, the call returns 0 and everything latches.
    uint64_t result = 123;
    bool threw = false;
    try { result = call(fault); } catch (...) { threw = true; }
    CHECK(!threw && result == 0);
    CHECK(rig.session->broken());
    CHECK(rig.log.has("fault"));
    const auto begin = std::chrono::steady_clock::now();
    CHECK(call(add, 2, 3) == 0);
    CHECK(call(wide, 1, 2) == 0);
    CHECK(call(len, ptr("hello")) == 0);
    const auto took = std::chrono::steady_clock::now() - begin;
    CHECK(took < std::chrono::milliseconds(500));  // refused outright, no guest entry, no instruction budget burned
    CHECK(rig.session->get_proc_address(rig.base, "sum3") == 0);  // the broken session answers no lookups
    CHECK(rig.pool->bind("fixture.dll", "late", 0x1000, pin::Signature{}) == nullptr);
    CHECK(rig.log.longest() <= probe::kMaxNoteChars + 3);  // pool notes carry bounded fault text
    CHECK(rig.guest.has("x86 library:"));                  // the session says why it latched
}

static void test_shutdown_order(const std::string& dir, mock::World& world, mock::Assembly* assembly) {
    Rig rig(dir, world, assembly);
    CHECK(rig.base != 0 && rig.pool->activate());
    Thunk add = rig.bind("add");
    CHECK(add != nullptr);
    if (!add) return;
    CHECK(uint32_t(call(add, 20, 22)) == 42);
    rig.pool->deactivate();
    CHECK(call(add, 20, 22) == 0);  // no active pool: refused before the session is touched
    rig.session->shutdown();
    rig.session->shutdown();        // idempotent
    CHECK(call(add, 20, 22) == 0);
    CHECK(!rig.session->broken());  // an orderly shutdown is not a fault
}

static void test_unbound_and_stale(const std::string& dir, mock::World& world, mock::Assembly* assembly) {
    Thunk stale = nullptr;
    {
        Rig rig(dir, world, assembly);
        CHECK(rig.pool->activate());
        stale = rig.bind("add");
        CHECK(stale != nullptr && uint32_t(call(stale, 1, 1)) == 2);
    }
    // The pool is gone: its thunk is refused, never routed to a later pool.
    CHECK(stale != nullptr && call(stale, 1, 1) == 0);
    Rig next(dir, world, assembly);
    CHECK(next.pool->activate());
    Thunk fresh = next.bind("add");
    CHECK(fresh != nullptr && fresh != stale);
    CHECK(fresh != nullptr && uint32_t(call(fresh, 5, 6)) == 11);
    CHECK(stale != nullptr && call(stale, 1, 1) == 0);
    // Nothing is declared for an export the catalog does not know.
    CHECK(next.bind("no_such_export") == nullptr);
}

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: mono-pinvoke-bridge <fixture dir>\n"); return 2; }
    const std::string dir = argv[1];
    const auto real = slurp(dir + "/fixture.dll");
    if (real.empty()) { std::printf("FAIL cannot read fixture.dll in %s\n", dir.c_str()); return 2; }

    mock::World world;
    mock::Image& image = (world.images.emplace_back(), world.images.back());
    declare_fixture_imports(world, image);
    world.assemblies.push_back(mock::Assembly{&image});
    mock::Assembly* assembly = &world.assemblies.back();

    test_header(real);
    test_native_check(real);
    test_bridgeable_keys();
    test_catalog(world, assembly);
    test_thunks(dir, world, assembly);
    test_shutdown_order(dir, world, assembly);
    test_unbound_and_stale(dir, world, assembly);

    if (g_failed) { std::printf("MONO-PINVOKE-BRIDGE FAIL: %d check(s) failed\n", g_failed); return 1; }
    std::printf("MONO-PINVOKE-BRIDGE PASS: PE32 i386 header check, catalog to thunk binding, cdecl and stdcall calls, "
                "64-bit EDX:EAX return, ANSI copy with scratch reset, fault containment and latch, shutdown order, stale thunks refused\n");
    return 0;
}
