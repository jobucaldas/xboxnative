// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "mono_pinvoke_x86.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>

// Collects P/Invoke declarations from the ImplMap table of Mono images. Each
// MethodDef imported through a ModuleRef is classified with
// mono_pinvoke_x86::classify_pinvoke and stored under its normalized module
// name and its exact import name. The Mono entry points are supplied through
// MetadataApi, so this header has no link-time dependency on Mono.

namespace mono_implmap {

// Mono 6.12 embedding entry points used to read ImplMap metadata.
struct MetadataApi {
    void* (*assembly_get_image)(void* assembly) = nullptr;
    const void* (*image_get_table_info)(void* image, int table_id) = nullptr;
    int (*table_info_get_rows)(const void* table_info) = nullptr;
    void (*metadata_decode_row)(const void* table_info, int idx, uint32_t* res, int res_size) = nullptr;
    const char* (*metadata_string_heap)(void* image, uint32_t index) = nullptr;
    // mono_get_method(MonoImage*, guint32 token, MonoClass*). Pass nullptr for klass with MethodDef tokens.
    void* (*get_method)(void* image, uint32_t token, void* klass) = nullptr;
    void* (*method_signature)(void* method) = nullptr;
    void* (*signature_get_params)(void* sig, void** iter) = nullptr;
    void* (*signature_get_return_type)(void* sig) = nullptr;
    int (*signature_is_instance)(void* sig) = nullptr;
    int (*type_get_type)(void* type) = nullptr;
    int (*type_is_byref)(void* type) = nullptr;
    void* (*type_get_class)(void* type) = nullptr;
    int (*class_is_enum)(void* klass) = nullptr;
    void* (*class_enum_basetype)(void* klass) = nullptr;
    // Optional. Visits every loaded assembly.
    void (*assembly_foreach)(void (*func)(void* assembly, void* user_data), void* user_data) = nullptr;
};

inline bool metadata_api_complete(const MetadataApi& api) {
    return api.assembly_get_image && api.image_get_table_info && api.table_info_get_rows &&
           api.metadata_decode_row && api.metadata_string_heap && api.get_method &&
           api.method_signature && api.signature_get_params && api.signature_get_return_type &&
           api.signature_is_instance && api.type_get_type && api.type_is_byref &&
           api.type_get_class && api.class_is_enum && api.class_enum_basetype;
}

template <typename Fn>
inline void bind_symbol(const std::function<void*(const char*)>& symbol, const char* name, Fn& slot) {
    slot = reinterpret_cast<Fn>(symbol(name));
}

// Fills out with every entry point. Returns false, with out left cleared, when
// symbol is empty or any required entry point is missing. assembly_foreach is optional.
inline bool bind_metadata_api(const std::function<void*(const char*)>& symbol, MetadataApi& out) {
    out = MetadataApi{};
    if (!symbol) return false;
    MetadataApi api{};
    bind_symbol(symbol, "mono_assembly_get_image", api.assembly_get_image);
    bind_symbol(symbol, "mono_image_get_table_info", api.image_get_table_info);
    bind_symbol(symbol, "mono_table_info_get_rows", api.table_info_get_rows);
    bind_symbol(symbol, "mono_metadata_decode_row", api.metadata_decode_row);
    bind_symbol(symbol, "mono_metadata_string_heap", api.metadata_string_heap);
    bind_symbol(symbol, "mono_get_method", api.get_method);
    bind_symbol(symbol, "mono_method_signature", api.method_signature);
    bind_symbol(symbol, "mono_signature_get_params", api.signature_get_params);
    bind_symbol(symbol, "mono_signature_get_return_type", api.signature_get_return_type);
    bind_symbol(symbol, "mono_signature_is_instance", api.signature_is_instance);
    bind_symbol(symbol, "mono_type_get_type", api.type_get_type);
    bind_symbol(symbol, "mono_type_is_byref", api.type_is_byref);
    bind_symbol(symbol, "mono_type_get_class", api.type_get_class);
    bind_symbol(symbol, "mono_class_is_enum", api.class_is_enum);
    bind_symbol(symbol, "mono_class_enum_basetype", api.class_enum_basetype);
    bind_symbol(symbol, "mono_assembly_foreach", api.assembly_foreach);
    if (!metadata_api_complete(api)) return false;
    out = api;
    return true;
}

// Basename of a module reference, ASCII-lowercased, with ".dll" appended when missing.
// Returns an empty string when the basename is empty.
inline std::string normalize_module_key(std::string_view name) {
    const size_t slash = name.find_last_of("/\\");
    std::string base(slash == std::string_view::npos ? name : name.substr(slash + 1));
    if (base.empty()) return {};
    for (char& c : base) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    constexpr std::string_view kExt = ".dll";
    if (base.size() < kExt.size() || base.compare(base.size() - kExt.size(), kExt.size(), kExt) != 0) {
        base += kExt;
    }
    return base;
}

struct SignatureEntry {
    bool ok = false;
    bool ambiguous = false;
    mono_pinvoke_x86::Signature sig{};
    std::string reason;
};

namespace detail {

struct TypeDesc {
    uint8_t mono = 0;
    bool byref = false;
};

using CatalogKey = std::pair<std::string, std::string>;

}  // namespace detail

class SignatureCatalog {
public:
    static constexpr int kTableModuleRef = 0x1A;  // columns: Name
    static constexpr int kTableImplMap = 0x1C;    // columns: MappingFlags, MemberForwarded, ImportName, ImportScope
    static constexpr uint32_t kMonoTypeValueType = 0x11u;
    static constexpr uint32_t kMethodDefTokenBase = 0x06000000u;

