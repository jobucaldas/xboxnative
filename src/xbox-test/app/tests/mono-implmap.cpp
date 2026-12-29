// SPDX-License-Identifier: GPL-3.0-or-later
#include "../host/mono_implmap.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

using namespace mono_implmap;
namespace pin = mono_pinvoke_x86;

namespace {

int checks = 0;
int failures = 0;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        ++checks;                                                                      \
        if (!(cond)) {                                                                 \
            ++failures;                                                                \
            std::fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                              \
    } while (0)

constexpr uint16_t kWinapi = 0x0100;
constexpr uint16_t kCdecl = 0x0200;
constexpr uint16_t kStdcall = 0x0300;
constexpr uint16_t kThiscall = 0x0400;
constexpr uint16_t kAnsi = 0x0002;
constexpr uint16_t kUnicode = 0x0004;
constexpr uint16_t kAuto = 0x0006;

constexpr int kTableImplMap = 0x1C;
constexpr int kTableModuleRef = 0x1A;
constexpr int kValueType = 0x11;
constexpr int kR4 = 0x0C;

// Mock Mono object model. Pointers handed to the code under test point into these.
struct MockType;

struct MockClass {
    bool is_enum = false;
    MockType* base = nullptr;
};

struct MockType {
    int raw = 0;
    bool byref = false;
    MockClass* klass = nullptr;
};

struct MockSig {
    bool instance = false;
    std::vector<MockType*> params;
    MockType* ret = nullptr;
};

struct MockMethod {
    MockSig* sig = nullptr;
};

struct MockTable {
    int id = 0;
    std::vector<std::vector<uint32_t>> rows;
};

struct MockImage {
    MockTable implmap{0x1C, {}};
    MockTable modref{0x1A, {}};
    bool has_implmap = true;
    bool has_modref = true;
    std::vector<std::string> strings{std::string()};
    std::map<uint32_t, MockMethod> methods;  // keyed by MethodDef token
};

struct MockAssembly {
    MockImage* image = nullptr;
};

// Owns every mock object. deque keeps element addresses stable across push_back.
struct World {
    std::deque<MockType> types;
    std::deque<MockClass> classes;
    std::deque<MockSig> sigs;
    std::deque<MockImage> images;
    std::deque<MockAssembly> assemblies;

