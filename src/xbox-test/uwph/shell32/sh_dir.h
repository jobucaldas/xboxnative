// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Portable SHCreateDirectoryExW / SHCreateDirectoryExA implementation for Play's
// shell32 route. Walks parent segments cleanly for drive paths (C:\...), extended
// length paths (\\?\C:\..., \\?\UNC\server\share\...), and UNC paths
// (\\server\share\...), canonicalizing . and .. segments and returning real
// Win32 error codes without ignoring CreateDirectoryW / GetFileAttributesW errors.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#endif

namespace shell_dir {
constexpr uint32_t kErrorSuccess = 0;
constexpr uint32_t kErrorFileNotFound = 2;
constexpr uint32_t kErrorPathNotFound = 3;
constexpr uint32_t kErrorAccessDenied = 5;
constexpr uint32_t kErrorFileExists = 80;
constexpr uint32_t kErrorInvalidParameter = 87;
constexpr uint32_t kErrorInvalidName = 123;
constexpr uint32_t kErrorBadPathname = 161;
constexpr uint32_t kErrorAlreadyExists = 183;
constexpr uint32_t kInvalidFileAttributes = 0xFFFFFFFFu;
constexpr uint32_t kFileAttributeDirectory = 0x10u;

struct Ops {
    // Returns 0 (ERROR_SUCCESS) on success, or a non-zero Win32 error code on failure
    std::function<uint32_t(const std::wstring&)> create_dir;
    // Returns Win32 file attributes, or kInvalidFileAttributes (setting error)
    std::function<uint32_t(const std::wstring&, uint32_t& error)> get_attrs;
};

inline bool is_ascii_alpha(wchar_t c) {
    return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z');
}

inline bool is_invalid_segment_char(wchar_t c, bool allow_forward_slash) {
    if (c < 32) return true;
    if (!allow_forward_slash && c == L'/') return true;
    return c == L'<' || c == L'>' || c == L':' || c == L'"' || c == L'|' || c == L'?' || c == L'*';
}

inline uint32_t check_unc_component(const std::wstring& s, bool allow_forward_slash) {
    for (wchar_t c : s) {
        if (is_invalid_segment_char(c, allow_forward_slash)) return kErrorInvalidName;
    }
    if (s.empty() || s == L"." || s == L"..") return kErrorBadPathname;
    return kErrorSuccess;
}

inline uint32_t parse_path(const wchar_t* raw, std::wstring& root, std::vector<std::wstring>& prefixes) {
    root.clear();
    prefixes.clear();
    if (!raw || !raw[0]) return kErrorBadPathname;

    const std::wstring p(raw);
    auto is_sep = [](wchar_t c) { return c == L'\\' || c == L'/'; };
    size_t pos = 0;
    bool allow_forward_slash = true;

    if (p.size() >= 4 && p[0] == L'\\' && p[1] == L'\\' && p[2] == L'?' && p[3] == L'\\') {
        allow_forward_slash = false;
        if (p.size() >= 8 &&
            (p[4] == L'U' || p[4] == L'u') &&
            (p[5] == L'N' || p[5] == L'n') &&
            (p[6] == L'C' || p[6] == L'c') &&
            p[7] == L'\\') {
            const size_t s1 = p.find(L'\\', 8);
            if (s1 == std::wstring::npos) {
                const uint32_t err = check_unc_component(p.substr(8), false);
                return err != kErrorSuccess ? err : kErrorBadPathname;
            }
            if (const uint32_t err = check_unc_component(p.substr(8, s1 - 8), false); err != kErrorSuccess)
                return err;
            size_t s2 = p.find(L'\\', s1 + 1);
            if (s2 == std::wstring::npos) s2 = p.size();
            if (const uint32_t err = check_unc_component(p.substr(s1 + 1, s2 - (s1 + 1)), false); err != kErrorSuccess)
                return err;
            root = p.substr(0, s2);
            pos = s2;
        } else if (p.size() >= 7 && is_ascii_alpha(p[4]) && p[5] == L':' && p[6] == L'\\') {
            root = p.substr(0, 7);
            pos = 7;
        } else {
            return kErrorBadPathname;
        }
    } else if (p.size() >= 2 && is_sep(p[0]) && is_sep(p[1])) {
        if (p.size() >= 3 && (p[2] == L'?' || p[2] == L'.' || is_sep(p[2]))) return kErrorBadPathname;
        size_t s1 = 2;
        while (s1 < p.size() && !is_sep(p[s1])) ++s1;
        if (const uint32_t err = check_unc_component(p.substr(2, s1 - 2), true); err != kErrorSuccess)
            return err;
        if (s1 >= p.size()) return kErrorBadPathname;
        size_t s2 = s1 + 1;
        while (s2 < p.size() && !is_sep(p[s2])) ++s2;
        if (const uint32_t err = check_unc_component(p.substr(s1 + 1, s2 - (s1 + 1)), true); err != kErrorSuccess)
            return err;
        root = p.substr(0, s2);
        pos = s2;
    } else if (p.size() >= 3 && is_ascii_alpha(p[0]) && p[1] == L':' && is_sep(p[2])) {
        root = p.substr(0, 3);
        pos = 3;
    } else {
        return kErrorBadPathname;
    }

    if (!allow_forward_slash) {
        if (pos < p.size() && p[pos] == L'\\' && root.back() != L'\\') ++pos;
        while (pos < p.size()) {
            const size_t next = p.find(L'\\', pos);
            const size_t end = (next == std::wstring::npos) ? p.size() : next;
            if (end == pos) return kErrorBadPathname;
            const std::wstring seg = p.substr(pos, end - pos);
            if (seg == L"." || seg == L"..") return kErrorInvalidName;
            for (wchar_t c : seg) {
                if (is_invalid_segment_char(c, false)) return kErrorInvalidName;
            }
            prefixes.push_back(p.substr(0, end));
            if (next == std::wstring::npos) break;
            pos = next + 1;
        }
        return kErrorSuccess;
    }

    std::vector<std::wstring> segments;
    while (pos < p.size()) {
        while (pos < p.size() && is_sep(p[pos])) ++pos;
        if (pos >= p.size()) break;
        size_t end = pos;
        while (end < p.size() && !is_sep(p[end])) {
            if (is_invalid_segment_char(p[end], true)) return kErrorInvalidName;
            ++end;
        }
        std::wstring seg = p.substr(pos, end - pos);
        if (seg == L".") {
            // Current-directory marker collapses before walking parents
        } else if (seg == L"..") {
            if (!segments.empty()) segments.pop_back();
        } else {
            segments.push_back(std::move(seg));
        }
        pos = end;
    }

    std::wstring current = root;
    prefixes.reserve(segments.size());
    for (const auto& seg : segments) {
        if (!current.empty() && !is_sep(current.back())) current.push_back(L'\\');
        current.append(seg);
        prefixes.push_back(current);
    }
    return kErrorSuccess;
}

inline uint32_t check_existing(const std::wstring& path, const Ops& ops, uint32_t fallback_err) {
    uint32_t attr_err = kErrorSuccess;
    const uint32_t attrs = ops.get_attrs(path, attr_err);
    if (attrs != kInvalidFileAttributes)
        return (attrs & kFileAttributeDirectory) ? kErrorAlreadyExists : kErrorFileExists;
    return attr_err ? attr_err : fallback_err;
}

inline uint32_t create_directory_ex_w(const wchar_t* path, const Ops& ops) {
    if (!ops.create_dir || !ops.get_attrs) return kErrorInvalidParameter;
    std::wstring root;
    std::vector<std::wstring> prefixes;
    const uint32_t parse_err = parse_path(path, root, prefixes);
    if (parse_err != kErrorSuccess) return parse_err;
    if (prefixes.empty()) return check_existing(root, ops, kErrorPathNotFound);

    const std::wstring& target = prefixes.back();
    uint32_t err = ops.create_dir(target);
    if (err == kErrorSuccess) return kErrorSuccess;
    if (err == kErrorAlreadyExists) return check_existing(target, ops, err);
    if (err != kErrorPathNotFound && err != kErrorFileNotFound) return err;

    for (size_t i = 0; i + 1 < prefixes.size(); ++i) {
        uint32_t attr_err = kErrorSuccess;
        const uint32_t attrs = ops.get_attrs(prefixes[i], attr_err);
        if (attrs != kInvalidFileAttributes) {
            if (!(attrs & kFileAttributeDirectory)) return kErrorPathNotFound;
            continue;
        }
        if (attr_err != kErrorFileNotFound && attr_err != kErrorPathNotFound)
            return attr_err ? attr_err : kErrorPathNotFound;
        const uint32_t dir_err = ops.create_dir(prefixes[i]);
        if (dir_err == kErrorSuccess) continue;
        if (dir_err == kErrorAlreadyExists) {
            uint32_t retry_err = kErrorSuccess;
            const uint32_t retry_attrs = ops.get_attrs(prefixes[i], retry_err);
            if (retry_attrs != kInvalidFileAttributes) {
                if (!(retry_attrs & kFileAttributeDirectory)) return kErrorPathNotFound;
                continue;
            }
            return retry_err ? retry_err : dir_err;
        }
        return dir_err;
    }

    err = ops.create_dir(target);
    if (err == kErrorSuccess) return kErrorSuccess;
    if (err == kErrorAlreadyExists) return check_existing(target, ops, err);
    return err;
}

inline bool utf8_to_wide(const char* src, std::wstring& out) {
    if (!src || !src[0]) return false;
    out.clear();
    const auto* p = reinterpret_cast<const unsigned char*>(src);
    while (*p) {
        uint32_t cp = 0;
        const unsigned char b0 = *p++;
        if (b0 < 0x80) {
            cp = b0;
        } else if ((b0 & 0xE0) == 0xC0) {
            if ((p[0] & 0xC0) != 0x80) return false;
            cp = ((b0 & 0x1Fu) << 6) | (p[0] & 0x3Fu);
            p += 1;
            if (cp < 0x80) return false;
        } else if ((b0 & 0xF0) == 0xE0) {
            if ((p[0] & 0xC0) != 0x80 || (p[1] & 0xC0) != 0x80) return false;
            cp = ((b0 & 0x0Fu) << 12) | ((p[0] & 0x3Fu) << 6) | (p[1] & 0x3Fu);
            p += 2;
            if (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        } else if ((b0 & 0xF8) == 0xF0) {
            if ((p[0] & 0xC0) != 0x80 || (p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80) return false;
            cp = ((b0 & 0x07u) << 18) | ((p[0] & 0x3Fu) << 12) | ((p[1] & 0x3Fu) << 6) | (p[2] & 0x3Fu);
            p += 3;
            if (cp < 0x10000 || cp > 0x10FFFF) return false;
        } else {
            return false;
        }
        if (sizeof(wchar_t) >= 4 || cp <= 0xFFFF) {
            out.push_back(static_cast<wchar_t>(cp));
        } else {
            cp -= 0x10000;
            out.push_back(static_cast<wchar_t>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)));
        }
    }
    return true;
}

inline uint32_t create_directory_ex_a(const char* path, const Ops& ops) {
    std::wstring wide;
    if (!utf8_to_wide(path, wide)) return kErrorBadPathname;
    return create_directory_ex_w(wide.c_str(), ops);
}

#ifdef _WIN32
inline UINT file_codepage() {
    using Encoding = BOOL (WINAPI*)();
    static const Encoding encoding = []() -> Encoding {
        HMODULE module = LoadLibraryExW(L"kernel32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto p = module ? GetProcAddress(module, "AreFileApisANSI") : nullptr;
        return reinterpret_cast<Encoding>(reinterpret_cast<uintptr_t>(p));
    }();
    return (!encoding || encoding()) ? CP_ACP : CP_OEMCP;
}

inline Ops win32_ops(const SECURITY_ATTRIBUTES* psa) {
    Ops ops;
    ops.create_dir = [psa](const std::wstring& dir) -> uint32_t {
        if (CreateDirectoryW(dir.c_str(), const_cast<LPSECURITY_ATTRIBUTES>(psa))) {
            SetLastError(kErrorSuccess);
            return kErrorSuccess;
        }
        DWORD err = GetLastError();
        return err ? static_cast<uint32_t>(err) : kErrorPathNotFound;
    };
    ops.get_attrs = [](const std::wstring& dir, uint32_t& err) -> uint32_t {
        DWORD attrs = GetFileAttributesW(dir.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) {
            err = static_cast<uint32_t>(GetLastError());
            return kInvalidFileAttributes;
        }
        err = kErrorSuccess;
        return static_cast<uint32_t>(attrs);
    };
    return ops;
}

inline int WINAPI createDirectoryExW(HWND, LPCWSTR path, const SECURITY_ATTRIBUTES* psa) {
    const uint32_t err = create_directory_ex_w(path, win32_ops(psa));
    SetLastError(err);
    return static_cast<int>(err);
}

inline int WINAPI createDirectoryExA(HWND, LPCSTR path, const SECURITY_ATTRIBUTES* psa) {
    if (!path || !path[0]) {
        SetLastError(kErrorBadPathname);
        return static_cast<int>(kErrorBadPathname);
    }
    const UINT cp = file_codepage();
    const int needed = MultiByteToWideChar(cp, 0, path, -1, nullptr, 0);
    if (needed <= 0) {
        DWORD err = GetLastError();
        if (!err) err = kErrorBadPathname;
        SetLastError(err);
        return static_cast<int>(err);
    }
    std::wstring wide(static_cast<size_t>(needed), L'\0');
    if (!MultiByteToWideChar(cp, 0, path, -1, &wide[0], needed)) {
        DWORD err = GetLastError();
        if (!err) err = kErrorBadPathname;
        SetLastError(err);
        return static_cast<int>(err);
    }
    if (!wide.empty() && wide.back() == L'\0') wide.pop_back();
    const uint32_t err = create_directory_ex_w(wide.c_str(), win32_ops(psa));
    SetLastError(err);
    return static_cast<int>(err);
}
#endif
}