    // Adds the ImplMap rows of one image and returns how many new keys this call stored.
    // Each image is read once: a repeat call for the same image returns 0 and changes nothing.
    // Image pointers must stay valid for the lifetime of the catalog.
    // A key that already exists is not counted again. A matching signature, or an identical
    // refusal, keeps the first entry. Any other combination marks the key ambiguous.
    // Rows that name a MethodDef but cannot be classified are stored with ok = false and
    // a reason, so find() can explain why a call was refused.
    size_t collect_image(const MetadataApi& api, void* image) {
        if (!image || !metadata_api_complete(api)) return 0;
        if (!collected_images_.insert(image).second) return 0;
        const void* implmap = api.image_get_table_info(image, kTableImplMap);
        const void* modref = api.image_get_table_info(image, kTableModuleRef);
        if (!implmap || !modref) return 0;
        const int implmap_rows = api.table_info_get_rows(implmap);
        const int modref_rows = api.table_info_get_rows(modref);
        if (implmap_rows <= 0) return 0;

        size_t added = 0;
        for (int i = 0; i < implmap_rows; ++i) {
            uint32_t cols[4] = {};
            api.metadata_decode_row(implmap, i, cols, 4);
            const uint16_t flags = static_cast<uint16_t>(cols[0] & 0xFFFFu);
            const uint32_t member = cols[1];
            const uint32_t import_index = cols[2];
            const uint32_t scope = cols[3];
            // Bit 0 selects MethodDef (1) or Field (0). The remaining bits are the row id.
            if ((member & 1u) != 1u || (member >> 1) == 0u || (member >> 1) > 0x00FFFFFFu) continue;
            if (scope == 0u || modref_rows <= 0 || scope > static_cast<uint32_t>(modref_rows)) continue;

            uint32_t mod_cols[1] = {};
            api.metadata_decode_row(modref, static_cast<int>(scope - 1u), mod_cols, 1);
            const char* mod_name = api.metadata_string_heap(image, mod_cols[0]);
            const char* import_name = api.metadata_string_heap(image, import_index);
            if (!mod_name || !import_name || !*mod_name || !*import_name) continue;
            std::string dll_key = normalize_module_key(mod_name);
            if (dll_key.empty()) continue;

            SignatureEntry entry = classify_row(api, image, member >> 1, flags);
            added += merge(detail::CatalogKey(std::move(dll_key), std::string(import_name)), std::move(entry));
        }
        return added;
    }

    size_t collect_assembly(const MetadataApi& api, void* assembly) {
        if (!assembly || !api.assembly_get_image) return 0;
        return collect_image(api, api.assembly_get_image(assembly));
    }

    // Visits every loaded assembly through assembly_foreach. Returns 0 when that entry point is absent.
    size_t collect_loaded_assemblies(const MetadataApi& api) {
        if (!api.assembly_foreach || !metadata_api_complete(api)) return 0;
        Visit visit{&api, this, 0};
        api.assembly_foreach(&SignatureCatalog::visit_assembly, &visit);
        return visit.added;
    }