    MockType* type(int raw, bool byref = false) {
        types.push_back(MockType{raw, byref, nullptr});
        return &types.back();
    }
    MockType* enum_type(int base_raw, bool byref = false) {
        MockType* base = type(base_raw);
        classes.push_back(MockClass{true, base});
        types.push_back(MockType{kValueType, byref, &classes.back()});
        return &types.back();
    }
    MockSig* sig(bool instance, std::vector<MockType*> params, MockType* ret) {
        sigs.push_back(MockSig{instance, std::move(params), ret});
        return &sigs.back();
    }
    MockImage* image() {
        images.push_back(MockImage{});
        return &images.back();
    }
    MockAssembly* assembly(MockImage* img) {
        assemblies.push_back(MockAssembly{img});
        return &assemblies.back();
    }
};

// Counters and the loaded-assembly list read by the mock entry points.
int g_param_calls = 0;
uint32_t g_last_token = 0;
void* g_last_klass = nullptr;
std::vector<void*> g_loaded;

void* m_assembly_get_image(void* assembly) { return static_cast<MockAssembly*>(assembly)->image; }

const void* m_image_get_table_info(void* image, int table_id) {
    auto* img = static_cast<MockImage*>(image);
    if (table_id == kTableImplMap) return img->has_implmap ? &img->implmap : nullptr;
    if (table_id == kTableModuleRef) return img->has_modref ? &img->modref : nullptr;
    return nullptr;
}

int m_table_info_get_rows(const void* table_info) {
    return static_cast<int>(static_cast<const MockTable*>(table_info)->rows.size());
}

void m_metadata_decode_row(const void* table_info, int idx, uint32_t* res, int res_size) {
    const auto& row = static_cast<const MockTable*>(table_info)->rows.at(static_cast<size_t>(idx));
    for (size_t k = 0; k < static_cast<size_t>(res_size); ++k) {
        res[k] = k < row.size() ? row[k] : 0u;
    }
}

const char* m_metadata_string_heap(void* image, uint32_t index) {
    const auto* img = static_cast<MockImage*>(image);
    return index < img->strings.size() ? img->strings[index].c_str() : nullptr;
}

void* m_get_method(void* image, uint32_t token, void* klass) {
    g_last_token = token;
    g_last_klass = klass;
    auto* img = static_cast<MockImage*>(image);
    const auto it = img->methods.find(token);
    return it == img->methods.end() ? nullptr : &it->second;
}

void* m_method_signature(void* method) { return static_cast<MockMethod*>(method)->sig; }

// The iterator holds the index of the next parameter plus one, so nullptr starts the walk.
void* m_signature_get_params(void* sig, void** iter) {
    ++g_param_calls;
    const auto* s = static_cast<MockSig*>(sig);
    const size_t index = static_cast<size_t>(reinterpret_cast<uintptr_t>(*iter));
    if (index >= s->params.size()) return nullptr;
    *iter = reinterpret_cast<void*>(static_cast<uintptr_t>(index + 1));
    return s->params[index];
}

void* m_signature_get_return_type(void* sig) { return static_cast<MockSig*>(sig)->ret; }
int m_signature_is_instance(void* sig) { return static_cast<MockSig*>(sig)->instance ? 1 : 0; }
int m_type_get_type(void* type) { return static_cast<MockType*>(type)->raw; }
int m_type_is_byref(void* type) { return static_cast<MockType*>(type)->byref ? 1 : 0; }
void* m_type_get_class(void* type) { return static_cast<MockType*>(type)->klass; }
int m_class_is_enum(void* klass) { return static_cast<MockClass*>(klass)->is_enum ? 1 : 0; }
void* m_class_enum_basetype(void* klass) { return static_cast<MockClass*>(klass)->base; }

void m_assembly_foreach(void (*func)(void* assembly, void* user_data), void* user_data) {
    for (void* assembly : g_loaded) func(assembly, user_data);
}

MetadataApi make_api(bool with_foreach = true) {
    MetadataApi api;
    api.assembly_get_image = &m_assembly_get_image;
    api.image_get_table_info = &m_image_get_table_info;
    api.table_info_get_rows = &m_table_info_get_rows;
    api.metadata_decode_row = &m_metadata_decode_row;
    api.metadata_string_heap = &m_metadata_string_heap;
    api.get_method = &m_get_method;
    api.method_signature = &m_method_signature;
    api.signature_get_params = &m_signature_get_params;
    api.signature_get_return_type = &m_signature_get_return_type;
    api.signature_is_instance = &m_signature_is_instance;
    api.type_get_type = &m_type_get_type;
    api.type_is_byref = &m_type_is_byref;
    api.type_get_class = &m_type_get_class;
    api.class_is_enum = &m_class_is_enum;
    api.class_enum_basetype = &m_class_enum_basetype;
    api.assembly_foreach = with_foreach ? &m_assembly_foreach : nullptr;
    return api;
}

// Symbol map for bind_metadata_api. Each value is the address of a mock entry point.
std::map<std::string, void*> symbol_map() {
    return {
        {"mono_assembly_get_image", reinterpret_cast<void*>(&m_assembly_get_image)},
        {"mono_image_get_table_info", reinterpret_cast<void*>(&m_image_get_table_info)},
        {"mono_table_info_get_rows", reinterpret_cast<void*>(&m_table_info_get_rows)},
        {"mono_metadata_decode_row", reinterpret_cast<void*>(&m_metadata_decode_row)},
        {"mono_metadata_string_heap", reinterpret_cast<void*>(&m_metadata_string_heap)},
        {"mono_get_method", reinterpret_cast<void*>(&m_get_method)},
        {"mono_method_signature", reinterpret_cast<void*>(&m_method_signature)},
        {"mono_signature_get_params", reinterpret_cast<void*>(&m_signature_get_params)},
        {"mono_signature_get_return_type", reinterpret_cast<void*>(&m_signature_get_return_type)},
        {"mono_signature_is_instance", reinterpret_cast<void*>(&m_signature_is_instance)},
        {"mono_type_get_type", reinterpret_cast<void*>(&m_type_get_type)},
        {"mono_type_is_byref", reinterpret_cast<void*>(&m_type_is_byref)},
        {"mono_type_get_class", reinterpret_cast<void*>(&m_type_get_class)},
        {"mono_class_is_enum", reinterpret_cast<void*>(&m_class_is_enum)},
        {"mono_class_enum_basetype", reinterpret_cast<void*>(&m_class_enum_basetype)},
        {"mono_assembly_foreach", reinterpret_cast<void*>(&m_assembly_foreach)},
    };
}

std::function<void*(const char*)> resolver(std::map<std::string, void*> table) {
    return [table](const char* name) -> void* {
        const auto it = table.find(name);
        return it == table.end() ? nullptr : it->second;
    };
}

uint32_t add_string(MockImage* img, const std::string& text) {
    img->strings.push_back(text);
    return static_cast<uint32_t>(img->strings.size() - 1);
}

// Adds a ModuleRef row and returns its 1-based scope value.
uint32_t add_modref(MockImage* img, uint32_t name_index) {
    img->modref.rows.push_back({name_index});
    return static_cast<uint32_t>(img->modref.rows.size());
}

void add_method(MockImage* img, uint32_t rid, MockSig* sig) {
    img->methods[0x06000000u | rid] = MockMethod{sig};
}

void add_impl(MockImage* img, uint16_t flags, uint32_t member, uint32_t import_index, uint32_t scope) {
    img->implmap.rows.push_back({flags, member, import_index, scope});
}

// MemberForwarded coded index: bit 0 set selects MethodDef, clear selects Field.
uint32_t member_method(uint32_t rid) { return (rid << 1) | 1u; }
uint32_t member_field(uint32_t rid) { return rid << 1; }

// Adds one MethodDef row imported as dll!import with the given flags and signature.
void add_import(MockImage* img, uint32_t rid, const std::string& dll, const std::string& import,
                uint16_t flags, MockSig* sig) {
    const uint32_t scope = add_modref(img, add_string(img, dll));
    const uint32_t import_index = add_string(img, import);
    add_method(img, rid, sig);
    add_impl(img, flags, member_method(rid), import_index, scope);
}

// Collects one import "Lib.dll!Sym" from a fresh image and returns its stored entry.
SignatureEntry classify_import(World& w, uint16_t flags, MockSig* sig) {
    MockImage* img = w.image();
    add_import(img, 1, "Lib.dll", "Sym", flags, sig);
    SignatureCatalog catalog;
    catalog.collect_image(make_api(), img);
    const SignatureEntry* entry = catalog.find("lib", "Sym");
    CHECK(entry != nullptr);
    return entry ? *entry : SignatureEntry{};
}

// Copy of the stored entry, or an empty entry when the key is absent (the CHECK reports that).
SignatureEntry lookup(const SignatureCatalog& c, std::string_view dll, std::string_view sym) {
    const SignatureEntry* entry = c.find(dll, sym);
    CHECK(entry != nullptr);
    return entry ? *entry : SignatureEntry{};
}

bool rejected_with(const SignatureEntry& e, const std::string& reason) {
    return !e.ok && !e.ambiguous && e.reason == reason;
}

bool cleared(const MetadataApi& api) {
    return !api.assembly_get_image && !api.table_info_get_rows && !api.get_method &&
           !api.class_enum_basetype && !api.assembly_foreach;
}

void test_bind() {
    MetadataApi api;
    CHECK(bind_metadata_api(resolver(symbol_map()), api));
    CHECK(api.assembly_foreach != nullptr);
    CHECK(metadata_api_complete(api));
    World w;
    MockImage* img = w.image();
    MockAssembly* assembly = w.assembly(img);
    CHECK(api.assembly_get_image(assembly) == img);

    auto without_foreach = symbol_map();
    without_foreach.erase("mono_assembly_foreach");
    MetadataApi optional_missing;
    CHECK(bind_metadata_api(resolver(without_foreach), optional_missing));
    CHECK(optional_missing.assembly_foreach == nullptr);
    CHECK(optional_missing.get_method != nullptr);

    const char* required[] = {
        "mono_assembly_get_image", "mono_image_get_table_info", "mono_table_info_get_rows",
        "mono_metadata_decode_row", "mono_metadata_string_heap", "mono_get_method",
        "mono_method_signature", "mono_signature_get_params", "mono_signature_get_return_type",
        "mono_signature_is_instance", "mono_type_get_type", "mono_type_is_byref",
        "mono_type_get_class", "mono_class_is_enum", "mono_class_enum_basetype",
    };
    for (const char* name : required) {
        auto partial = symbol_map();
        partial.erase(name);
        MetadataApi out = make_api();
        CHECK(!bind_metadata_api(resolver(partial), out));
        CHECK(cleared(out));
    }

    MetadataApi empty_fn = make_api();
    CHECK(!bind_metadata_api(nullptr, empty_fn));
    CHECK(cleared(empty_fn));
}

void test_normalize_module_key() {
    CHECK(normalize_module_key("kernel32") == "kernel32.dll");
    CHECK(normalize_module_key("KERNEL32") == "kernel32.dll");
    CHECK(normalize_module_key("C:\\Windows\\System32\\User32.dll") == "user32.dll");
    CHECK(normalize_module_key("/usr/lib/libFoo.DLL") == "libfoo.dll");
    CHECK(normalize_module_key("already.dll") == "already.dll");
    CHECK(normalize_module_key("X.DLL") == "x.dll");
    CHECK(normalize_module_key("dir\\sub/Name") == "name.dll");
    CHECK(normalize_module_key("").empty());
    CHECK(normalize_module_key("dir/").empty());
    CHECK(normalize_module_key("dir\\").empty());
}

void test_valid_signatures() {
    World w;
    {
        const SignatureEntry e = classify_import(
            w, kWinapi, w.sig(false, {w.type(pin::kMonoString)}, w.type(pin::kMonoI4)));
        CHECK(e.ok);
        CHECK(e.sig.conv == pin::CallConv::Stdcall);
        CHECK(e.sig.argc == 1 && e.sig.args[0] == pin::ArgKind::AnsiStr);
        CHECK(e.sig.ret == pin::RetKind::I32);
    }
    {
        const SignatureEntry e = classify_import(
            w, kCdecl | kAnsi, w.sig(false, {w.type(pin::kMonoI4), w.type(pin::kMonoU4)}, w.type(pin::kMonoVoid)));
        CHECK(e.ok);
        CHECK(e.sig.conv == pin::CallConv::Cdecl);
        CHECK(e.sig.argc == 2 && e.sig.args[0] == pin::ArgKind::I32 && e.sig.args[1] == pin::ArgKind::I32);
        CHECK(e.sig.ret == pin::RetKind::Void);
    }
    {
        const SignatureEntry e = classify_import(w, kStdcall | kAnsi, w.sig(false, {}, w.type(pin::kMonoI8)));
        CHECK(e.ok && e.sig.ret == pin::RetKind::I64);
    }
    {
        const SignatureEntry e = classify_import(w, kStdcall, w.sig(false, {}, w.type(pin::kMonoU8)));
        CHECK(e.ok && e.sig.ret == pin::RetKind::I64);
    }
    {
        const SignatureEntry e = classify_import(w, kStdcall, w.sig(false, {}, w.type(pin::kMonoBoolean)));
        CHECK(e.ok && e.sig.ret == pin::RetKind::I32);
    }
    {
        const SignatureEntry e = classify_import(w, kStdcall, w.sig(false, {}, w.type(pin::kMonoI1)));
        CHECK(e.ok && e.sig.ret == pin::RetKind::I8);
    }
    {
        const SignatureEntry e = classify_import(w, kStdcall, w.sig(false, {}, w.type(pin::kMonoChar)));
        CHECK(e.ok && e.sig.ret == pin::RetKind::U16);
    }
    {
        // Unicode charset is fine when no parameter is a string.
        const SignatureEntry e = classify_import(
            w, kStdcall | kUnicode, w.sig(false, {w.type(pin::kMonoPtr), w.type(pin::kMonoI)}, w.type(pin::kMonoU4)));
        CHECK(e.ok);
        CHECK(e.sig.args[0] == pin::ArgKind::Ptr32Opaque && e.sig.args[1] == pin::ArgKind::Ptr32Opaque);
    }
    {
        // Enum parameter and enum return unwrap to their underlying types.
        const SignatureEntry e = classify_import(
            w, kStdcall, w.sig(false, {w.enum_type(pin::kMonoI4)}, w.enum_type(pin::kMonoU2)));
        CHECK(e.ok);
        CHECK(e.sig.args[0] == pin::ArgKind::I32);
        CHECK(e.sig.ret == pin::RetKind::U16);
    }
    {
        const SignatureEntry e = classify_import(w, kStdcall, w.sig(false, {}, w.enum_type(pin::kMonoI8)));
        CHECK(e.ok && e.sig.ret == pin::RetKind::I64);
    }
    {
        // A method with exactly kMaxParams parameters is accepted.
        std::vector<MockType*> eight;
        for (size_t i = 0; i < pin::kMaxParams; ++i) eight.push_back(w.type(pin::kMonoI4));
        const SignatureEntry e = classify_import(w, kStdcall, w.sig(false, eight, w.type(pin::kMonoVoid)));
        CHECK(e.ok);
        CHECK(e.sig.argc == pin::kMaxParams);
    }
    {
        // The collector stores the MethodDef token and passes a nullptr klass.
        World local;
        MockImage* img = local.image();
        add_import(img, 5, "Lib.dll", "Sym", kStdcall, local.sig(false, {}, local.type(pin::kMonoVoid)));
        g_last_token = 0;
        g_last_klass = &g_last_token;
        SignatureCatalog catalog;
        catalog.collect_image(make_api(), img);
        CHECK(g_last_token == 0x06000005u);
        CHECK(g_last_klass == nullptr);
    }
}

void test_rejected_signatures() {
    World w;
    {
        MockSig* s = w.sig(true, {}, w.type(pin::kMonoVoid));
        CHECK(rejected_with(classify_import(w, kStdcall, s), "instance method unsupported"));
    }
    {
        const SignatureEntry e = classify_import(
            w, kStdcall | kUnicode, w.sig(false, {w.type(pin::kMonoString)}, w.type(pin::kMonoI4)));
        CHECK(rejected_with(e, "string parameter requires ANSI or NotSpec charset"));
    }
    {
        const SignatureEntry e = classify_import(
            w, kStdcall | kAuto, w.sig(false, {w.type(pin::kMonoString)}, w.type(pin::kMonoI4)));
        CHECK(rejected_with(e, "string parameter requires ANSI or NotSpec charset"));
    }
    {
        const SignatureEntry e = classify_import(w, kStdcall, w.sig(false, {w.type(pin::kMonoI4, true)}, w.type(pin::kMonoI4)));
        CHECK(rejected_with(e, "by-ref parameter unsupported"));
    }
    {
        const SignatureEntry e = classify_import(w, kStdcall, w.sig(false, {}, w.type(pin::kMonoI4, true)));
        CHECK(rejected_with(e, "by-ref return unsupported"));
    }
    {
        // An enum that is passed by reference stays rejected: the outer by-ref bit is kept.
        const SignatureEntry e = classify_import(w, kStdcall, w.sig(false, {w.enum_type(pin::kMonoI4, true)}, w.type(pin::kMonoVoid)));
        CHECK(rejected_with(e, "by-ref parameter unsupported"));
    }
    {
        const SignatureEntry e = classify_import(w, kStdcall, w.sig(false, {}, w.enum_type(pin::kMonoI4, true)));
        CHECK(rejected_with(e, "by-ref return unsupported"));
    }
    {
        const SignatureEntry e = classify_import(w, kStdcall, w.sig(false, {}, w.type(kR4)));
        CHECK(rejected_with(e, "unsupported return type 12"));
    }
    {
        const SignatureEntry e = classify_import(w, kStdcall, w.sig(false, {}, w.type(kValueType)));
        CHECK(rejected_with(e, "unsupported return type 17"));
    }
    {
        const SignatureEntry e = classify_import(w, kStdcall, w.sig(false, {}, w.type(pin::kMonoPtr)));
        CHECK(rejected_with(e, "unsupported return type 15"));
    }
    {
        const SignatureEntry e = classify_import(w, kStdcall | kAnsi, w.sig(false, {}, w.type(pin::kMonoString)));
        CHECK(rejected_with(e, "string return unsupported"));
    }
    {
        const SignatureEntry e = classify_import(w, kStdcall, w.sig(false, {w.type(kR4)}, w.type(pin::kMonoVoid)));
        CHECK(rejected_with(e, "unsupported parameter type 12"));
    }
    {
        const SignatureEntry e = classify_import(w, kStdcall, w.sig(false, {w.type(kValueType)}, w.type(pin::kMonoVoid)));
        CHECK(rejected_with(e, "unsupported parameter type 17"));
    }
    {
        const SignatureEntry e = classify_import(w, kThiscall, w.sig(false, {}, w.type(pin::kMonoVoid)));
        CHECK(!e.ok && !e.reason.empty());
    }
    {
        // Out-of-range MonoTypeEnum values are refused whether they fit in a byte or not.
        const SignatureEntry high = classify_import(w, kStdcall, w.sig(false, {w.type(0x20)}, w.type(pin::kMonoVoid)));
        CHECK(!high.ok && !high.reason.empty());
        const SignatureEntry wide = classify_import(w, kStdcall, w.sig(false, {w.type(256)}, w.type(pin::kMonoVoid)));
        CHECK(!wide.ok && !wide.reason.empty());
        const SignatureEntry negative = classify_import(w, kStdcall, w.sig(false, {w.type(-1)}, w.type(pin::kMonoVoid)));
        CHECK(!negative.ok && !negative.reason.empty());
        const SignatureEntry bad_ret = classify_import(w, kStdcall, w.sig(false, {}, w.type(300)));
        CHECK(!bad_ret.ok && !bad_ret.reason.empty());
    }
    {
        // Twelve parameters: the walk reads kMaxParams + 1 entries and then stops.
        std::vector<MockType*> twelve;
        for (int i = 0; i < 12; ++i) twelve.push_back(w.type(pin::kMonoI4));
        g_param_calls = 0;
        const SignatureEntry e = classify_import(w, kStdcall, w.sig(false, twelve, w.type(pin::kMonoVoid)));
        CHECK(rejected_with(e, "more than 8 parameters unsupported"));
        CHECK(g_param_calls == 9);
    }
    {
        // A missing return type is rejected before classification.
        const SignatureEntry e = classify_import(w, kStdcall, w.sig(false, {}, nullptr));
        CHECK(rejected_with(e, "missing return type"));
    }
}

void test_malformed_rows() {
    World w;
    MockSig* void_sig = w.sig(false, {}, w.type(pin::kMonoVoid));
    {
        // Field row: MemberForwarded bit 0 clear.
        MockImage* img = w.image();
        add_method(img, 1, void_sig);
        const uint32_t scope = add_modref(img, add_string(img, "Lib.dll"));
        add_impl(img, kStdcall, member_field(1), add_string(img, "Sym"), scope);
        SignatureCatalog c;
        CHECK(c.collect_image(make_api(), img) == 0);
        CHECK(c.size() == 0);
    }
    {
        // Row id 0.
        MockImage* img = w.image();
        add_method(img, 0, void_sig);
        const uint32_t scope = add_modref(img, add_string(img, "Lib.dll"));
        add_impl(img, kStdcall, 1u, add_string(img, "Sym"), scope);
        SignatureCatalog c;
        CHECK(c.collect_image(make_api(), img) == 0);
        CHECK(c.size() == 0);
    }
    {
        // Scope 0 means no ModuleRef.
        MockImage* img = w.image();
        add_import(img, 1, "Lib.dll", "Sym", kStdcall, void_sig);
        img->implmap.rows.back()[3] = 0u;
        SignatureCatalog c;
        CHECK(c.collect_image(make_api(), img) == 0);
        CHECK(c.size() == 0);
    }
    {
        // Scope beyond the ModuleRef table.
        MockImage* img = w.image();
        add_import(img, 1, "Lib.dll", "Sym", kStdcall, void_sig);
        img->implmap.rows.back()[3] = 2u;
        SignatureCatalog c;
        CHECK(c.collect_image(make_api(), img) == 0);
        CHECK(c.size() == 0);
    }
    {
        // Module name index outside the string heap yields a null pointer.
        MockImage* img = w.image();
        add_method(img, 1, void_sig);
        const uint32_t scope = add_modref(img, 9999u);
        add_impl(img, kStdcall, member_method(1), add_string(img, "Sym"), scope);
        SignatureCatalog c;
        CHECK(c.collect_image(make_api(), img) == 0);
        CHECK(c.size() == 0);
    }
    {
        // Empty module name.
        MockImage* img = w.image();
        add_method(img, 1, void_sig);
        const uint32_t scope = add_modref(img, add_string(img, ""));
        add_impl(img, kStdcall, member_method(1), add_string(img, "Sym"), scope);
        SignatureCatalog c;
        CHECK(c.collect_image(make_api(), img) == 0);
        CHECK(c.size() == 0);
    }
    {
        // Module name with no basename normalizes to an empty key.
        MockImage* img = w.image();
        add_method(img, 1, void_sig);
        const uint32_t scope = add_modref(img, add_string(img, "dir/"));
        add_impl(img, kStdcall, member_method(1), add_string(img, "Sym"), scope);
        SignatureCatalog c;
        CHECK(c.collect_image(make_api(), img) == 0);
        CHECK(c.size() == 0);
    }
    {
        // Empty import name.
        MockImage* img = w.image();
        add_method(img, 1, void_sig);
        const uint32_t scope = add_modref(img, add_string(img, "Lib.dll"));
        add_impl(img, kStdcall, member_method(1), add_string(img, ""), scope);
        SignatureCatalog c;
        CHECK(c.collect_image(make_api(), img) == 0);
        CHECK(c.size() == 0);
    }
    {
        // No MethodDef row: recorded with a reason so find() can explain the refusal.
        MockImage* img = w.image();
        const uint32_t scope = add_modref(img, add_string(img, "Lib.dll"));
        add_impl(img, kStdcall, member_method(7), add_string(img, "Sym"), scope);
        SignatureCatalog c;
        CHECK(c.collect_image(make_api(), img) == 1);
        const SignatureEntry* e = c.find("lib", "Sym");
        CHECK(e != nullptr && rejected_with(*e, "missing MethodDef"));
    }
    {
        // MethodDef without a signature.
        MockImage* img = w.image();
        add_method(img, 1, nullptr);
        const uint32_t scope = add_modref(img, add_string(img, "Lib.dll"));
        add_impl(img, kStdcall, member_method(1), add_string(img, "Sym"), scope);
        SignatureCatalog c;
        CHECK(c.collect_image(make_api(), img) == 1);
        const SignatureEntry* e = c.find("lib", "Sym");
        CHECK(e != nullptr && rejected_with(*e, "missing method signature"));
    }
}

void test_empty_images() {
    World w;
    SignatureCatalog c;
    MockImage* img = w.image();
    CHECK(c.collect_image(make_api(), nullptr) == 0);
    img->has_implmap = false;
    CHECK(c.collect_image(make_api(), img) == 0);
    img->has_implmap = true;
    CHECK(c.collect_image(make_api(), img) == 0);  // ImplMap present but empty

    add_import(img, 1, "Lib.dll", "Sym", kStdcall, w.sig(false, {}, w.type(pin::kMonoVoid)));
    img->has_modref = false;
    CHECK(c.collect_image(make_api(), img) == 0);
    img->has_modref = true;

    MetadataApi incomplete = make_api();
    incomplete.get_method = nullptr;
    CHECK(c.collect_image(incomplete, img) == 0);
    CHECK(c.size() == 0);
}

void test_duplicates_and_conflicts() {
    World w;
    {
        // Identical signatures in two images: the first adds the key and the second adds nothing.
        MockImage* a = w.image();
        MockImage* b = w.image();
        add_import(a, 1, "Lib.dll", "Sym", kWinapi, w.sig(false, {w.type(pin::kMonoI4)}, w.type(pin::kMonoI4)));
        add_import(b, 1, "lib", "Sym", kWinapi, w.sig(false, {w.type(pin::kMonoI4)}, w.type(pin::kMonoI4)));
        SignatureCatalog c;
        CHECK(c.collect_image(make_api(), a) == 1);
        CHECK(c.collect_image(make_api(), b) == 0);
        const SignatureEntry* e = c.find("LIB.DLL", "Sym");
        CHECK(e != nullptr && e->ok && !e->ambiguous);
        CHECK(c.size() == 1);
    }
    {
        // Identical rows in one image count once.
        MockImage* img = w.image();
        add_import(img, 1, "Lib.dll", "Sym", kStdcall, w.sig(false, {}, w.type(pin::kMonoVoid)));
        add_import(img, 2, "Lib.dll", "Sym", kStdcall, w.sig(false, {}, w.type(pin::kMonoVoid)));
        SignatureCatalog c;
        CHECK(c.collect_image(make_api(), img) == 1);
        CHECK(c.size() == 1);
    }

    // Two rows for one import, each with its own signature.
    auto merge_pair = [&w](MockSig* first, uint16_t first_flags, MockSig* second, uint16_t second_flags) {
        MockImage* img = w.image();
        add_import(img, 1, "Lib.dll", "Sym", first_flags, first);
        add_import(img, 2, "Lib.dll", "Sym", second_flags, second);
        SignatureCatalog c;
        CHECK(c.collect_image(make_api(), img) == 1);
        const SignatureEntry* e = c.find("lib.dll", "Sym");
        CHECK(e != nullptr);
        return e ? *e : SignatureEntry{};
    };
    const auto ambiguous = [](const SignatureEntry& e) {
        return e.ambiguous && !e.ok && e.reason == "conflicting P/Invoke overloads";
    };

    CHECK(ambiguous(merge_pair(w.sig(false, {}, w.type(pin::kMonoVoid)), kStdcall,
                               w.sig(false, {}, w.type(pin::kMonoVoid)), kCdecl)));
    CHECK(ambiguous(merge_pair(w.sig(false, {w.type(pin::kMonoI4)}, w.type(pin::kMonoVoid)), kStdcall,
                               w.sig(false, {w.type(pin::kMonoI8)}, w.type(pin::kMonoVoid)), kStdcall)));
    CHECK(ambiguous(merge_pair(w.sig(false, {}, w.type(pin::kMonoI4)), kStdcall,
                               w.sig(false, {}, w.type(pin::kMonoVoid)), kStdcall)));
    CHECK(ambiguous(merge_pair(w.sig(false, {w.type(pin::kMonoI4)}, w.type(pin::kMonoVoid)), kStdcall,
                               w.sig(false, {w.type(pin::kMonoI4), w.type(pin::kMonoI4)}, w.type(pin::kMonoVoid)),
                               kStdcall)));
    CHECK(ambiguous(merge_pair(w.sig(false, {}, w.type(pin::kMonoVoid)), kStdcall,
                               w.sig(true, {}, w.type(pin::kMonoVoid)), kStdcall)));

    {
        // An ambiguous key stays ambiguous when a matching row arrives later.
        MockImage* img = w.image();
        add_import(img, 1, "Lib.dll", "Sym", kStdcall, w.sig(false, {}, w.type(pin::kMonoVoid)));
        add_import(img, 2, "Lib.dll", "Sym", kCdecl, w.sig(false, {}, w.type(pin::kMonoVoid)));
        add_import(img, 3, "Lib.dll", "Sym", kStdcall, w.sig(false, {}, w.type(pin::kMonoVoid)));
        SignatureCatalog c;
        CHECK(c.collect_image(make_api(), img) == 1);
        const SignatureEntry* e = c.find("lib", "Sym");
        CHECK(e != nullptr && ambiguous(*e));
    }
}

void test_lookup_case_rules() {
    World w;
    MockImage* img = w.image();
    add_import(img, 1, "Lib.dll", "Sym", kStdcall, w.sig(false, {}, w.type(pin::kMonoVoid)));
    add_import(img, 2, "Lib.dll", "sym", kStdcall, w.sig(false, {}, w.type(pin::kMonoI4)));
    SignatureCatalog c;
    CHECK(c.collect_image(make_api(), img) == 2);
    CHECK(c.size() == 2);
    const SignatureEntry* upper = c.find("LIB", "Sym");
    const SignatureEntry* lower = c.find("lib.dll", "sym");
    CHECK(upper != nullptr && upper->sig.ret == pin::RetKind::Void);
    CHECK(lower != nullptr && lower->sig.ret == pin::RetKind::I32);
    CHECK(c.find("lib", "SYM") == nullptr);
    CHECK(c.find("other", "Sym") == nullptr);
    CHECK(c.find("", "Sym") == nullptr);
    CHECK(c.find("/", "Sym") == nullptr);
}

void test_loaded_assemblies() {
    World w;
    MockImage* a = w.image();
    MockImage* b = w.image();
    MockImage* c = w.image();
    add_import(a, 1, "a.dll", "F", kWinapi, w.sig(false, {}, w.type(pin::kMonoI4)));
    add_import(a, 2, "shared.dll", "G", kWinapi, w.sig(false, {}, w.type(pin::kMonoI4)));
    add_import(b, 1, "b.dll", "H", kWinapi, w.sig(false, {}, w.type(pin::kMonoI4)));
    add_import(b, 2, "SHARED.DLL", "G", kWinapi, w.sig(false, {}, w.type(pin::kMonoI4)));
    add_import(c, 1, "c.dll", "I", kWinapi, w.sig(false, {}, w.type(pin::kMonoI4)));
    add_import(c, 2, "shared", "G", kCdecl, w.sig(false, {}, w.type(pin::kMonoI4)));

    g_loaded = {w.assembly(a), w.assembly(b), w.assembly(c)};
    {
        SignatureCatalog cat;
        // a adds F and G, b adds H, c adds I. The duplicate G is not counted, and the conflict is.
        CHECK(cat.collect_loaded_assemblies(make_api()) == 4);
        CHECK(cat.size() == 4);
        const SignatureEntry* shared = cat.find("shared.dll", "G");
        CHECK(shared != nullptr && shared->ambiguous && !shared->ok);
        CHECK(cat.find("a.dll", "F") != nullptr && cat.find("c.dll", "I") != nullptr);
    }
    {
        SignatureCatalog cat;
        CHECK(cat.collect_loaded_assemblies(make_api(false)) == 0);
        CHECK(cat.size() == 0);
    }
    {
        SignatureCatalog cat;
        CHECK(cat.collect_assembly(make_api(), nullptr) == 0);
        CHECK(cat.size() == 0);
    }
    g_loaded.clear();
    {
        SignatureCatalog cat;
        CHECK(cat.collect_loaded_assemblies(make_api()) == 0);
    }
}

void test_repeat_collection_is_noop() {
    World w;
    MockImage* img = w.image();
    add_import(img, 1, "Lib.dll", "Good", kStdcall, w.sig(false, {}, w.type(pin::kMonoVoid)));
    add_import(img, 2, "Lib.dll", "Bad", kStdcall, w.sig(true, {}, w.type(pin::kMonoVoid)));
    SignatureCatalog c;
    CHECK(c.collect_image(make_api(), img) == 2);
    const SignatureEntry good_before = lookup(c, "lib", "Good");
    const SignatureEntry bad_before = lookup(c, "lib", "Bad");
    CHECK(good_before.ok && !good_before.ambiguous);
    CHECK(rejected_with(bad_before, "instance method unsupported"));

    // The image gains a row after the first pass. A repeat pass must ignore it.
    add_import(img, 3, "Lib.dll", "Late", kStdcall, w.sig(false, {}, w.type(pin::kMonoVoid)));
    CHECK(c.collect_image(make_api(), img) == 0);
    CHECK(c.size() == 2);
    CHECK(c.find("lib", "Late") == nullptr);

    const SignatureEntry good_after = lookup(c, "lib", "Good");
    const SignatureEntry bad_after = lookup(c, "lib", "Bad");
    CHECK(good_after.ok && !good_after.ambiguous &&
          pin::detail::same_signature(good_after.sig, good_before.sig));
    CHECK(!bad_after.ok && !bad_after.ambiguous && bad_after.reason == bad_before.reason);
    CHECK(bad_after.reason == "instance method unsupported");

    // The same image reached through the loaded-assembly walk is also a no-op.
    g_loaded = {w.assembly(img)};
    CHECK(c.collect_loaded_assemblies(make_api()) == 0);
    g_loaded.clear();
    CHECK(c.size() == 2);
}

void test_identical_refusals() {
    World w;
    MockImage* a = w.image();
    MockImage* b = w.image();
    add_import(a, 1, "Lib.dll", "Sym", kStdcall, w.sig(true, {}, w.type(pin::kMonoVoid)));
    add_import(a, 2, "Lib.dll", "Sym", kStdcall, w.sig(true, {}, w.type(pin::kMonoVoid)));
    add_import(b, 1, "lib", "Sym", kStdcall, w.sig(true, {}, w.type(pin::kMonoVoid)));
    SignatureCatalog c;
    CHECK(c.collect_image(make_api(), a) == 1);
    CHECK(c.collect_image(make_api(), b) == 0);
    const SignatureEntry same = lookup(c, "LIB.DLL", "Sym");
    CHECK(rejected_with(same, "instance method unsupported"));
    CHECK(c.size() == 1);

    // Two refusals with different reasons still conflict.
    MockImage* m = w.image();
    add_import(m, 1, "Lib.dll", "Mixed", kStdcall, w.sig(true, {}, w.type(pin::kMonoVoid)));
    add_import(m, 2, "Lib.dll", "Mixed", kStdcall | kUnicode,
               w.sig(false, {w.type(pin::kMonoString)}, w.type(pin::kMonoVoid)));
    CHECK(c.collect_image(make_api(), m) == 1);
    const SignatureEntry mixed = lookup(c, "lib", "Mixed");
    CHECK(mixed.ambiguous && !mixed.ok && mixed.reason == "conflicting P/Invoke overloads");
}

void test_oversized_member_rid() {
    World w;
    MockImage* img = w.image();
    const uint32_t valid_scope = add_modref(img, add_string(img, "Lib.dll"));
    // Row id 0x01000000 would carry into the table bits of the MethodDef token. The method is
    // registered at that carried token (0x07000000), so only the row id guard keeps it out.
    add_method(img, 0x01000000u, w.sig(false, {}, w.type(pin::kMonoVoid)));
    add_impl(img, kStdcall, (0x01000000u << 1) | 1u, add_string(img, "Big"), valid_scope);
    // Row id 0x00FFFFFF is the largest accepted id.
    add_method(img, 0x00FFFFFFu, w.sig(false, {}, w.type(pin::kMonoVoid)));
    add_impl(img, kStdcall, (0x00FFFFFFu << 1) | 1u, add_string(img, "Edge"), valid_scope);
    SignatureCatalog c;
    CHECK(c.collect_image(make_api(), img) == 1);
    CHECK(c.size() == 1);
    CHECK(c.find("lib.dll", "Big") == nullptr);
    CHECK(lookup(c, "lib", "Edge").ok);
}

}  // namespace

int main() {
    test_bind();
    test_normalize_module_key();
    test_valid_signatures();
    test_rejected_signatures();
    test_malformed_rows();
    test_empty_images();
    test_duplicates_and_conflicts();
    test_lookup_case_rules();
    test_loaded_assemblies();
    test_repeat_collection_is_noop();
    test_identical_refusals();
    test_oversized_member_rid();
    std::printf("mono-implmap: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
