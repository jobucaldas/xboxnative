// SPDX-License-Identifier: GPL-3.0-or-later
// Host and Win32 test for shell_dir (SHCreateDirectoryExW / SHCreateDirectoryExA):
// path validation, . and .. canonicalization, parent walk, real error preservation,
// race tolerance, POSIX temp fs checks, and Win32 createDirectoryExW/A coverage.
#include "../../uwph/shell32/sh_dir.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <map>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#define CHECK(expr)                                                               \
    do {                                                                          \
        if (!(expr)) {                                                            \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr);          \
            return 1;                                                             \
        }                                                                         \
    } while (0)

namespace {

enum class EntryKind { Missing, Dir, File };

struct FakeEntry {
    EntryKind kind = EntryKind::Missing;
    uint32_t create_error = shell_dir::kErrorSuccess;
    uint32_t attr_error = shell_dir::kErrorSuccess;
};

struct FakeFs {
    std::map<std::wstring, FakeEntry> entries;
    std::vector<std::wstring> create_calls;
    std::vector<std::wstring> attr_calls;
    std::map<std::wstring, EntryKind> race_on_create;

    static std::wstring canonical_key(const std::wstring& raw) {
        std::wstring s;
        s.reserve(raw.size());
        const bool verbatim = raw.rfind(L"\\\\?\\", 0) == 0;
        for (size_t i = 0; i < raw.size(); ++i) {
            wchar_t c = raw[i];
            if (!verbatim && c == L'/') c = L'\\';
            if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c + 32);
            s.push_back(c);
        }
        return s;
    }

    static bool parent_of(const std::wstring& key, std::wstring& parent) {
        if (key.size() == 3 && key[1] == L':' && key[2] == L'\\') return false;
        if (key.size() == 7 && key.rfind(L"\\\\?\\", 0) == 0 && key[5] == L':' && key[6] == L'\\')
            return false;
        const size_t unc_min = (key.rfind(L"\\\\?\\unc\\", 0) == 0) ? 8u : 2u;
        const size_t slash = key.find_last_of(L'\\');
        if (slash == std::wstring::npos || slash < unc_min) return false;
        if (key.rfind(L"\\\\", 0) == 0) {
            size_t sep_count = 0;
            for (size_t i = unc_min; i < slash; ++i) {
                if (key[i] == L'\\') ++sep_count;
            }
            if (sep_count == 0) return false;
        }
        parent = key.substr(0, slash);
        if (parent.size() == 2 && parent[1] == L':') parent.push_back(L'\\');
        if (parent.size() == 6 && parent.rfind(L"\\\\?\\", 0) == 0 && parent[5] == L':')
            parent.push_back(L'\\');
        return true;
    }

    shell_dir::Ops ops() {
        shell_dir::Ops o;
        o.create_dir = [this](const std::wstring& path) -> uint32_t {
            create_calls.push_back(path);
            const std::wstring key = canonical_key(path);
            std::wstring parent;
            if (parent_of(key, parent)) {
                auto pit = entries.find(parent);
                if (pit == entries.end() || pit->second.kind != EntryKind::Dir)
                    return shell_dir::kErrorPathNotFound;
            }
            auto race = race_on_create.find(key);
            if (race != race_on_create.end()) {
                entries[key].kind = race->second;
                race_on_create.erase(race);
                return shell_dir::kErrorAlreadyExists;
            }
            auto it = entries.find(key);
            if (it != entries.end()) {
                if (it->second.create_error != shell_dir::kErrorSuccess)
                    return it->second.create_error;
                if (it->second.kind != EntryKind::Missing)
                    return shell_dir::kErrorAlreadyExists;
            }
            entries[key].kind = EntryKind::Dir;
            return shell_dir::kErrorSuccess;
        };
        o.get_attrs = [this](const std::wstring& path, uint32_t& error) -> uint32_t {
            attr_calls.push_back(path);
            const std::wstring key = canonical_key(path);
            auto it = entries.find(key);
            if (it == entries.end() || it->second.kind == EntryKind::Missing) {
                error = (it != entries.end() && it->second.attr_error)
                            ? it->second.attr_error
                            : shell_dir::kErrorFileNotFound;
                return shell_dir::kInvalidFileAttributes;
            }
            if (it->second.attr_error != shell_dir::kErrorSuccess) {
                error = it->second.attr_error;
                return shell_dir::kInvalidFileAttributes;
            }
            error = shell_dir::kErrorSuccess;
            return it->second.kind == EntryKind::Dir ? shell_dir::kFileAttributeDirectory : 0x20u;
        };
        return o;
    }
};