    // The dll name is normalized, and the symbol name must match exactly.
    const SignatureEntry* find(std::string_view dll, std::string_view sym) const {
        const std::string dll_key = normalize_module_key(dll);
        if (dll_key.empty()) return nullptr;
        const auto it = entries_.find(detail::CatalogKey(dll_key, std::string(sym)));
        return it == entries_.end() ? nullptr : &it->second;
    }

    size_t size() const { return entries_.size(); }

private:
    struct Visit {
        const MetadataApi* api;
        SignatureCatalog* catalog;
        size_t added;
    };

    static void visit_assembly(void* assembly, void* user_data) {
        auto* visit = static_cast<Visit*>(user_data);
        visit->added += visit->catalog->collect_assembly(*visit->api, assembly);
    }

    // Reads a MonoType into a MonoTypeEnum. A value type that is an enum is replaced by its
    // underlying type. The by-ref bit always comes from the outer type.
    static bool unwrap_type(const MetadataApi& api, void* type, detail::TypeDesc& out) {
        if (!type) return false;
        out.byref = api.type_is_byref(type) != 0;
        int raw = api.type_get_type(type);
        if (static_cast<uint32_t>(raw) == kMonoTypeValueType) {
            void* klass = api.type_get_class(type);
            if (klass && api.class_is_enum(klass) != 0) {
                void* base = api.class_enum_basetype(klass);
                if (base) raw = api.type_get_type(base);
            }
        }
        if (raw < 0 || raw > 255) return false;
        out.mono = static_cast<uint8_t>(raw);
        return true;
    }

    static SignatureEntry classify_row(const MetadataApi& api, void* image, uint32_t rid, uint16_t flags) {
        SignatureEntry entry;
        void* method = api.get_method(image, kMethodDefTokenBase | rid, nullptr);
        if (!method) {
            entry.reason = "missing MethodDef";
            return entry;
        }
        void* sig = api.method_signature(method);
        if (!sig) {
            entry.reason = "missing method signature";
            return entry;
        }
        if (api.signature_is_instance(sig) != 0) {
            entry.reason = "instance method unsupported";
            return entry;
        }

        // The walk stops after kMaxParams + 1 parameters, so malformed metadata cannot loop
        // forever. classify_pinvoke rejects the extra one.
        uint8_t ptypes[mono_pinvoke_x86::kMaxParams + 1] = {};
        bool pbyref[mono_pinvoke_x86::kMaxParams + 1] = {};
        size_t count = 0;
        void* iter = nullptr;
        while (count <= mono_pinvoke_x86::kMaxParams) {
            void* param = api.signature_get_params(sig, &iter);
            if (!param) break;
            detail::TypeDesc desc;
            if (!unwrap_type(api, param, desc)) {
                entry.reason = "unsupported parameter type";
                return entry;
            }
            ptypes[count] = desc.mono;
            pbyref[count] = desc.byref;
            ++count;
        }

        void* ret = api.signature_get_return_type(sig);
        if (!ret) {
            entry.reason = "missing return type";
            return entry;
        }
        detail::TypeDesc ret_desc;
        if (!unwrap_type(api, ret, ret_desc)) {
            entry.reason = "unsupported return type";
            return entry;
        }

        const mono_pinvoke_x86::ClassifyResult result = mono_pinvoke_x86::classify_pinvoke(
            flags, ret_desc.mono, ret_desc.byref, ptypes, pbyref, count);
        entry.ok = result.ok;
        entry.sig = result.sig;
        entry.reason = result.reason;
        return entry;
    }

    // Returns 1 when the key is new and 0 when it was already present.
    size_t merge(detail::CatalogKey key, SignatureEntry entry) {
        const auto it = entries_.find(key);
        if (it == entries_.end()) {
            entries_.emplace(std::move(key), std::move(entry));
            return 1;
        }
        SignatureEntry& existing = it->second;
        if (existing.ambiguous) return 0;
        if (existing.ok && entry.ok && mono_pinvoke_x86::detail::same_signature(existing.sig, entry.sig)) {
            return 0;
        }
        if (!existing.ok && !entry.ok && existing.reason == entry.reason) return 0;
        existing.ambiguous = true;
        existing.ok = false;
        existing.reason = "conflicting P/Invoke overloads";
        return 0;
    }

    std::map<detail::CatalogKey, SignatureEntry> entries_;
    std::set<const void*> collected_images_;
};

}  // namespace mono_implmap
