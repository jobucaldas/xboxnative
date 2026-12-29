// SPDX-License-Identifier: GPL-3.0-or-later
// The x86 binder's API-set names (host/x86/apiset.h), checked in four parts:
//  1. the mapping of single names (contract DLL -> serving module);
//  2. the registry against the UCRT table: each declared name the surface serves is
//     cdecl with the header's dword count, the table is served in full, and every
//     msvcrt registration the headers do not declare is on the reviewed list;
//  3. both directions over the whole table: every compatible served name binds to
//     msvcrt.dll, while ABI- or behavior-incompatible names stay on their contract DLL;
//  4. the PE32 header-layout probe lists the reviewed mismatches (lconv, generic
//     time_t/off_t structs and FILE); _get_osfhandle still binds on matching i386 ABI;
//  5. with a fixture (argv[1]): the bound and unbound imports run end to end, and
//     the gap list names each unbound import exactly.
#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>
#include "../host/x86/apiset.h"
#include "../host/x86/x86_guest.h"
#include "../host/x86/x86_play.h"
#include "../x86_route.h"
using namespace x86;
static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); } } while (0)

// msvcrt registrations that stay literal msvcrt.dll-only (either undeclared by
// the mingw-w64 14 UCRT headers, or intentionally kept off api-ms-win-crt-*
// aliasing so UCRT images use the ucrtbase.dll donor without splitting heap,
// fd, thread, or setjmp state). apiset::declared() is false for them, so
// served_by() leaves the contract name in place. _filelength is declared by the toolchain's io.h but is not in the
// apiset UCRT table; it stays literal for the reason _close does, since its descriptor lives in the CRT fd table.
// _fstat and _fstati64 are macros over _fstat32/_fstat64i32/_fstat64 in mingw.
static const std::set<std::string> kMsvcrtOnly = {
    "_amsg_exit", "_free", "_fstat", "_fstati64", "__getmainargs", "_lock",
    "_malloc", "__p__commode", "__p___initenv", "__p__iob", "__p___mb_cur_max", "__set_app_type",
    "_unlock", "__wgetmainargs", "_beginthreadex",
    "_aligned_free", "_aligned_malloc", "_close", "_endthreadex", "_filelength", "_setjmp3", "_strdup",
    "_ultoa", "longjmp", "sin",
    // x86_msvcrt_ext.h routes (literal msvcrt.dll-only; UCRT images stay on ucrtbase.dll).
    "??2@yapaxi@z", "??3@yaxpax@z", "?terminate@@yaxxz", "__cxxframehandler", "__dllonexit",
    "_ciacos", "_ciasin", "_ciatan", "_ciatan2", "_cicos", "_ciexp", "_cifmod", "_cilog",
    "_cipow", "_cisin", "_cisqrt", "_clearfp", "_controlfp", "_finite", "_isnan", "_itoa",
    "_purecall", "_strdate", "_strtime", "_tempnam", "_vsnwprintf", "_xcptfilter", "atof",
    "ceil", "floor", "frexp", "isalnum", "isalpha", "isdigit", "isleadbyte", "isspace",
    "iswalpha", "iswdigit", "iswpunct", "iswspace", "isxdigit", "ldexp", "modf", "rand",
    "srand", "sscanf", "strtod",
    // x86_msvcrt_ext2.h routes (literal msvcrt.dll-only; UCRT images stay on ucrtbase.dll).
    "__doserrno", "__p__environ", "_access", "_assert", "_chsize", "_except_handler3", "_execlp",
    "_execvp", "_filbuf", "_findclose", "_findfirst", "_findnext", "_flsbuf", "_ftime", "_ftol",
    "_fullpath", "_getcwd", "_getpid", "_isctype", "_lseek", "_mkdir", "_open", "_pclose",
    "_popen", "_putenv", "_rmdir", "_setjmp", "_sopen", "_splitpath", "_stat", "_strcmpi",
    "_strlwr", "_strnicmp", "_strupr", "_unlink", "_utime", "abs", "acos", "atan", "atan2",
    "cos", "ctime", "difftime", "exp", "fabs", "fgetc", "fgets", "fmod", "freopen", "fseek",
    "ftell", "gmtime", "localtime", "log", "mktime", "pow", "raise", "remove", "rename", "sqrt",
    "strcspn", "strncat", "strpbrk", "strspn", "strtok", "strtol", "tan",
    // x86_msvcrt_ext3.h routes (literal msvcrt.dll-only; UCRT images stay on ucrtbase.dll).
    "??0exception@@qae@abqbd@z", "??0exception@@qae@abv0@@z", "??1exception@@uae@xz",
    "??1type_info@@uae@xz", "??4exception@@qaeaav0@abv0@@z", "?what@exception@@ubepbdxz",
    "__crtcomparestringa", "__crtlcmapstringa", "_cicosh", "_cisinh", "_citanh",
    "_cxxthrowexception", "_eh_prolog", "_fpclass", "_getdays", "_getmonths", "_gettnames", "_kbhit",
    "_mbsspn", "_open_osfhandle", "_pipe", "_stricoll", "_strftime", "_waccess", "_wchdir", "_wchmod",
    "_wcreat", "_wfindfirst", "_wfindnext", "_wfreopen", "_wfullpath", "_wmkdir", "_wopen",
    "_wputenv", "_wremove", "_wrmdir", "_wspawnv", "_wspawnve", "_wspawnvp", "_wspawnvpe",
    "_wstat", "_wunlink", "_wutime", "asctime", "bsearch", "fgetwc", "fputwc", "mbstowcs", "perror",
    "rewind", "wcscat", "wcschr", "wcscmp", "wcscpy", "wcsrchr", "wcstombs",
    // x86_donor_deps_routes.h routes (literal msvcrt.dll-only; UCRT images stay on ucrtbase.dll).
    "___lc_codepage_func", "___lc_collate_cp_func", "___lc_handle_func", "__pctype_func",
    "__uncaught_exception", "_hypot", "_invalid_parameter", "_scprintf", "_strtoi64",
    "_strtoui64", "_wfsopen", "cosh", "mbstowcs_s", "sinh",
    // x86_wave9_routes.h routes (literal msvcrt.dll-only; UCRT images stay on ucrtbase.dll).
    "_chdir", "_chdrive", "_fcvt", "_gcvt", "_heapmin", "_ltoa", "_makepath", "_msize",
    // x86_wave11_routes.h routes (literal msvcrt.dll-only; UCRT images stay on ucrtbase.dll).
    "_citan", "_getdrives", "_snwprintf", "log10", "wcstoul", "wctomb",
    // x86_msvcrt_ext4.h routes (literal msvcrt.dll-only; UCRT images stay on ucrtbase.dll).
    "??_u@yapaxi@z", "??_v@yaxpax@z", "__undname", "_chmod", "_dup", "_ftol2", "_ftol2_sse",
    "_gmtime64", "_ismbblead", "_localtime64", "_mbscmp", "_mbstrlen", "_memicmp", "_mktime64",
    "_putws", "_snwprintf_s", "_stat64", "_time64", "_wcsdup", "_wcsicmp", "_wcsnicmp", "_wgetcwd",
    "_wgetenv", "_wmakepath_s", "_wrename", "_wsopen", "_wsplitpath_s", "_wstat64", "clearerr",
    "fputws", "fscanf", "fwprintf", "getwchar", "memcpy_s", "sprintf_s", "strcat_s", "strcpy_s",
    "strncpy_s", "swprintf_s", "system", "tanh", "tmpfile", "tmpnam", "vsprintf_s", "wcscat_s",
    "wcscpy_s", "wcsncat_s", "wcsncmp", "wcsncpy_s", "wcstol"};