#ifdef _WIN32
void remove_tree_w(const std::wstring& path) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) return;
    if (attrs & FILE_ATTRIBUTE_DIRECTORY) {
        WIN32_FIND_DATAW fd{};
        HANDLE find = FindFirstFileW((path + L"\\*").c_str(), &fd);
        if (find != INVALID_HANDLE_VALUE) {
            do {
                if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
                remove_tree_w(path + L"\\" + fd.cFileName);
            } while (FindNextFileW(find, &fd));
            FindClose(find);
        }
        SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
        RemoveDirectoryW(path.c_str());
    } else {
        SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(path.c_str());
    }
}
#else
uint32_t errno_to_win32(int e) {
    switch (e) {
    case ENOENT:
    case ENOTDIR:
        return shell_dir::kErrorPathNotFound;
    case EEXIST:
        return shell_dir::kErrorAlreadyExists;
    case EACCES:
    case EPERM:
        return shell_dir::kErrorAccessDenied;
    default:
        return 31u; // ERROR_GEN_FAILURE
    }
}

std::string map_fake_win32_to_posix(const std::wstring& wpath, const std::string& root) {
    if (wpath.size() < 3 || (wpath[0] != L'Z' && wpath[0] != L'z') || wpath[1] != L':' ||
        (wpath[2] != L'\\' && wpath[2] != L'/')) {
        return {};
    }
    std::string out = root;
    if (wpath.size() > 3) out.push_back('/');
    for (size_t i = 3; i < wpath.size(); ++i) {
        const wchar_t c = wpath[i];
        out.push_back(c == L'\\' ? '/' : static_cast<char>(c));
    }
    return out;
}

void remove_tree(const std::string& path) {
    struct stat st {};
    if (lstat(path.c_str(), &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        chmod(path.c_str(), 0700);
        if (DIR* d = opendir(path.c_str())) {
            while (dirent* ent = readdir(d)) {
                const std::string name(ent->d_name);
                if (name == "." || name == "..") continue;
                remove_tree(path + "/" + name);
            }
            closedir(d);
        }
        rmdir(path.c_str());
    } else {
        unlink(path.c_str());
    }
}
#endif

} // namespace