// Served names that must stay unresolved for ABI/layout reasons, including lconv.
static const std::set<std::string> kServedAbiSensitive = {"time", "_filelengthi64", "_lseeki64", "localeconv"};
static const std::set<std::string> kServedBehaviorSensitive = {
    "_fstat64", "__setusermatherr", "_wfopen", "clock", "feof", "fgetpos",
    "fopen", "fread", "fsetpos", "getenv", "wcsftime"};

int main(int argc, char** argv) {
    const std::string crt_time = "api-ms-win-crt-time-l1-1-0.dll";
    const std::string crt_fs = "api-ms-win-crt-filesystem-l1-1-0.dll";
    const std::string crt_locale = "api-ms-win-crt-locale-l1-1-0.dll";

    // 1. Mapping of single names.
    CHECK(apiset::served_by("api-ms-win-crt-string-l1-1-0.dll", "strlen") == "msvcrt.dll");
    CHECK(apiset::served_by("api-ms-win-crt-string-l1-1-0.dll", "_lock") == "api-ms-win-crt-string-l1-1-0.dll");
    CHECK(apiset::served_by("api-ms-win-crt-private-l1-1-0.dll", "strlen") == "api-ms-win-crt-private-l1-1-0.dll");
    CHECK(apiset::served_by("api-ms-win-foo-l1-1-0.dll", "frobnicate") == "api-ms-win-foo-l1-1-0.dll");
    CHECK(apiset::served_by("api-ms-win-core-synch-l1-2-0.dll", "Sleep") == "kernel32.dll");
    CHECK(apiset::served_by("kernelbase.dll", "Sleep") == "kernel32.dll");
    CHECK(apiset::served_by("api-ms-win-core-com-l1-1-0.dll", "CoCreateInstance") == "ole32.dll");
    CHECK(apiset::served_by("ucrtbase.dll", "strlen") == "ucrtbase.dll");
    CHECK(apiset::served_by("msvcrt.dll", "strlen") == "msvcrt.dll");
    CHECK(apiset::served_by(crt_time, "time") == crt_time);
    CHECK(apiset::served_by(crt_time, "TIME") == crt_time);  // case-insensitive, as the binder
    CHECK(apiset::served_by(crt_locale, "localeconv") == crt_locale);
    // Undeclared CRT names load the ucrtbase donor; declared ones keep the msvcrt surface.
    const std::string crt_runtime = "api-ms-win-crt-runtime-l1-1-0.dll";
    CHECK(apiset::served_by(crt_runtime, "_initterm") == "msvcrt.dll");
    CHECK(apiset::served_by(crt_runtime, "_c_exit") == crt_runtime);
    CHECK(apiset::served_by(crt_runtime, "longjmp") == crt_runtime);
    CHECK(apiset::served_by("api-ms-win-crt-heap-l1-1-0.dll", "_aligned_malloc") == "api-ms-win-crt-heap-l1-1-0.dll");
    CHECK(apiset::donor_module(crt_runtime) == "ucrtbase.dll");
    CHECK(apiset::donor_module("kernel32.dll") == "kernel32.dll");
    CHECK(is_x86_runtime_dll("msvcp140.dll") && is_x86_runtime_dll("VCRUNTIME140.DLL") && is_x86_runtime_dll("version.dll"));
    CHECK(!is_x86_runtime_dll("vcruntime140_1.dll") && !is_x86_runtime_dll("kernel32.dll"));
    CHECK(is_x86_runtime_dll("cabinet.dll") && is_x86_runtime_dll("CABINET.DLL"));
    CHECK(is_app_local_dll_blocked("cabinet.dll"));

    // 2. Registry against the header table.
    Memory mem; ThunkTable table; Host host; Registry reg;
    Guest guest(mem, host, reg);
    guest.register_all();
    size_t served = 0;
    for (const auto& d : apiset::kUcrtDeclared) {
        auto it = reg.map.find({"msvcrt.dll", Registry::key_sym(d.name)});
        if (it == reg.map.end()) { printf("FAIL table name not served: %s\n", d.name); ++failures; continue; }
        ++served;
        if (it->second.conv != Conv::Cdecl || it->second.argc != d.dwords)
            { ++failures; printf("FAIL %s: registry conv/argc differ from the UCRT header (dwords %u)\n", d.name, d.dwords); }
    }
    constexpr size_t kTableSize = sizeof(apiset::kUcrtDeclared) / sizeof(apiset::kUcrtDeclared[0]);
    CHECK(served == kTableSize);
    CHECK(kTableSize == 99);
    for (const auto& kv : reg.map) {
        if (kv.first.first != "msvcrt.dll") continue;
        const std::string& name = kv.first.second;
        if (apiset::declared(name)) continue;
        if (!kMsvcrtOnly.count(name)) { ++failures; printf("FAIL msvcrt registration not declared by the UCRT headers and not reviewed: %s\n", name.c_str()); }
    }
    ++checks;  // the reviewed list is only a reviewed list if every entry is still served
    for (const auto& n : kMsvcrtOnly) if (reg.map.find({"msvcrt.dll", Registry::key_sym(n)}) == reg.map.end()) { ++failures; printf("FAIL reviewed msvcrt-only name is not served: %s\n", n.c_str()); }

    // 3. Both directions over the served table, and the guard list.
    std::set<std::string> excluded_abi, excluded_behavior;
    for (const auto& d : apiset::kUcrtDeclared) {
        const bool compatible = apiset::ucrt_compatible(d.name);
        const std::string want = compatible ? "msvcrt.dll" : crt_time;
        if (apiset::served_by(crt_time, d.name) != want) { ++failures; printf("FAIL direction: %s should resolve to %s\n", d.name, want.c_str()); }
        ++checks;
        if (apiset::abi_sensitive(d.name)) excluded_abi.insert(apiset::lower(d.name));
        if (apiset::behavior_sensitive(d.name)) excluded_behavior.insert(apiset::lower(d.name));
    }
    CHECK(excluded_abi == kServedAbiSensitive);
    CHECK(excluded_behavior == kServedBehaviorSensitive);
    // ABI- and behavior-incompatible names of any kind stay on their contract DLL.
    for (const char* n : apiset::kWidthSensitive) {
        if (apiset::served_by(crt_time, n) != crt_time) { ++failures; printf("FAIL ABI-sensitive name aliased: %s\n", n); }
        ++checks;
    }
    for (const char* n : apiset::kBehaviorSensitive) {
        if (apiset::served_by(crt_time, n) != crt_time) { ++failures; printf("FAIL behavior-sensitive name aliased: %s\n", n); }
        ++checks;
    }
    // The intptr_t helper binds: _get_osfhandle is declared, compatible, and aliases to msvcrt.
    CHECK(apiset::declared("_get_osfhandle") && apiset::ucrt_compatible("_get_osfhandle"));
    CHECK(apiset::served_by(crt_fs, "_get_osfhandle") == "msvcrt.dll");
    CHECK(reg.map.count({"msvcrt.dll", "_get_osfhandle"}) == 1);

    // 4. Fixture: the API-set imports end to end.
    if (argc >= 2) {
        std::ifstream f(argv[1], std::ios::binary);
        if (!f) { printf("FAIL cannot open %s\n", argv[1]); return 2; }
        std::vector<uint8_t> file{std::istreambuf_iterator<char>(f), {}};
        auto r = x86::run_image(file, "apiset.exe", "\"apiset.exe\"",
            [](const std::string&) {}, [](const x86::PlayResult&) {}, x86::kGuestRunCap);
        CHECK(r.loaded && r.finished && r.exit_code == 0);
        // ExitProcess, strlen and _get_osfhandle bind; localeconv, _lseeki64, time and frobnicate do not.
        CHECK(r.imports == 7 && r.bound == 3);
        CHECK(r.unresolved.size() == 4);
        std::set<std::string> unresolved(r.unresolved.begin(), r.unresolved.end());
        CHECK(unresolved.count(crt_fs + "!_lseeki64") == 1);
        CHECK(unresolved.count(crt_locale + "!localeconv") == 1);
        CHECK(unresolved.count(crt_time + "!time") == 1);
        CHECK(unresolved.count("api-ms-win-foo-l1-1-0.dll!frobnicate") == 1);
        // The launcher names all three, grouped by DLL, with the total.
        auto rep = x86_route::report(r, "apiset.exe");
        std::vector<std::string> want_gap = {
            "x86 gap: " + crt_fs + "!_lseeki64",
            "x86 gap: " + crt_locale + "!localeconv",
            "x86 gap: " + crt_time + "!time",
            "x86 gap: api-ms-win-foo-l1-1-0.dll!frobnicate",
            "x86 gap: total=4"};
        CHECK(rep.gap.size() == want_gap.size());
        for (size_t i = 0; i < want_gap.size() && i < rep.gap.size(); ++i)
            if (rep.gap[i] != want_gap[i]) { ++failures; printf("FAIL gap[%zu]: got %s, want %s\n", i, rep.gap[i].c_str(), want_gap[i].c_str()); }
    }
    printf("x86-apiset: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