int main() {
    using namespace shell_dir;

    // 1. Null, empty, relative, rootless, malformed paths return ERROR_BAD_PATHNAME;
    //    invalid filename characters return ERROR_INVALID_NAME without calling OS ops
    {
        FakeFs fs;
        auto ops = fs.ops();
        const wchar_t* bad_pathnames[] = {
            nullptr,
            L"",
            L"relative",
            L"rel\\nested",
            L".\\local",
            L"..\\parent",
            L"\\no_drive",
            L"C:no_slash",
            L"1:\\bad_drive",
            L"\\\\?\\bad",
            L"\\\\?\\C:/forward",
            L"\\\\?\\C:\\double\\\\slash",
            L"\\\\?\\C:\\double\\\\",
            L"\\\\?\\UNC\\server",
            L"\\\\?\\UNC\\server\\",
            L"\\\\server",
            L"\\\\server\\",
            L"\\\\server\\.",
            L"\\\\.\\pipe\\x",
            L"\\\\\\triple",
        };
        for (const wchar_t* p : bad_pathnames) {
            CHECK(create_directory_ex_w(p, ops) == kErrorBadPathname);
        }

        const wchar_t* invalid_names[] = {
            L"C:\\bad<name",
            L"C:\\bad>name",
            L"C:\\bad:colon\\sub",
            L"C:\\good\\bad:sub",
            L"C:\\bad|pipe",
            L"C:\\bad?mark",
            L"C:\\bad*star",
            L"C:\\bad\"quote",
            L"C:\\ctrl\x01name",
            L"\\\\?\\C:\\a/forward",
            L"\\\\?\\C:\\a\\..",
            L"\\\\?\\UNC\\srv\\sh*re\\dir",
            L"\\\\srv\\sh?re\\dir",
        };
        for (const wchar_t* p : invalid_names) {
            CHECK(create_directory_ex_w(p, ops) == kErrorInvalidName);
        }
        CHECK(fs.create_calls.empty());
        CHECK(fs.attr_calls.empty());
    }

    // 2. Drive root handling: existing root -> ERROR_ALREADY_EXISTS; missing -> ERROR_FILE_NOT_FOUND; denied -> ERROR_ACCESS_DENIED
    {
        FakeFs fs;
        fs.entries[L"c:\\"].kind = EntryKind::Dir;
        CHECK(create_directory_ex_w(L"C:\\", fs.ops()) == kErrorAlreadyExists);
        CHECK(create_directory_ex_w(L"C:/", fs.ops()) == kErrorAlreadyExists);
        fs.entries[L"\\\\?\\c:\\"].kind = EntryKind::Dir;
        CHECK(create_directory_ex_w(L"\\\\?\\C:\\", fs.ops()) == kErrorAlreadyExists);
        fs.entries[L"d:\\"].kind = EntryKind::Missing;
        CHECK(create_directory_ex_w(L"D:\\", fs.ops()) == kErrorFileNotFound);
        fs.entries[L"e:\\"].attr_error = kErrorAccessDenied;
        CHECK(create_directory_ex_w(L"E:\\", fs.ops()) == kErrorAccessDenied);
    }

    // 3. Single-level and deep nested creation + repeated call -> ERROR_ALREADY_EXISTS
    {
        FakeFs fs;
        fs.entries[L"c:\\"].kind = EntryKind::Dir;
        CHECK(create_directory_ex_w(L"C:\\game", fs.ops()) == kErrorSuccess);
        CHECK(fs.create_calls.size() == 1 && fs.create_calls[0] == L"C:\\game");
        CHECK(create_directory_ex_w(L"C:\\game", fs.ops()) == kErrorAlreadyExists);

        fs.create_calls.clear();
        CHECK(create_directory_ex_w(L"C:\\game\\saves\\slot0\\backup", fs.ops()) == kErrorSuccess);
        CHECK(fs.entries[L"c:\\game\\saves"].kind == EntryKind::Dir);
        CHECK(fs.entries[L"c:\\game\\saves\\slot0"].kind == EntryKind::Dir);
        CHECK(fs.entries[L"c:\\game\\saves\\slot0\\backup"].kind == EntryKind::Dir);
        CHECK(fs.create_calls.size() == 4);
        CHECK(fs.create_calls[0] == L"C:\\game\\saves\\slot0\\backup");
        CHECK(fs.create_calls[1] == L"C:\\game\\saves");
        CHECK(fs.create_calls[2] == L"C:\\game\\saves\\slot0");
        CHECK(fs.create_calls[3] == L"C:\\game\\saves\\slot0\\backup");
        CHECK(create_directory_ex_w(L"C:\\game\\saves\\slot0\\backup\\", fs.ops()) == kErrorAlreadyExists);
    }

    // 4. . and .. canonicalization never creates popped missing ancestors
    {
        FakeFs fs;
        fs.entries[L"c:\\"].kind = EntryKind::Dir;
        CHECK(create_directory_ex_w(L"C:\\missing\\..\\target", fs.ops()) == kErrorSuccess);
        CHECK(fs.entries[L"c:\\target"].kind == EntryKind::Dir);
        CHECK(fs.entries.find(L"c:\\missing") == fs.entries.end());
        CHECK(fs.create_calls.size() == 1 && fs.create_calls[0] == L"C:\\target");

        fs.create_calls.clear();
        CHECK(create_directory_ex_w(L"C:\\a\\.\\ghost\\..\\b\\..\\c", fs.ops()) == kErrorSuccess);
        CHECK(fs.entries[L"c:\\a"].kind == EntryKind::Dir);
        CHECK(fs.entries[L"c:\\a\\c"].kind == EntryKind::Dir);
        CHECK(fs.entries.find(L"c:\\a\\ghost") == fs.entries.end());
        CHECK(fs.entries.find(L"c:\\a\\b") == fs.entries.end());

        CHECK(create_directory_ex_w(L"C:\\never_created\\..", fs.ops()) == kErrorAlreadyExists);
        CHECK(fs.entries.find(L"c:\\never_created") == fs.entries.end());

        fs.entries[L"\\\\srv\\share"].kind = EntryKind::Dir;
        CHECK(create_directory_ex_w(L"\\\\srv\\share\\skip\\..\\keep", fs.ops()) == kErrorSuccess);
        CHECK(fs.entries[L"\\\\srv\\share\\keep"].kind == EntryKind::Dir);
        CHECK(fs.entries.find(L"\\\\srv\\share\\skip") == fs.entries.end());
    }

    // 5. Mixed separators, double slashes on standard Win32 paths, trailing slashes, \\?\ and UNC paths
    {
        FakeFs fs;
        fs.entries[L"c:\\"].kind = EntryKind::Dir;
        CHECK(create_directory_ex_w(L"C:/mixed//path\\leaf//", fs.ops()) == kErrorSuccess);
        CHECK(fs.entries[L"c:\\mixed\\path\\leaf"].kind == EntryKind::Dir);
        CHECK(create_directory_ex_w(L"C:\\mixed\\path\\leaf", fs.ops()) == kErrorAlreadyExists);

        fs.entries[L"\\\\?\\c:\\"].kind = EntryKind::Dir;
        CHECK(create_directory_ex_w(L"\\\\?\\C:\\verbatim\\deep\\dir", fs.ops()) == kErrorSuccess);
        CHECK(fs.entries[L"\\\\?\\c:\\verbatim\\deep\\dir"].kind == EntryKind::Dir);
        CHECK(create_directory_ex_w(L"\\\\?\\C:\\verbatim\\deep\\dir\\", fs.ops()) == kErrorAlreadyExists);

        fs.entries[L"\\\\srv\\share"].kind = EntryKind::Dir;
        CHECK(create_directory_ex_w(L"\\\\srv\\share", fs.ops()) == kErrorAlreadyExists);
        CHECK(create_directory_ex_w(L"\\\\srv\\share\\profile\\data", fs.ops()) == kErrorSuccess);
        CHECK(fs.entries[L"\\\\srv\\share\\profile\\data"].kind == EntryKind::Dir);

        fs.entries[L"\\\\?\\unc\\srv\\share"].kind = EntryKind::Dir;
        CHECK(create_directory_ex_w(L"\\\\?\\UNC\\srv\\share\\", fs.ops()) == kErrorAlreadyExists);
        CHECK(create_directory_ex_w(L"\\\\?\\UNC\\srv\\share\\v1\\v2", fs.ops()) == kErrorSuccess);
        CHECK(fs.entries[L"\\\\?\\unc\\srv\\share\\v1\\v2"].kind == EntryKind::Dir);
    }

    // 6. Regular file blocking leaf -> ERROR_FILE_EXISTS; blocking intermediate -> ERROR_PATH_NOT_FOUND
    {
        FakeFs fs;
        fs.entries[L"c:\\"].kind = EntryKind::Dir;
        fs.entries[L"c:\\blob"].kind = EntryKind::File;
        CHECK(create_directory_ex_w(L"C:\\blob", fs.ops()) == kErrorFileExists);
        fs.create_calls.clear();
        CHECK(create_directory_ex_w(L"C:\\blob\\child\\grand", fs.ops()) == kErrorPathNotFound);
        CHECK(fs.entries.find(L"c:\\blob\\child") == fs.entries.end());
    }

    // 7. Real Win32 errors (ERROR_ACCESS_DENIED, ERROR_DISK_FULL=112) are never ignored
    {
        FakeFs fs;
        fs.entries[L"c:\\"].kind = EntryKind::Dir;
        fs.entries[L"c:\\locked"].create_error = kErrorAccessDenied;
        CHECK(create_directory_ex_w(L"C:\\locked", fs.ops()) == kErrorAccessDenied);

        fs.entries[L"c:\\parent_denied\\sub"].attr_error = kErrorAccessDenied;
        fs.entries[L"c:\\parent_denied"].kind = EntryKind::Dir;
        CHECK(create_directory_ex_w(L"C:\\parent_denied\\sub\\leaf", fs.ops()) == kErrorAccessDenied);

        fs.entries[L"c:\\full"].create_error = 112u; // ERROR_DISK_FULL
        CHECK(create_directory_ex_w(L"C:\\full\\child", fs.ops()) == 112u);

        fs.entries[L"c:\\okparent\\denied_leaf"].create_error = kErrorAccessDenied;
        CHECK(create_directory_ex_w(L"C:\\okparent\\denied_leaf", fs.ops()) == kErrorAccessDenied);
        CHECK(fs.entries[L"c:\\okparent"].kind == EntryKind::Dir);
    }

    // 8. Concurrent creation races (peer creates parent dir, parent file, or leaf dir mid-walk)
    {
        FakeFs fs;
        fs.entries[L"c:\\"].kind = EntryKind::Dir;
        fs.race_on_create[L"c:\\race_dir"] = EntryKind::Dir;
        CHECK(create_directory_ex_w(L"C:\\race_dir\\leaf", fs.ops()) == kErrorSuccess);
        CHECK(fs.entries[L"c:\\race_dir\\leaf"].kind == EntryKind::Dir);

        fs.race_on_create[L"c:\\race_file"] = EntryKind::File;
        CHECK(create_directory_ex_w(L"C:\\race_file\\leaf", fs.ops()) == kErrorPathNotFound);

        fs.entries[L"c:\\leaf_race_parent"].kind = EntryKind::Dir;
        fs.race_on_create[L"c:\\leaf_race_parent\\dir"] = EntryKind::Dir;
        CHECK(create_directory_ex_w(L"C:\\leaf_race_parent\\dir", fs.ops()) == kErrorAlreadyExists);
    }

    // 9. Narrow / UTF-8 wrapper (create_directory_ex_a)
    {
        FakeFs fs;
        fs.entries[L"c:\\"].kind = EntryKind::Dir;
        CHECK(create_directory_ex_a(nullptr, fs.ops()) == kErrorBadPathname);
        CHECK(create_directory_ex_a("", fs.ops()) == kErrorBadPathname);
        CHECK(create_directory_ex_a("C:\\bad\xFFutf8", fs.ops()) == kErrorBadPathname);
        CHECK(create_directory_ex_a("C:\\saves\\caf\xC3\xA9\\slot1", fs.ops()) == kErrorSuccess);
        CHECK(fs.entries[L"c:\\saves\\caf\u00e9\\slot1"].kind == EntryKind::Dir);
        CHECK(create_directory_ex_a("C:\\saves\\caf\xC3\xA9\\slot1", fs.ops()) == kErrorAlreadyExists);
        Ops empty_ops;
        CHECK(create_directory_ex_w(L"C:\\x", empty_ops) == kErrorInvalidParameter);
    }

#ifdef _WIN32
    // 10. Real Win32 createDirectoryExW / createDirectoryExA regression (MinGW / Wine)
    {
        wchar_t temp_root[MAX_PATH]{};
        const DWORD n = GetTempPathW(MAX_PATH, temp_root);
        CHECK(n > 0 && n < MAX_PATH);
        size_t tlen = n;
        while (tlen > 0 && (temp_root[tlen - 1] == L'\\' || temp_root[tlen - 1] == L'/'))
            temp_root[--tlen] = L'\0';
        wchar_t base[MAX_PATH]{};
        std::swprintf(base, MAX_PATH, L"%ls\\shdir-%lu", temp_root, static_cast<unsigned long>(GetCurrentProcessId()));
        remove_tree_w(base);
        CHECK(CreateDirectoryW(base, nullptr));

        // Nested walk clears thread LastError back to ERROR_SUCCESS on success
        SetLastError(0xdead);
        const std::wstring nested = std::wstring(base) + L"\\a\\b\\c";
        CHECK(createDirectoryExW(nullptr, nested.c_str(), nullptr) == ERROR_SUCCESS);
        CHECK(GetLastError() == ERROR_SUCCESS);
        const DWORD nested_attrs = GetFileAttributesW(nested.c_str());
        CHECK(nested_attrs != INVALID_FILE_ATTRIBUTES && (nested_attrs & FILE_ATTRIBUTE_DIRECTORY));

        // Repeating on existing dir returns ERROR_ALREADY_EXISTS and sets LastError
        SetLastError(0);
        CHECK(createDirectoryExW(nullptr, nested.c_str(), nullptr) == ERROR_ALREADY_EXISTS);
        CHECK(GetLastError() == ERROR_ALREADY_EXISTS);

        // Dot-dot canonicalization never creates skipped intermediate directory
        const std::wstring skipped = std::wstring(base) + L"\\skip_parent";
        const std::wstring kept = std::wstring(base) + L"\\skip_parent\\..\\kept_leaf";
        const std::wstring kept_real = std::wstring(base) + L"\\kept_leaf";
        CHECK(createDirectoryExW(nullptr, kept.c_str(), nullptr) == ERROR_SUCCESS);
        CHECK(GetLastError() == ERROR_SUCCESS);
        CHECK(GetFileAttributesW(skipped.c_str()) == INVALID_FILE_ATTRIBUTES);
        CHECK(GetFileAttributesW(kept_real.c_str()) != INVALID_FILE_ATTRIBUTES);

        // File blocking leaf vs intermediate
        const std::wstring blocker = std::wstring(base) + L"\\file_blocker";
        HANDLE hf = CreateFileW(blocker.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        CHECK(hf != INVALID_HANDLE_VALUE);
        CloseHandle(hf);
        CHECK(createDirectoryExW(nullptr, blocker.c_str(), nullptr) == ERROR_FILE_EXISTS);
        CHECK(GetLastError() == ERROR_FILE_EXISTS);
        CHECK(createDirectoryExW(nullptr, (blocker + L"\\child").c_str(), nullptr) == ERROR_PATH_NOT_FOUND);
        CHECK(GetLastError() == ERROR_PATH_NOT_FOUND);

        // \\?\ verbatim and narrow createDirectoryExA paths
        const std::wstring verbatim = L"\\\\?\\" + std::wstring(base) + L"\\verb\\sub";
        CHECK(createDirectoryExW(nullptr, verbatim.c_str(), nullptr) == ERROR_SUCCESS);
        CHECK(GetLastError() == ERROR_SUCCESS);
        CHECK(GetFileAttributesW((std::wstring(base) + L"\\verb\\sub").c_str()) != INVALID_FILE_ATTRIBUTES);

        char narrow_base[MAX_PATH]{};
        const int conv = WideCharToMultiByte(CP_ACP, 0, base, -1, narrow_base, MAX_PATH, nullptr, nullptr);
        CHECK(conv > 0);
        const std::string narrow_leaf = std::string(narrow_base) + "\\ansi\\deep";
        CHECK(createDirectoryExA(nullptr, narrow_leaf.c_str(), nullptr) == ERROR_SUCCESS);
        CHECK(GetLastError() == ERROR_SUCCESS);
        CHECK(GetFileAttributesW((std::wstring(base) + L"\\ansi\\deep").c_str()) != INVALID_FILE_ATTRIBUTES);
        CHECK(createDirectoryExA(nullptr, nullptr, nullptr) == ERROR_BAD_PATHNAME);
        CHECK(createDirectoryExW(nullptr, L"relative\\path", nullptr) == ERROR_BAD_PATHNAME);
        CHECK(createDirectoryExW(nullptr, (std::wstring(base) + L"\\bad*name").c_str(), nullptr) == ERROR_INVALID_NAME);

        remove_tree_w(base);
    }
#else
    // 10. Real POSIX temp filesystem verification (real mkdir / lstat / EACCES / ENOTDIR / EEXIST)
    {
        char tmpl[] = "/tmp/shell32-dir-test-XXXXXX";
        char* dir = mkdtemp(tmpl);
        CHECK(dir != nullptr);
        const std::string root(dir);

        Ops real_ops;
        real_ops.create_dir = [&](const std::wstring& wpath) -> uint32_t {
            const std::string p = map_fake_win32_to_posix(wpath, root);
            if (p.empty()) return kErrorPathNotFound;
            if (mkdir(p.c_str(), 0755) == 0) return kErrorSuccess;
            return errno_to_win32(errno);
        };
        real_ops.get_attrs = [&](const std::wstring& wpath, uint32_t& err) -> uint32_t {
            const std::string p = map_fake_win32_to_posix(wpath, root);
            if (p.empty()) {
                err = kErrorPathNotFound;
                return kInvalidFileAttributes;
            }
            struct stat st {};
            if (lstat(p.c_str(), &st) != 0) {
                err = errno_to_win32(errno);
                return kInvalidFileAttributes;
            }
            err = kErrorSuccess;
            return S_ISDIR(st.st_mode) ? kFileAttributeDirectory : 0x20u;
        };

        CHECK(create_directory_ex_w(L"Z:\\alpha\\beta\\gamma", real_ops) == kErrorSuccess);
        struct stat st {};
        CHECK(stat((root + "/alpha/beta/gamma").c_str(), &st) == 0 && S_ISDIR(st.st_mode));
        CHECK(create_directory_ex_w(L"Z:\\alpha\\beta\\gamma", real_ops) == kErrorAlreadyExists);
        CHECK(create_directory_ex_a("Z:\\alpha\\delta\\sub", real_ops) == kErrorSuccess);
        CHECK(stat((root + "/alpha/delta/sub").c_str(), &st) == 0 && S_ISDIR(st.st_mode));

        const int fd = open((root + "/alpha/blocker").c_str(), O_CREAT | O_WRONLY, 0644);
        CHECK(fd >= 0);
        close(fd);
        CHECK(create_directory_ex_w(L"Z:\\alpha\\blocker", real_ops) == kErrorFileExists);
        CHECK(create_directory_ex_w(L"Z:\\alpha\\blocker\\child", real_ops) == kErrorPathNotFound);

        if (geteuid() != 0) {
            CHECK(mkdir((root + "/ro").c_str(), 0500) == 0);
            CHECK(create_directory_ex_w(L"Z:\\ro\\sub\\leaf", real_ops) == kErrorAccessDenied);
        }

        remove_tree(root);
    }
#endif

    std::puts("PASS shell32 SHCreateDirectoryExW/A: validation, canonicalization, recursive walk, error codes, real fs");
    return 0;
}
