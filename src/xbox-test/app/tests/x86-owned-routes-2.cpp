// SPDX-License-Identifier: GPL-3.0-or-later
// Focused guest route test for the second owned-game import wave: kernel32 sync, string, path, handle and honest-refusal
// routes, user32 formatting, case mapping, rectangle, message, window and menu routes, dbghelp ImageNtHeader and
// MiniDumpWriteDump, and comdlg32 file titles and dialogs. Each route is checked for its result and last error on its
// happy path, on invalid, unwritable and truncated guest memory, and for the calling convention and slot count it is
// registered with. Routes that need a host service are driven by fake host callbacks, and each refusal is asserted as such
#include <cstdio>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <map>
#include <string>
#include <vector>
#include "../host/x86/x86_guest.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

namespace {
constexpr uint32_t kReadOnly = 0x40000, kPageEnd = 0x51000, kUnmapped = 0x90000, kImage = 0x70000, kImageEnd = 0x72000;
constexpr uint32_t kNo = 0xffffffffu;

struct Node { std::u16string name, alias; std::vector<Node> kids; };
std::u16string lower(std::u16string s) { for (auto& ch : s) if (ch >= u'A' && ch <= u'Z') ch = char16_t(ch + 32); return s; }
}  // namespace

int main() {
    set_steam_client_registry(1, "steamclient.dll");  // read by Guest at construction
    Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X); mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    mem.map(kReadOnly, 0x1000, PROT_R); mem.map(kPageEnd - 0x1000, 0x1000, PROT_R | PROT_W); mem.map(kImage, 0x2000, PROT_R | PROT_W);
    ThunkTable table; Host host; Registry reg; Guest guest(mem, host, reg); guest.cur_teb = 0x1000; guest.register_all();
    Cpu cpu(mem, table); cpu.reg[ESP] = 0x2f000; cpu.fs_base = 0x1000;
    mem.w32(cpu.fs_base + 0x24, 5);  // the running thread's id
    auto call_with = [&](bool variadic, const char* dll, const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
        auto it = reg.map.find({dll, Registry::key_sym(name)}); CHECK(it != reg.map.end());
        if (it == reg.map.end()) return 0xdeadbeefu;
        CHECK(variadic ? it->second.argc <= args.size() : it->second.argc == args.size());
        unsigned index = 0; for (uint32_t value : args) mem.w32(cpu.reg[ESP] + 4 + 4 * index++, value);
        mem.w32(cpu.fs_base + 0x34, 0);
        return it->second.fn(cpu);
    };
    auto call = [&](const char* dll, const char* name, std::initializer_list<uint32_t> args) { return call_with(false, dll, name, args); };
    auto error = [&]() { return mem.r32(cpu.fs_base + 0x34); };
    auto wide = [&](const std::u16string& s) { return guest.put_wstr(s); };
    auto narrow = [&](const std::string& s) { return guest.put_str(s); };
    // Text ending exactly at the end of the one mapped page, so the next unit is unreadable
    auto at_page_end = [&](const std::u16string& s, bool terminate) {
        const uint32_t bytes = uint32_t((s.size() + (terminate ? 1 : 0)) * 2), start = kPageEnd - bytes;
        for (size_t i = 0; i < s.size(); ++i) mem.w(start + uint32_t(i * 2), s[i], 2);
        if (terminate) mem.w(start + uint32_t(s.size() * 2), 0, 2);
        return start;
    };
    auto heap_bytes = [&](uint32_t n) { return guest.heap.alloc(n); };
    auto freed = [&](uint32_t p) { guest.heap.release(p); };

    // Calling convention and slot count of every route, against the Win32 prototypes
    {
        struct Route { const char* dll; const char* name; Conv conv; unsigned argc; };
        const Route routes[] = {
            {"kernel32.dll", "CreateMutexW", Conv::Stdcall, 3}, {"kernel32.dll", "CreateSemaphoreW", Conv::Stdcall, 4}, {"kernel32.dll", "GetNativeSystemInfo", Conv::Stdcall, 1},
            {"kernel32.dll", "GetSystemDirectoryW", Conv::Stdcall, 2}, {"kernel32.dll", "GetWindowsDirectoryW", Conv::Stdcall, 2}, {"kernel32.dll", "GlobalLock", Conv::Stdcall, 1},
            {"kernel32.dll", "GlobalUnlock", Conv::Stdcall, 1}, {"kernel32.dll", "GlobalFlags", Conv::Stdcall, 1}, {"kernel32.dll", "GetLogicalDrives", Conv::Stdcall, 0},
            {"kernel32.dll", "GetLongPathNameW", Conv::Stdcall, 3}, {"kernel32.dll", "GetShortPathNameW", Conv::Stdcall, 3}, {"kernel32.dll", "FlushInstructionCache", Conv::Stdcall, 3},
            {"kernel32.dll", "GetConsoleWindow", Conv::Stdcall, 0}, {"kernel32.dll", "lstrcpyW", Conv::Stdcall, 2}, {"kernel32.dll", "lstrcpynW", Conv::Stdcall, 3},
            {"kernel32.dll", "lstrcatW", Conv::Stdcall, 2}, {"kernel32.dll", "lstrcmpW", Conv::Stdcall, 2}, {"kernel32.dll", "lstrcmpiW", Conv::Stdcall, 2},
            {"kernel32.dll", "lstrlenW", Conv::Stdcall, 1}, {"kernel32.dll", "CancelIoEx", Conv::Stdcall, 2}, {"kernel32.dll", "GetFileInformationByHandleEx", Conv::Stdcall, 4},
            {"kernel32.dll", "GetVolumeInformationW", Conv::Stdcall, 8}, {"kernel32.dll", "DeviceIoControl", Conv::Stdcall, 8}, {"kernel32.dll", "CreateToolhelp32Snapshot", Conv::Stdcall, 2},
            {"kernel32.dll", "GetThreadContext", Conv::Stdcall, 2}, {"kernel32.dll", "SetThreadContext", Conv::Stdcall, 2}, {"kernel32.dll", "SuspendThread", Conv::Stdcall, 1},
            {"kernel32.dll", "OpenThread", Conv::Stdcall, 3}, {"kernel32.dll", "FindFirstChangeNotificationW", Conv::Stdcall, 3}, {"kernel32.dll", "FindNextChangeNotification", Conv::Stdcall, 1},
            {"kernel32.dll", "FindCloseChangeNotification", Conv::Stdcall, 1}, {"kernel32.dll", "CreateNamedPipeW", Conv::Stdcall, 8}, {"kernel32.dll", "ConnectNamedPipe", Conv::Stdcall, 2},
            {"user32.dll", "wsprintfW", Conv::Cdecl, 2}, {"user32.dll", "CharLowerBuffW", Conv::Stdcall, 2}, {"user32.dll", "CharUpperBuffW", Conv::Stdcall, 2},
            {"user32.dll", "CharLowerW", Conv::Stdcall, 1}, {"user32.dll", "CharUpperW", Conv::Stdcall, 1}, {"user32.dll", "CharNextExA", Conv::Stdcall, 3},
            {"user32.dll", "CopyRect", Conv::Stdcall, 2}, {"user32.dll", "EqualRect", Conv::Stdcall, 2}, {"user32.dll", "SetRectEmpty", Conv::Stdcall, 1},
            {"user32.dll", "RegisterWindowMessageW", Conv::Stdcall, 1}, {"user32.dll", "InvalidateRect", Conv::Stdcall, 3}, {"user32.dll", "GetWindow", Conv::Stdcall, 2},
            {"user32.dll", "GetTopWindow", Conv::Stdcall, 1}, {"user32.dll", "EnumWindows", Conv::Stdcall, 2}, {"user32.dll", "PostThreadMessageW", Conv::Stdcall, 4},
            {"user32.dll", "GetClassInfoW", Conv::Stdcall, 3}, {"user32.dll", "GetClassLongW", Conv::Stdcall, 2}, {"user32.dll", "GetSysColor", Conv::Stdcall, 1},
            {"user32.dll", "GetQueueStatus", Conv::Stdcall, 1}, {"user32.dll", "SetActiveWindow", Conv::Stdcall, 1}, {"user32.dll", "GetSystemMenu", Conv::Stdcall, 2},
            {"user32.dll", "EnableMenuItem", Conv::Stdcall, 3}, {"user32.dll", "DrawIconEx", Conv::Stdcall, 9}, {"user32.dll", "SetWindowsHookExW", Conv::Stdcall, 4},
            {"user32.dll", "UnhookWindowsHookEx", Conv::Stdcall, 1}, {"dbghelp.dll", "ImageNtHeader", Conv::Stdcall, 1}, {"dbghelp.dll", "MiniDumpWriteDump", Conv::Stdcall, 7},
            {"comdlg32.dll", "GetFileTitleW", Conv::Stdcall, 3}, {"comdlg32.dll", "GetOpenFileNameA", Conv::Stdcall, 1}, {"comdlg32.dll", "GetOpenFileNameW", Conv::Stdcall, 1},
            {"comdlg32.dll", "GetSaveFileNameA", Conv::Stdcall, 1}, {"comdlg32.dll", "GetSaveFileNameW", Conv::Stdcall, 1},
        };
        for (const Route& r : routes) {
            auto it = reg.map.find({r.dll, Registry::key_sym(r.name)}); CHECK(it != reg.map.end());
            if (it == reg.map.end()) continue;
            CHECK(it->second.conv == r.conv && it->second.argc == r.argc && it->second.name == r.name);
        }
    }

    // kernel32: wide mutexes and semaphores share the sync table with the A forms
    {
        const char* k = "kernel32.dll";
        uint32_t anon = call(k, "CreateMutexW", {0, 0, 0}); CHECK(anon != 0 && error() == 0);
        uint32_t name = wide(u"Local\\owned-mutex");
        uint32_t first = call(k, "CreateMutexW", {0, 0, name}); CHECK(first != 0 && error() == 0);
        uint32_t second = call(k, "CreateMutexW", {0, 0, name}); CHECK(second != 0 && second != first && error() == 183);
        uint32_t via_a = call(k, "CreateMutexA", {0, 0, narrow("Local\\owned-mutex")}); CHECK(via_a != 0 && error() == 183);
        uint32_t owned = call(k, "CreateMutexW", {0, 1, 0});
        CHECK(call(k, "ReleaseMutex", {owned}) == 1 && call(k, "ReleaseMutex", {owned}) == 0);  // taken by the creating thread, once
        uint32_t event = call(k, "CreateEventW", {0, 1, 0, wide(u"Local\\owned-event")}); CHECK(event != 0);
        CHECK(call(k, "CreateMutexW", {0, 0, wide(u"Local\\owned-event")}) == 0 && error() == 6);
        CHECK(call(k, "CreateMutexW", {0, 0, kUnmapped}) == 0 && error() == 998);
        CHECK(call(k, "CreateMutexW", {0, 0, at_page_end(u"unterminated", false)}) == 0 && error() == 998);
        uint32_t sem = call(k, "CreateSemaphoreW", {0, 1, 2, 0}); CHECK(sem != 0);
        const uint32_t previous = 0x7000;
        CHECK(call(k, "ReleaseSemaphore", {sem, 1, previous}) == 1 && mem.r32(previous) == 1);
        CHECK(call(k, "ReleaseSemaphore", {sem, 1, previous}) == 0);  // already at the maximum
        CHECK(call(k, "CreateSemaphoreW", {0, 3, 2, 0}) == 0 && error() == 87);
        CHECK(call(k, "CreateSemaphoreW", {0, 0, 0, 0}) == 0 && error() == 87);
        CHECK(call(k, "CreateSemaphoreW", {0, kNo, 2, 0}) == 0 && error() == 87);
        CHECK(call(k, "CreateSemaphoreW", {0, 0, 1, kUnmapped}) == 0 && error() == 998);
        uint32_t named = call(k, "CreateSemaphoreW", {0, 0, 1, wide(u"Local\\owned-sem")});
        CHECK(named != 0 && call(k, "CreateSemaphoreW", {0, 0, 1, wide(u"Local\\owned-sem")}) != 0 && error() == 183);
    }

    // kernel32: GetNativeSystemInfo is the GetSystemInfo view and never writes through a short or read-only target
    {
        const uint32_t a = 0x7000, b = 0x7100;
        call("kernel32.dll", "GetSystemInfo", {a}); CHECK(call("kernel32.dll", "GetNativeSystemInfo", {b}) == 0 && mem.read_bytes(a, 36) == mem.read_bytes(b, 36));
        CHECK(call("kernel32.dll", "GetNativeSystemInfo", {0}) == 0 && error() == 998);
        CHECK(call("kernel32.dll", "GetNativeSystemInfo", {kReadOnly}) == 0 && error() == 998);
        const uint32_t tail = kPageEnd - 20; mem.w32(tail, 0x5a5a5a5a);
        CHECK(call("kernel32.dll", "GetNativeSystemInfo", {tail}) == 0 && error() == 998 && mem.r32(tail) == 0x5a5a5a5a);
    }

    // kernel32: wide system and Windows directories widen the A route's answer and report its failure when it has none
    {
        const uint32_t out = 0x7000;
        for (const char* api : {"GetSystemDirectory", "GetWindowsDirectory"}) {
            const std::string a_name = std::string(api) + "A", w_name = std::string(api) + "W";
            CHECK(call("kernel32.dll", w_name.c_str(), {out, 260}) == call("kernel32.dll", a_name.c_str(), {0x7400, 260}));  // the same answer, whatever the host has
            const uint32_t direct = call("kernel32.dll", a_name.c_str(), {0x7400, 260});
            if (!direct) { CHECK(call("kernel32.dll", w_name.c_str(), {out, 260}) == 0 && error() == 120); break; }
        }
        // A fake native answer shows the widening, the size contract and the bad-buffer paths
        for (const char* api : {"GetSystemDirectory", "GetWindowsDirectory"}) {
            const std::string a_name = std::string(api) + "A", w_name = std::string(api) + "W", path = std::string(api) == "GetSystemDirectory" ? "C:\\Windows\\System32" : "C:\\Windows";
            reg.add("kernel32.dll", a_name, Conv::Stdcall, 2, [&, path](Cpu& c) -> uint32_t {
                const uint32_t n = uint32_t(path.size());
                if (!c.arg(0) || c.arg(1) <= n) return n + 1;
                mem.write_bytes(c.arg(0), path.c_str(), n + 1); return n; });
            const std::u16string want(path.begin(), path.end());
            mem.w(out, 0x5a5a, 2);
            CHECK(call("kernel32.dll", w_name.c_str(), {out, 260}) == path.size() && guest.wstr(out) == want);
            mem.w(out, 0x5a5a, 2);
            CHECK(call("kernel32.dll", w_name.c_str(), {out, uint32_t(path.size())}) == path.size() + 1 && mem.r(out, 2) == 0x5a5a);  // one unit short: size needed
            CHECK(call("kernel32.dll", w_name.c_str(), {out, uint32_t(path.size()) + 1}) == path.size() && guest.wstr(out) == want);
            CHECK(call("kernel32.dll", w_name.c_str(), {0, 0}) == path.size() + 1);
            CHECK(call("kernel32.dll", w_name.c_str(), {kReadOnly, 260}) == 0 && error() == 998);
            CHECK(call("kernel32.dll", w_name.c_str(), {kPageEnd - 4, 260}) == 0 && error() == 998);  // the text does not fit the page
        }
    }

    // kernel32: GlobalLock counts locks per live block; GlobalUnlock and GlobalFlags report them
    {
        const char* k = "kernel32.dll";
        uint32_t h = call(k, "GlobalAlloc", {2, 64});
        CHECK(call(k, "GlobalFlags", {h}) == 0);
        CHECK(call(k, "GlobalLock", {h}) == h && call(k, "GlobalFlags", {h}) == 1);
        CHECK(call(k, "GlobalLock", {h}) == h && call(k, "GlobalFlags", {h}) == 2);
        CHECK(call(k, "GlobalUnlock", {h}) == 1 && call(k, "GlobalFlags", {h}) == 1);
        CHECK(call(k, "GlobalUnlock", {h}) == 0 && error() == 0 && call(k, "GlobalFlags", {h}) == 0);
        CHECK(call(k, "GlobalUnlock", {h}) == 0 && error() == 158);  // not locked
        for (int i = 0; i < 300; ++i) call(k, "GlobalLock", {h});
        CHECK(call(k, "GlobalFlags", {h}) == 255);
        call(k, "GlobalFree", {h});
        CHECK(call(k, "GlobalLock", {h}) == 0 && error() == 6);
        CHECK(call(k, "GlobalUnlock", {h}) == 0 && error() == 6);
        CHECK(call(k, "GlobalFlags", {h}) == 0x8000 && error() == 6);
        // Freeing a still-locked block must clear its lock count before address reuse
        uint32_t h1 = call(k, "GlobalAlloc", {2, 64});
        CHECK(call(k, "GlobalLock", {h1}) == h1 && call(k, "GlobalFlags", {h1}) == 1);
        call(k, "GlobalFree", {h1});
        uint32_t h2 = call(k, "GlobalAlloc", {2, 64});
        CHECK(h2 == h1 && call(k, "GlobalFlags", {h2}) == 0);
        call(k, "GlobalFree", {h2});
        CHECK(call(k, "GlobalLock", {0x1234}) == 0 && error() == 6);
        CHECK(call(k, "GlobalLock", {0}) == 0 && error() == 6);
    }

    // kernel32: logical drives come from the host drive types and fail loudly without an answering host
    {
        CHECK(call("kernel32.dll", "GetLogicalDrives", {}) == 0 && error() == 120);
        host.file_call = [&](Host::FileCall& q) {
            q.succeeded = q.kind == Host::FileCall::Kind::DriveTypeW;
            if (!q.succeeded) return;
            const char16_t letter = q.path_w.empty() ? u'?' : q.path_w[0];
            q.value = letter == u'A' ? 2 : letter == u'C' ? 3 : letter == u'D' ? 5 : letter == u'E' ? 0 : 1;
        };
        CHECK(call("kernel32.dll", "GetLogicalDrives", {}) == (1u | 4u | 8u) && error() == 0);
        host.file_call = [](Host::FileCall& q) { q.succeeded = false; q.error = 5; };
        CHECK(call("kernel32.dll", "GetLogicalDrives", {}) == 0 && error() == 120);
        host.file_call = [](Host::FileCall& q) { q.succeeded = q.kind == Host::FileCall::Kind::DriveTypeW; q.value = 1; };
        CHECK(call("kernel32.dll", "GetLogicalDrives", {}) == 0 && error() == 0);
        host.file_call = nullptr;
    }

    // kernel32: long and short path names resolve component by component through the host find service
    {
        const char* k = "kernel32.dll";
        const Node game{u"My Game", u"MYGAME~1", {{u"a.exe", u"", {}}, {u"readme.txt", u"README~1.TXT", {}}}};
        const Node c_drive{u"C:", u"", {{u"Program Files", u"PROGRA~1", {game}}, {u"Windows", u"", {}}}};
        const Node share{u"", u"", {{u"Data", u"DATA~1", {}}}};
        int finds = 0, closes = 0, drives = 0;
        auto lookup = [&](const std::u16string& path) -> const Node* {
            const Node* node = nullptr; std::u16string rest;
            if (lower(path).compare(0, 3, u"c:\\") == 0) { node = &c_drive; rest = path.substr(3); }
            else if (lower(path).compare(0, 12, u"\\\\srv\\share\\") == 0) { node = &share; rest = path.substr(12); }
            else return nullptr;
            std::vector<const Node*> stack{node};
            for (size_t i = 0; i <= rest.size();) {
                size_t end = rest.find(u'\\', i); if (end == std::u16string::npos) end = rest.size();
                const std::u16string part = lower(rest.substr(i, end - i)); i = end + 1;
                if (part.empty() || part == u".") continue;
                if (part == u"..") { if (stack.size() > 1) stack.pop_back(); continue; }
                const Node* next = nullptr;
                for (const Node& kid : stack.back()->kids) if (lower(kid.name) == part || (!kid.alias.empty() && lower(kid.alias) == part)) next = &kid;
                if (!next) return nullptr;
                stack.push_back(next);
            }
            return stack.back();
        };
        host.file_call = [&](Host::FileCall& q) {
            q.succeeded = false;
            if (q.kind == Host::FileCall::Kind::DriveTypeW) { ++drives; q.succeeded = true; q.value = lower(q.path_w).compare(0, 1, u"c") == 0 ? 3 : 1; }
            else if (q.kind == Host::FileCall::Kind::FindFirstW) {
                ++finds; const Node* node = lookup(q.path_w);
                if (!node) { q.error = 2; return; }
                q.succeeded = true; q.value = 500 + uint64_t(finds); q.data.assign(592, 0);
                for (size_t i = 0; i < node->name.size(); ++i) { q.data[44 + i * 2] = uint8_t(node->name[i]); q.data[45 + i * 2] = uint8_t(node->name[i] >> 8); }
                for (size_t i = 0; i < node->alias.size(); ++i) { q.data[564 + i * 2] = uint8_t(node->alias[i]); q.data[565 + i * 2] = uint8_t(node->alias[i] >> 8); }
            } else if (q.kind == Host::FileCall::Kind::FindClose) { ++closes; q.succeeded = true; }
        };
        const uint32_t out = 0x8000;
        auto long_of = [&](const std::u16string& in) { return call(k, "GetLongPathNameW", {wide(in), out, 260}); };
        auto short_of = [&](const std::u16string& in) { return call(k, "GetShortPathNameW", {wide(in), out, 260}); };
        auto resolves = [&](bool short_form, const std::u16string& in, const std::u16string& want) {
            const uint32_t n = short_form ? short_of(in) : long_of(in);
            CHECK(n == want.size() && guest.wstr(out) == want);
        };
        const std::u16string long_path = u"C:\\Program Files\\My Game\\a.exe", short_path = u"C:\\PROGRA~1\\MYGAME~1\\a.exe";
        resolves(false, u"C:\\PROGRA~1\\MYGAME~1\\A.EXE", long_path);
        CHECK(closes == finds && finds == 3);  // every find handle is closed
        resolves(true, long_path, short_path);  // a.exe has no alias, so it stays
        resolves(false, u"c:/progra~1/mygame~1/README~1.TXT", u"c:\\Program Files\\My Game\\readme.txt");
        resolves(true, u"C:\\Program Files\\My Game\\readme.txt", u"C:\\PROGRA~1\\MYGAME~1\\README~1.TXT");
        resolves(false, u"C:\\PROGRA~1\\", u"C:\\Program Files\\");  // the trailing separator stays
        resolves(false, u"C:\\", u"C:\\"); CHECK(drives > 0);
        resolves(false, u"C:\\Windows\\..\\PROGRA~1", u"C:\\Windows\\..\\Program Files");  // dot segments are kept as written
        resolves(false, u"\\\\srv\\share\\DATA~1", u"\\\\srv\\share\\Data");
        CHECK(long_of(u"C:\\Nope") == 0 && error() == 2);
        {
            std::vector<std::u16string> seen;
            auto prev = host.file_call;
            host.file_call = [&](Host::FileCall& q) { if (q.kind == Host::FileCall::Kind::FindFirstW) seen.push_back(q.path_w); prev(q); };
            CHECK(long_of(u"C:foo") == 0 && error() == 2 && !seen.empty() && seen.back() == u"C:foo");
            host.file_call = prev;
        }
        CHECK(long_of(u"Z:\\Anything") == 0 && error() == 3);
        CHECK(long_of(u"C:\\a*") == 0 && error() == 123 && long_of(u"C:\\a?b") == 0 && error() == 123);
        CHECK(long_of(u"") == 0 && error() == 3);
        CHECK(long_of(u"\\\\?\\C:\\Windows") == 0 && error() == 50);
        CHECK(call(k, "GetLongPathNameW", {0, out, 260}) == 0 && error() == 87);
        CHECK(call(k, "GetLongPathNameW", {kUnmapped, out, 260}) == 0 && error() == 998);
        // Buffer contract: the size with the terminator when it does not fit, the length when it does
        mem.w(out, 0x5a5a, 2);
        CHECK(call(k, "GetLongPathNameW", {wide(u"C:\\PROGRA~1"), out, 15}) == 17 && mem.r(out, 2) == 0x5a5a);  // 16 characters need 17
        CHECK(call(k, "GetLongPathNameW", {wide(u"C:\\PROGRA~1"), out, 16}) == 17 && mem.r(out, 2) == 0x5a5a);
        CHECK(call(k, "GetLongPathNameW", {wide(u"C:\\PROGRA~1"), out, 17}) == 16 && guest.wstr(out) == u"C:\\Program Files");
        CHECK(call(k, "GetLongPathNameW", {wide(u"C:\\PROGRA~1"), 0, 0}) == 17);
        CHECK(call(k, "GetLongPathNameW", {wide(u"C:\\PROGRA~1"), kReadOnly, 260}) == 0 && error() == 998);
        CHECK(call(k, "GetShortPathNameW", {at_page_end(u"C:\\Windows", false), out, 260}) == 0 && error() == 998);
        host.file_call = nullptr;
        CHECK(long_of(u"C:\\Windows") == 0 && error() == 120);
    }

    // kernel32: FlushInstructionCache drops translations for the range of this process and refuses another process
    {
        uint32_t flushed_base = 1, flushed_size = 1, flushes = 0;
        guest.invalidate_dbt = [&](uint32_t base, uint32_t size) { flushed_base = base; flushed_size = size; ++flushes; };
        const char* k = "kernel32.dll";
        CHECK(call(k, "FlushInstructionCache", {kNo, 0x401000, 0x200}) == 1 && flushed_base == 0x401000 && flushed_size == 0x200 && flushes == 1);
        CHECK(call(k, "FlushInstructionCache", {kNo, 0, 0}) == 1 && flushed_base == 0 && flushed_size == 0);  // a whole-cache flush
        const uint32_t own = call(k, "OpenProcess", {0x1f0fff, 0, Guest::process_id}); CHECK(own != 0);
        CHECK(call(k, "FlushInstructionCache", {own, 0x1000, 4}) == 1);
        flushes = 0;
        CHECK(call(k, "FlushInstructionCache", {0x1234, 0x1000, 4}) == 0 && error() == 6 && flushes == 0);
        CHECK(call(k, "FlushInstructionCache", {kNo, 0xfffff000u, 0x2000}) == 0 && error() == 998 && flushes == 0);
        CHECK(call(k, "FlushInstructionCache", {kNo, 0xfffff000u, 0x1000}) == 1);  // ends exactly at 4 GiB
        guest.invalidate_dbt = nullptr;
        CHECK(call(k, "FlushInstructionCache", {kNo, 0x1000, 4}) == 1);  // no translator attached: nothing to drop
        CHECK(call(k, "GetConsoleWindow", {}) == 0);
    }

    // kernel32: lstrlenW, lstrcpyW, lstrcpynW and lstrcatW on valid, overlapping, unterminated and read-only text
    {
        const char* k = "kernel32.dll";
        const uint32_t buf = 0x8000;
        CHECK(call(k, "lstrlenW", {wide(u"hello")}) == 5 && call(k, "lstrlenW", {wide(u"")}) == 0 && call(k, "lstrlenW", {0}) == 0);
        CHECK(call(k, "lstrlenW", {kUnmapped}) == 0 && error() == 998);
        CHECK(call(k, "lstrlenW", {at_page_end(u"unterminated", false)}) == 0 && error() == 998);
        CHECK(call(k, "lstrlenW", {at_page_end(u"tail", true)}) == 4);
        CHECK(call(k, "lstrcpyW", {buf, wide(u"copy me")}) == buf && guest.wstr(buf) == u"copy me");
        CHECK(call(k, "lstrcpyW", {buf + 2, buf}) == buf + 2 && guest.wstr(buf) == u"ccopy me");  // overlapping, source read first
        CHECK(call(k, "lstrcpyW", {0, buf}) == 0 && error() == 87 && call(k, "lstrcpyW", {buf, 0}) == 0 && error() == 87);
        CHECK(call(k, "lstrcpyW", {kReadOnly, wide(u"x")}) == 0 && error() == 998);
        CHECK(call(k, "lstrcpyW", {buf, kUnmapped}) == 0 && error() == 998);
        mem.w(kPageEnd - 2, 0x5a5a, 2);
        CHECK(call(k, "lstrcpyW", {kPageEnd - 4, wide(u"ab")}) == 0 && error() == 998 && mem.r(kPageEnd - 2, 2) == 0x5a5a);  // would need 6 bytes: nothing is written
        CHECK(call(k, "lstrcpyW", {kPageEnd - 6, wide(u"ab")}) == kPageEnd - 6 && guest.wstr(kPageEnd - 6) == u"ab");
        const uint32_t src = wide(u"abcdef");
        CHECK(call(k, "lstrcpynW", {buf, src, 4}) == buf && guest.wstr(buf) == u"abc");
        CHECK(call(k, "lstrcpynW", {buf, src, 1}) == buf && guest.wstr(buf) == u"");
        mem.w(buf, 0x5a5a, 2);
        CHECK(call(k, "lstrcpynW", {buf, src, 0}) == buf && mem.r(buf, 2) == 0x5a5a);  // a zero count writes nothing
        CHECK(call(k, "lstrcpynW", {buf, src, 100}) == buf && guest.wstr(buf) == u"abcdef");
        CHECK(call(k, "lstrcpynW", {buf, src, 7}) == buf && guest.wstr(buf) == u"abcdef");
        CHECK(call(k, "lstrcpynW", {buf, src, kNo}) == buf && guest.wstr(buf) == u"abcdef");  // the count is unsigned
        CHECK(call(k, "lstrcpynW", {buf, at_page_end(u"abcdefgh", false), 4}) == buf && guest.wstr(buf) == u"abc");  // only count - 1 units are read
        CHECK(call(k, "lstrcpynW", {buf, at_page_end(u"ab", false), 100}) == 0 && error() == 998);
        CHECK(call(k, "lstrcpynW", {0, src, 4}) == 0 && error() == 87 && call(k, "lstrcpynW", {buf, 0, 4}) == 0 && error() == 87);
        CHECK(call(k, "lstrcpynW", {kReadOnly, src, 4}) == 0 && error() == 998);
        call(k, "lstrcpyW", {buf, wide(u"foo")});
        CHECK(call(k, "lstrcatW", {buf, wide(u"bar")}) == buf && guest.wstr(buf) == u"foobar");
        CHECK(call(k, "lstrcatW", {buf, wide(u"")}) == buf && guest.wstr(buf) == u"foobar");
        CHECK(call(k, "lstrcatW", {0, src}) == 0 && error() == 87 && call(k, "lstrcatW", {buf, 0}) == 0 && error() == 87);
        CHECK(call(k, "lstrcatW", {buf, kUnmapped}) == 0 && error() == 998);
        CHECK(call(k, "lstrcatW", {at_page_end(u"nul-free", false), src}) == 0 && error() == 998);  // the destination has no end
        call(k, "lstrcpyW", {kPageEnd - 8, wide(u"abc")});
        CHECK(call(k, "lstrcatW", {kPageEnd - 8, wide(u"xy")}) == 0 && error() == 998 && guest.wstr(kPageEnd - 8) == u"abc");  // no room: no partial write
        CHECK(call(k, "lstrcatW", {kReadOnly, src}) == 0 && error() == 998);
    }

    // kernel32: lstrcmpW and lstrcmpiW, ordinal without a host NLS, the host's answer with one
    {
        const char* k = "kernel32.dll";
        CHECK(call(k, "lstrcmpW", {wide(u"abc"), wide(u"abc")}) == 0);
        CHECK(call(k, "lstrcmpW", {wide(u"abc"), wide(u"abd")}) == kNo && call(k, "lstrcmpW", {wide(u"abd"), wide(u"abc")}) == 1);
        CHECK(call(k, "lstrcmpW", {wide(u"ab"), wide(u"abc")}) == kNo && call(k, "lstrcmpW", {wide(u""), wide(u"")}) == 0);
        CHECK(call(k, "lstrcmpW", {wide(u"ABC"), wide(u"abc")}) == kNo);  // case matters, upper case sorts first
        CHECK(call(k, "lstrcmpiW", {wide(u"ABC"), wide(u"abc")}) == 0 && call(k, "lstrcmpiW", {wide(u"abc"), wide(u"abd")}) == kNo);
        CHECK(call(k, "lstrcmpiW", {wide(u"\u00c9cole"), wide(u"\u00e9COLE")}) == 0);
        CHECK(call(k, "lstrcmpiW", {wide(u"\u0416"), wide(u"\u0436")}) == 0 && call(k, "lstrcmpiW", {wide(u"\u0391"), wide(u"\u03b1")}) == 0);
        CHECK(call(k, "lstrcmpW", {0, 0}) == 0 && call(k, "lstrcmpW", {0, wide(u"a")}) == kNo && call(k, "lstrcmpW", {wide(u"a"), 0}) == 1);
        CHECK(call(k, "lstrcmpiW", {0, 0}) == 0 && call(k, "lstrcmpiW", {0, wide(u"a")}) == kNo && call(k, "lstrcmpiW", {wide(u"a"), 0}) == 1);
        CHECK(call(k, "lstrcmpW", {kUnmapped, wide(u"a")}) == 0 && error() == 998);
        CHECK(call(k, "lstrcmpiW", {wide(u"a"), at_page_end(u"zz", false)}) == 0 && error() == 998);
        CHECK(call(k, "lstrcmpW", {wide(u"a"), wide(u"b")}) == kNo && error() == 0);  // the failed host lookup leaves no error behind
        uint32_t locale = 0, flags = 0; int32_t length = 0; uint32_t answer = 3;
        host.nls_call = [&](const Host::NlsRequest& q) {
            Host::NlsResponse r{};
            if (q.operation == Host::NlsOperation::CompareStringW) { locale = q.locale; flags = q.flags; length = q.input_length; r.result = answer; }
            return r;
        };
        CHECK(call(k, "lstrcmpW", {wide(u"a"), wide(u"a")}) == 1 && locale == 0x400 && flags == 0 && length == -1);  // the host says GREATER
        answer = 1; CHECK(call(k, "lstrcmpiW", {wide(u"b"), wide(u"a")}) == kNo && flags == 1);  // NORM_IGNORECASE
        answer = 2; CHECK(call(k, "lstrcmpW", {wide(u"x"), wide(u"y")}) == 0);
        answer = 0; CHECK(call(k, "lstrcmpW", {wide(u"x"), wide(u"y")}) == kNo);  // a host that fails falls back to ordinal
        host.nls_call = nullptr;
    }

    // kernel32: CancelIoEx finds nothing to cancel on a valid handle; GetFileInformationByHandleEx answers FileStandardInfo
    {
        const char* k = "kernel32.dll";
        const uint32_t file = 0x55000001u; guest.file_handles[file] = 77;
        CHECK(call(k, "CancelIoEx", {file, 0}) == 0 && error() == 1168 && call(k, "CancelIoEx", {Host::H_STDOUT, 0x7000}) == 0 && error() == 1168);
        CHECK(call(k, "CancelIoEx", {0x6666, 0}) == 0 && error() == 6);
        const uint32_t info = 0x7000; mem.write_bytes(info, std::string(32, '\x5a').c_str(), 32);
        uint64_t seen_handle = 0; bool succeed = true;
        host.file_call = [&](Host::FileCall& q) {
            q.succeeded = succeed && q.kind == Host::FileCall::Kind::Size; seen_handle = q.handle;
            if (q.succeeded) { q.value = 0x00001234; q.args[1] = 1; } else q.error = 5; };
        CHECK(call(k, "GetFileInformationByHandleEx", {file, 1, info, 24}) == 1 && seen_handle == 77);
        CHECK(mem.r32(info) == 0x2000 && mem.r32(info + 4) == 1 && mem.r32(info + 8) == 0x1234 && mem.r32(info + 12) == 1);  // 0x100001234 bytes, whole 4 KiB clusters
        CHECK(mem.r32(info + 16) == 1 && mem.r8(info + 20) == 0 && mem.r8(info + 21) == 0 && mem.r8(info + 24) == 0x5a);  // one link, not deleted, not a directory, tail untouched
        CHECK(call(k, "GetFileInformationByHandleEx", {file, 1, info, 23}) == 0 && error() == 24);
        CHECK(call(k, "GetFileInformationByHandleEx", {file, 1, kReadOnly, 24}) == 0 && error() == 998);
        CHECK(call(k, "GetFileInformationByHandleEx", {file, 1, kPageEnd - 12, 24}) == 0 && error() == 998);
        CHECK(call(k, "GetFileInformationByHandleEx", {0x6666, 1, info, 24}) == 0 && error() == 6);
        CHECK(call(k, "GetFileInformationByHandleEx", {Host::H_STDOUT, 1, info, 24}) == 0 && error() == 1);
        for (uint32_t bad : {3u, 4u, 5u, 6u, 21u, 22u, 23u, 0x100u}) CHECK(call(k, "GetFileInformationByHandleEx", {file, bad, info, 64}) == 0 && error() == 87);
        for (uint32_t other : {0u, 2u, 7u, 8u, 9u, 18u}) CHECK(call(k, "GetFileInformationByHandleEx", {file, other, info, 64}) == 0 && error() == 50);
        succeed = false;
        CHECK(call(k, "GetFileInformationByHandleEx", {file, 1, info, 24}) == 0 && error() == 5);
        host.file_call = nullptr;
        CHECK(call(k, "GetFileInformationByHandleEx", {file, 1, info, 24}) == 0 && error() == 120);
    }

    // kernel32: GetVolumeInformationW validates its arguments and the root, then answers one fixed NTFS volume
    {
        const char* k = "kernel32.dll";
        const uint32_t label = 0x7000, serial = 0x7200, comp = 0x7204, vflags = 0x7208, fs = 0x7300;
        mem.w32(serial, 0x11111111);
        host.file_call = [](Host::FileCall& q) { q.succeeded = q.kind == Host::FileCall::Kind::DriveTypeW; q.value = q.path_w == u"C:\\" ? 3 : 1; };
        mem.w(label, 0x41, 2);
        CHECK(call(k, "GetVolumeInformationW", {wide(u"C:\\"), label, 32, serial, comp, vflags, fs, 32}) == 1 && error() == 0);
        CHECK(mem.r(label, 2) == 0 && mem.r32(serial) == 0x12345678u && mem.r32(comp) == 255 && mem.r32(vflags) == 0x00CF00FFu);
        CHECK(mem.r(fs, 2) == 'N' && mem.r(fs + 2, 2) == 'T' && mem.r(fs + 4, 2) == 'F' && mem.r(fs + 6, 2) == 'S' && mem.r(fs + 8, 2) == 0);
        CHECK(call(k, "GetVolumeInformationW", {wide(u"C:\\"), 0, 0, 0, 0, 0, fs, 4}) == 0 && error() == 24);  // "NTFS" and its NUL need 5
        CHECK(call(k, "GetVolumeInformationW", {wide(u"C:\\"), 0, 0, 0, 0, 0, fs, 5}) == 1 && mem.r(fs + 8, 2) == 0);
        CHECK(call(k, "GetVolumeInformationW", {wide(u"Z:\\"), 0, 0, 0, 0, 0, 0, 0}) == 0 && error() == 3);
        CHECK(call(k, "GetVolumeInformationW", {wide(u"C:"), 0, 0, 0, 0, 0, 0, 0}) == 0 && error() == 123);
        CHECK(call(k, "GetVolumeInformationW", {wide(u""), 0, 0, 0, 0, 0, 0, 0}) == 0 && error() == 123);
        CHECK(call(k, "GetVolumeInformationW", {0, 0, 0, 0, 0, 0, 0, 0}) == 1 && error() == 0);  // the current volume exists
        CHECK(call(k, "GetVolumeInformationW", {kUnmapped, 0, 0, 0, 0, 0, 0, 0}) == 0 && error() == 998);
        CHECK(call(k, "GetVolumeInformationW", {wide(u"C:\\"), kReadOnly, 4, 0, 0, 0, 0, 0}) == 0 && error() == 998);
        CHECK(call(k, "GetVolumeInformationW", {wide(u"C:\\"), 0, 0, kReadOnly, 0, 0, 0, 0}) == 0 && error() == 998);
        CHECK(call(k, "GetVolumeInformationW", {wide(u"C:\\"), 0, 0, 0, 0, 0, kPageEnd - 8, 16}) == 0 && error() == 998);  // 32 bytes do not fit
        CHECK(call(k, "GetVolumeInformationW", {wide(u"C:\\"), label, 0x7fffffffu, 0, 0, 0, 0, 0}) == 0 && error() == 998);  // the byte count does not wrap at 32 bits
        host.file_call = nullptr;
        CHECK(call(k, "GetVolumeInformationW", {wide(u"C:\\"), 0, 0, 0, 0, 0, 0, 0}) == 0 && error() == 120);
    }

    // kernel32: operations that need a driver, debugger, watcher or pipe server are refused with the error Windows gives
    {
        const char* k = "kernel32.dll";
        const uint32_t file = 0x55000002u; guest.file_handles[file] = 5;
        const uint32_t returned = 0x7000; mem.w32(returned, 0xdead);
        CHECK(call(k, "DeviceIoControl", {file, 0x9c40, 0, 0, 0, 0, returned, 0}) == 0 && error() == 50 && mem.r32(returned) == 0);
        CHECK(call(k, "DeviceIoControl", {file, 0x9c40, 0, 0, 0, 0, 0, 0}) == 0 && error() == 50);
        CHECK(call(k, "DeviceIoControl", {0x6666, 0x9c40, 0, 0, 0, 0, returned, 0}) == 0 && error() == 6);
        CHECK(call(k, "DeviceIoControl", {file, 0x9c40, 0, 0, 0, 0, kReadOnly, 0}) == 0 && error() == 998);
        // Only the process list exists. A heap, thread or module list alone is still unsupported.
        for (uint32_t flags : {1u, 4u, 8u, 0xdu, 0x80000008u}) CHECK(call(k, "CreateToolhelp32Snapshot", {flags, 0}) == kNo && error() == 50);
        for (uint32_t flags : {2u, 0xfu, 0x80000002u}) {
            const uint32_t snap = call(k, "CreateToolhelp32Snapshot", {flags, 0});
            CHECK(snap >= 0x79000000u && snap != kNo && error() == 0 && call(k, "CloseHandle", {snap}) == 1);
        }
        CHECK(call(k, "CreateToolhelp32Snapshot", {0, 0}) == kNo && error() == 87 && call(k, "CreateToolhelp32Snapshot", {0x100, 0}) == kNo && error() == 87);
        guest.thread_ids[0x7001] = 42; guest.host.known_thread_ids.insert(77);
        for (uint32_t good : {0xfffffffeu, 0x7001u}) {
            CHECK(call(k, "GetThreadContext", {good, 0x7000}) == 0 && error() == 5 && call(k, "SetThreadContext", {good, 0x7000}) == 0 && error() == 5);
            CHECK(call(k, "SuspendThread", {good}) == kNo && error() == 5);
        }
        CHECK(call(k, "GetThreadContext", {0x6666, 0x7000}) == 0 && error() == 6 && call(k, "SetThreadContext", {0x6666, 0x7000}) == 0 && error() == 6);
        CHECK(call(k, "SuspendThread", {0x6666}) == kNo && error() == 6);
        CHECK(call(k, "OpenThread", {0x1fffff, 0, 5}) == 0 && error() == 5 && call(k, "OpenThread", {0x1fffff, 0, 42}) == 0 && error() == 5);
        CHECK(call(k, "OpenThread", {0x1fffff, 0, 77}) == 0 && error() == 5);
        CHECK(call(k, "OpenThread", {0x1fffff, 0, 0}) == 0 && error() == 87 && call(k, "OpenThread", {0x1fffff, 0, 9999}) == 0 && error() == 87);
        const uint32_t dir = wide(u"C:\\save");
        CHECK(call(k, "FindFirstChangeNotificationW", {dir, 1, 0x17f}) == kNo && error() == 50);
        CHECK(call(k, "FindFirstChangeNotificationW", {dir, 0, 0}) == kNo && error() == 87 && call(k, "FindFirstChangeNotificationW", {dir, 0, 0x200}) == kNo && error() == 87);
        CHECK(call(k, "FindFirstChangeNotificationW", {0, 0, 1}) == kNo && error() == 87 && call(k, "FindFirstChangeNotificationW", {kUnmapped, 0, 1}) == kNo && error() == 998);
        CHECK(call(k, "FindNextChangeNotification", {0x6666}) == 0 && error() == 50 && call(k, "FindCloseChangeNotification", {0x6666}) == 0 && error() == 50);
        const uint32_t pipe = wide(u"\\\\.\\PIPE\\game");
        CHECK(call(k, "CreateNamedPipeW", {pipe, 3, 0, 1, 512, 512, 0, 0}) == kNo && error() == 50);
        CHECK(call(k, "CreateNamedPipeW", {wide(u"C:\\x"), 3, 0, 1, 512, 512, 0, 0}) == kNo && error() == 123);
        CHECK(call(k, "CreateNamedPipeW", {wide(u"\\\\.\\pipe\\"), 3, 0, 1, 512, 512, 0, 0}) == kNo && error() == 123);
        CHECK(call(k, "CreateNamedPipeW", {0, 3, 0, 1, 512, 512, 0, 0}) == kNo && error() == 87 && call(k, "CreateNamedPipeW", {kUnmapped, 3, 0, 1, 512, 512, 0, 0}) == kNo && error() == 998);
        CHECK(call(k, "ConnectNamedPipe", {file, 0}) == 0 && error() == 1 && call(k, "ConnectNamedPipe", {0x6666, 0}) == 0 && error() == 6);
    }

    // user32: wsprintfW is cdecl, wide by default, limited to 1023 units, and checked on every pointer
    {
        const char* u = "user32.dll";
        const uint32_t buf = heap_bytes(2200);
        auto out = [&]() { return guest.wstr(buf); };
        // Runs wsprintfW as the guest would: the destination and format first, the variadic arguments on the stack after them
        auto fmt = [&](const char16_t* text, const std::vector<uint32_t>& rest) -> uint32_t {
            auto it = reg.map.find({u, Registry::key_sym("wsprintfW")}); CHECK(it != reg.map.end() && it->second.conv == Conv::Cdecl);
            if (it == reg.map.end()) return 0xdeadbeefu;
            CHECK(it->second.argc <= 2 + rest.size());
            mem.w32(cpu.reg[ESP] + 4, buf); mem.w32(cpu.reg[ESP] + 8, wide(text));
            for (size_t i = 0; i < rest.size(); ++i) mem.w32(cpu.reg[ESP] + 12 + 4 * uint32_t(i), rest[i]);
            mem.w32(cpu.fs_base + 0x34, 0);
            return it->second.fn(cpu);
        };
        auto expect = [&](const char16_t* text, const std::vector<uint32_t>& rest, const std::u16string& want) {
            const uint32_t n = fmt(text, rest);
            CHECK(n == want.size() && out() == want);
            if (n != want.size() || out() != want) std::printf("  format %zu units, wanted %zu\n", size_t(n), want.size());
        };
        expect(u"plain", {}, u"plain");
        expect(u"%d|%5d|%-5d|%05d", {uint32_t(-42), 42, 42, 42}, u"-42|   42|42   |00042");
        expect(u"%x|%X|%#x|%u", {255, 255, 255, kNo}, u"ff|FF|0xff|4294967295");
        expect(u"%s|%S|%hs|%ls", {wide(u"wide"), narrow("ansi"), narrow("ansi2"), wide(u"wide2")}, u"wide|ansi|ansi2|wide2");
        expect(u"%c%C%hc%lc", {'A', 'B', 'C', 'D'}, u"ABCD");
        expect(u"%.3s|%6s|%-6s|", {wide(u"abcdef"), wide(u"ab"), wide(u"cd")}, u"abc|    ab|cd    |");
        expect(u"%I64d", {0, 1}, u"4294967296");
        expect(u"%lld|%hd", {0xfffffffeu, 0xffffffffu, 0x12345}, u"-2|9029");
        expect(u"%hd", {0x12345}, u"9029");
        expect(u"%p", {0xabc}, u"00000ABC");
        expect(u"100%%", {}, u"100%");
        expect(u"a%fb%d", {7}, u"ab7");  // an unsupported type consumes no argument
        expect(u"[%s]", {0}, u"[]");
        expect(u"\u00e9\u0416", {}, u"\u00e9\u0416");
        expect(u"%S", {narrow("caf\xe9")}, u"caf\u00e9");  // ANSI text widens one byte per unit without a host NLS
        CHECK(fmt(u"a%cb", {0}) == 3 && mem.r(buf + 2, 2) == 0 && mem.r(buf + 4, 2) == u'b');
        host.nls_call = [](const Host::NlsRequest& q) {
            Host::NlsResponse r{};
            if (q.operation != Host::NlsOperation::MultiByteToWideChar) return r;
            r.result = uint32_t(q.input.size());
            if (!q.output_null) for (uint8_t b : q.input) { r.output.push_back(b == 0x80 ? 0xAC : b); r.output.push_back(b == 0x80 ? 0x20 : 0); }
            return r;
        };
        CHECK(fmt(u"%S", {narrow("a\x80")}) == 2 && out() == u"a\u20ac");  // the host code page decides
        host.nls_call = nullptr;
        const std::u16string longer(2000, u'x');
        CHECK(fmt(u"%s", {wide(longer)}) == 1023 && guest.wstr(buf).size() == 1023 && mem.r(buf + 1023 * 2, 2) == 0);
        CHECK(fmt(u"%s%s", {wide(std::u16string(1000, u'y')), wide(std::u16string(100, u'z'))}) == 1023);
        CHECK(call_with(true, u, "wsprintfW", {0, wide(u"x")}) == 0 && error() == 87);
        CHECK(call_with(true, u, "wsprintfW", {buf, 0}) == 0 && error() == 87);
        CHECK(call_with(true, u, "wsprintfW", {buf, kUnmapped}) == 0 && error() == 87);
        CHECK(call_with(true, u, "wsprintfW", {buf, at_page_end(u"%d", false)}) == 0 && error() == 87);
        CHECK(call_with(true, u, "wsprintfW", {kReadOnly, wide(u"hi")}) == 0 && error() == 87 && mem.r(kReadOnly, 2) == 0);
        CHECK(call_with(true, u, "wsprintfW", {kPageEnd - 4, wide(u"abc")}) == 0 && error() == 87);  // the terminator would not fit
        CHECK(call_with(true, u, "wsprintfW", {buf, wide(u"%s"), kUnmapped}) == 0 && error() == 998);
        CHECK(call_with(true, u, "wsprintfW", {buf, wide(u"%S"), kUnmapped}) == 0 && error() == 998);
        CHECK(call_with(true, u, "wsprintfW", {buf, wide(u"%s"), at_page_end(u"no end", false)}) == 0 && error() == 998);  // a string that runs off the mapping
        CHECK(call_with(true, u, "wsprintfW", {buf, wide(u"%ws %wc"), wide(u"ok"), uint32_t('!')}) == 4 && guest.wstr(buf) == u"ok !");
        mem.write_bytes(kPageEnd - 6, "xxxxxx", 6);
        CHECK(call_with(true, u, "wsprintfW", {buf, wide(u"%hs"), kPageEnd - 6}) == 0 && error() == 998);  // ANSI text with no terminator before the page end
        freed(buf);
    }

    // user32: CharLowerBuffW and CharUpperBuffW map in place, CharLowerW and CharUpperW map a character or a string
    {
        const char* u = "user32.dll";
        const uint32_t buf = heap_bytes(12000);
        mem.write_bytes(buf, "\0", 1);
        auto put = [&](const std::u16string& s) { for (size_t i = 0; i <= s.size(); ++i) mem.w(buf + uint32_t(i * 2), i < s.size() ? s[i] : 0, 2); };
        const std::u16string mixed = u"Hello \u00c0\u00c9\u00d7 \u03a3\u0416\u0130 \u0178z";
        const uint32_t n_mixed = uint32_t(mixed.size());
        put(mixed);
        const std::u16string low = u"hello \u00e0\u00e9\u00d7 \u03c3\u0436\u0130 \u00ffz", up = u"HELLO \u00c0\u00c9\u00d7 \u03a3\u0416\u0130 \u0178Z";
        CHECK(call(u, "CharLowerBuffW", {buf, n_mixed}) == n_mixed && guest.wstr(buf) == low);
        put(mixed);
        CHECK(call(u, "CharUpperBuffW", {buf, n_mixed}) == n_mixed && guest.wstr(buf) == up);
        put(u"ABCDEF"); CHECK(call(u, "CharLowerBuffW", {buf, 3}) == 3 && guest.wstr(buf) == u"abcDEF");  // only `count` units
        put(u"abc"); CHECK(call(u, "CharUpperBuffW", {buf, 0}) == 0 && guest.wstr(buf) == u"abc");
        CHECK(call(u, "CharUpperBuffW", {0, 3}) == 0);
        CHECK(call(u, "CharUpperBuffW", {kReadOnly, 3}) == 0 && error() == 998 && call(u, "CharLowerBuffW", {kPageEnd - 4, 3}) == 0 && error() == 998);
        for (uint32_t i = 0; i < 5000; ++i) mem.w(buf + i * 2, u'a' + (i % 26), 2);
        CHECK(call(u, "CharUpperBuffW", {buf, 5000}) == 5000 && mem.r(buf, 2) == u'A' && mem.r(buf + 4095 * 2, 2) == u'A' + (4095 % 26) && mem.r(buf + 4096 * 2, 2) == u'A' + (4096 % 26) && mem.r(buf + 4999 * 2, 2) == u'A' + (4999 % 26));
        put(u"pi \u03c0 \u03c2 \u03ac \u0430 \u0450 \u00b5 \u00ff");
        CHECK(call(u, "CharUpperW", {buf}) == buf && guest.wstr(buf) == u"PI \u03a0 \u03a3 \u0386 \u0410 \u0400 \u039c \u0178");
        CHECK(call(u, "CharLowerW", {buf}) == buf && guest.wstr(buf) == u"pi \u03c0 \u03c3 \u03ac \u0430 \u0450 \u03bc \u00ff");
        CHECK(call(u, "CharLowerW", {'A'}) == 'a' && call(u, "CharUpperW", {'z'}) == 'Z' && call(u, "CharUpperW", {0x3b1}) == 0x391 && call(u, "CharLowerW", {0x416}) == 0x436);
        CHECK(call(u, "CharUpperW", {0x7f}) == 0x7f && call(u, "CharLowerW", {0xffff}) == 0xffff);
        CHECK(call(u, "CharUpperW", {kReadOnly}) == kReadOnly && error() == 998);  // the argument comes back, nothing is converted
        CHECK(call(u, "CharLowerW", {kUnmapped}) == kUnmapped && error() == 998);
        CHECK(call(u, "CharUpperW", {at_page_end(u"abc", false)}) == at_page_end(u"abc", false) && error() == 998);
        // A host NLS that maps the whole text wins; a host that cannot falls back to the table
        host.nls_call = [](const Host::NlsRequest& q) {
            Host::NlsResponse r{};
            if (q.operation != Host::NlsOperation::LCMapStringW || q.locale != 0x7f) return r;
            r.result = uint32_t(q.input.size() / 2);
            for (size_t i = 0; i < q.input.size() / 2; ++i) { r.output.push_back(0x5a); r.output.push_back(0); }
            return r;
        };
        put(u"abc"); CHECK(call(u, "CharUpperBuffW", {buf, 3}) == 3 && guest.wstr(buf) == u"ZZZ");
        host.nls_call = [](const Host::NlsRequest&) { return Host::NlsResponse{}; };
        put(u"abc"); CHECK(call(u, "CharUpperBuffW", {buf, 3}) == 3 && guest.wstr(buf) == u"ABC");
        host.nls_call = nullptr;
        freed(buf);
    }

    // user32: CharNextExA steps over double-byte characters of the code pages that have them
    {
        const char* u = "user32.dll";
        const uint32_t text = narrow("ab\x81\x40z"), lead_only = narrow("\x81");
        CHECK(call(u, "CharNextExA", {0, text, 0}) == text + 1 && call(u, "CharNextExA", {1252, text + 2, 0}) == text + 3);
        CHECK(call(u, "CharNextExA", {932, text + 2, 0}) == text + 4 && call(u, "CharNextExA", {936, text + 2, 0}) == text + 4);
        CHECK(call(u, "CharNextExA", {949, text + 2, 0}) == text + 4 && call(u, "CharNextExA", {950, text + 2, 0}) == text + 4);
        CHECK(call(u, "CharNextExA", {932, lead_only, 0}) == lead_only + 1);  // a lead byte before the terminator never skips it
        CHECK(call(u, "CharNextExA", {932, text + 5, 0}) == text + 5);  // already at the terminator
        const uint32_t half = narrow("\xa1x");
        CHECK(call(u, "CharNextExA", {932, half, 0}) == half + 1);  // 0xA1 is a single-byte katakana in CP932
        CHECK(call(u, "CharNextExA", {932, 0, 0}) == 0);
        CHECK(call(u, "CharNextExA", {932, kUnmapped, 0}) == 0 && error() == 998);
        CHECK(call(u, "CharNextExA", {0x10000 | 936, text + 2, 0}) == text + 4);  // the code page is a WORD
    }

    // user32: rectangles
    {
        const char* u = "user32.dll";
        const uint32_t a = 0x7000, b = 0x7100;
        const uint32_t values[4] = {1, 2, 30, 40};
        for (int i = 0; i < 4; ++i) mem.w32(a + i * 4, values[i]);
        CHECK(call(u, "CopyRect", {b, a}) == 1 && mem.read_bytes(a, 16) == mem.read_bytes(b, 16));
        CHECK(call(u, "EqualRect", {a, b}) == 1);
        mem.w32(b + 12, 41); CHECK(call(u, "EqualRect", {a, b}) == 0);
        CHECK(call(u, "SetRectEmpty", {b}) == 1 && mem.r32(b) == 0 && mem.r32(b + 12) == 0);
        CHECK(call(u, "CopyRect", {0, a}) == 0 && error() == 87 && call(u, "CopyRect", {b, 0}) == 0 && error() == 87);
        CHECK(call(u, "CopyRect", {kReadOnly, a}) == 0 && error() == 998 && call(u, "CopyRect", {b, kUnmapped}) == 0 && error() == 998);
        CHECK(call(u, "CopyRect", {kPageEnd - 8, a}) == 0 && error() == 998);  // the rectangle must fit entirely
        CHECK(call(u, "EqualRect", {0, a}) == 0 && error() == 87 && call(u, "EqualRect", {a, kUnmapped}) == 0 && error() == 998);
        CHECK(call(u, "SetRectEmpty", {0}) == 0 && error() == 87 && call(u, "SetRectEmpty", {kReadOnly}) == 0 && error() == 998);
        CHECK(call(u, "SetRectEmpty", {kPageEnd - 12}) == 0 && error() == 998);
    }

    // user32: RegisterWindowMessageW agrees with the A form and keeps to the Win32 name limits
    {
        const char* u = "user32.dll";
        const uint32_t w = call(u, "RegisterWindowMessageW", {wide(u"TaskbarCreated")}), a = call(u, "RegisterWindowMessageA", {narrow("TaskbarCreated")});
        CHECK(w == a && w >= 0xc000 && w <= 0xffff);
        CHECK(call(u, "RegisterWindowMessageW", {wide(u"TaskbarCreated")}) == w && call(u, "RegisterWindowMessageW", {wide(u"Other")}) != w);
        const uint32_t wide_name = call(u, "RegisterWindowMessageW", {wide(u"\u0416")}); CHECK(wide_name >= 0xc000 && call(u, "RegisterWindowMessageW", {wide(u"\u0416")}) == wide_name);
        CHECK(call(u, "RegisterWindowMessageW", {wide(std::u16string(255, u'm'))}) >= 0xc000);
        CHECK(call(u, "RegisterWindowMessageW", {wide(std::u16string(256, u'm'))}) == 0 && error() == 87);
        CHECK(call(u, "RegisterWindowMessageW", {wide(u"")}) == 0 && error() == 87 && call(u, "RegisterWindowMessageW", {0}) == 0 && error() == 87);
        CHECK(call(u, "RegisterWindowMessageW", {kUnmapped}) == 0 && error() == 998);
        CHECK(call(u, "RegisterWindowMessageW", {at_page_end(u"abc", false)}) == 0 && error() == 998);
    }

    // user32: windows, with fake host window layer callbacks
    {
        const char* u = "user32.dll";
        const uint32_t w1 = 0xD0000001u, w2 = 0xD0000002u, w3 = 0xD0000003u, w4 = 0xD0000004u;
        CHECK(call(u, "InvalidateRect", {0, 0, 1}) == 1);  // no window of this thread: nothing to repaint
        CHECK(call(u, "InvalidateRect", {w1, 0, 1}) == 0 && error() == 1400);
        guest.host.window_handles = {{w1, 0x11}, {w2, 0x22}, {w3, 0x33}, {w4, 0x44}};
        guest.host.window_meta[w3].child = true; guest.host.window_meta[w3].owner = 0;
        guest.host.window_meta[w2].owner = w1; guest.host.window_meta[w4].owner = 0xD0000099u;
        guest.host.window_threads = {{w1, 5}, {w2, 5}, {w4, 9}};
        const uint32_t rect = 0x7000; for (int i = 0; i < 4; ++i) mem.w32(rect + i * 4, 10 + i);
        CHECK(call(u, "InvalidateRect", {w1, rect, 1}) == 0 && error() == 120);  // no host window layer
        std::vector<std::string> names; std::vector<std::vector<uintptr_t>> argv; std::vector<std::vector<uint8_t>> inputs; bool supported = true; uintptr_t result = 1; uint32_t host_error = 0;
        auto reset = [&]() { names.clear(); argv.clear(); inputs.clear(); };
        host.window_call = [&](Host::WindowCall& q) {
            names.push_back(q.name); argv.push_back({q.args[0], q.args[1]}); inputs.push_back(q.input);
            q.supported = supported; q.result = result; q.last_error = host_error; };
        CHECK(call(u, "InvalidateRect", {w1, rect, 1}) == 1 && names.size() == 1 && names[0] == "InvalidateRect" && argv[0][0] == 0x11 && argv[0][1] == 1);
        CHECK(inputs[0] == mem.read_bytes(rect, 16));
        CHECK(call(u, "InvalidateRect", {w2, 0, 0}) == 1 && argv.back()[1] == 0 && inputs.back().empty());
        reset(); CHECK(call(u, "InvalidateRect", {0, 0, 1}) == 1 && names.size() == 2 && argv[0][0] != argv[1][0]);  // both windows of thread 5
        CHECK(call(u, "InvalidateRect", {0, rect, 1}) == 0 && error() == 87);
        CHECK(call(u, "InvalidateRect", {w1, kUnmapped, 1}) == 0 && error() == 998 && call(u, "InvalidateRect", {w1, kPageEnd - 8, 1}) == 0 && error() == 998);
        result = 0; host_error = 1413; CHECK(call(u, "InvalidateRect", {w1, 0, 1}) == 0 && error() == 1413);
        supported = false; CHECK(call(u, "InvalidateRect", {w1, 0, 1}) == 0 && error() == 120);
        supported = true; result = 1; host_error = 0;
        // GetWindow: GW_OWNER from the guest's own windows, everything else from the host
        CHECK(call(u, "GetWindow", {w2, 4}) == w1 && call(u, "GetWindow", {w1, 4}) == 0 && call(u, "GetWindow", {w4, 4}) == 0 && error() == 0);
        CHECK(call(u, "GetWindow", {w1, 7}) == 0 && error() == 87 && call(u, "GetWindow", {0x1234, 4}) == 0 && error() == 1400 && call(u, "GetWindow", {0, 4}) == 0 && error() == 1400);
        reset(); result = 0x22;
        CHECK(call(u, "GetWindow", {w1, 5}) == w2 && names.size() == 1 && names[0] == "GetWindow" && argv[0][0] == 0x11 && argv[0][1] == 5);
        result = 0x99; CHECK(call(u, "GetWindow", {w1, 2}) == 0);  // a native window the guest does not know
        supported = false; CHECK(call(u, "GetWindow", {w1, 0}) == 0 && error() == 120);
        supported = true;
        // GetTopWindow: the newest top-level window for NULL, the first child through the host otherwise
        CHECK(call(u, "GetTopWindow", {0}) == w4);
        result = 0x33; CHECK(call(u, "GetTopWindow", {w1}) == w3 && argv.back()[1] == 5);
        CHECK(call(u, "GetTopWindow", {0x1234}) == 0 && error() == 1400);
        supported = false; CHECK(call(u, "GetTopWindow", {w1}) == 0 && error() == 120);
        supported = true;
        // SetActiveWindow returns the previous active window, mapped back to the guest's token
        result = 0x44; CHECK(call(u, "SetActiveWindow", {w2}) == w4 && names.back() == "SetActiveWindow" && argv.back()[0] == 0x22);
        CHECK(call(u, "SetActiveWindow", {0}) == 0 && error() == 1400 && call(u, "SetActiveWindow", {0x1234}) == 0 && error() == 1400);
        supported = false; CHECK(call(u, "SetActiveWindow", {w2}) == 0 && error() == 120);
        supported = true;
        // GetClassLongW answers the window procedure and atom from the class registry
        guest.host.window_class_procs[u"GameWnd"] = 0x401000; guest.host.window_class_atoms[0xC001] = u"GameWnd";
        guest.host.window_meta[w1].class_name = u"GameWnd";
        CHECK(call(u, "GetClassLongW", {w1, uint32_t(-24)}) == 0x401000 && call(u, "GetClassLongW", {w1, uint32_t(-32)}) == 0xC001);
        CHECK(call(u, "GetClassLongW", {w1, uint32_t(-99)}) == 0 && error() == 1413 && call(u, "GetClassLongW", {0x1234, uint32_t(-24)}) == 0 && error() == 1400);
        reset(); result = 0x77;
        CHECK(call(u, "GetClassLongW", {w1, uint32_t(-26)}) == 0x77 && names[0] == "GetClassLongW" && argv[0][0] == 0x11 && int32_t(argv[0][1]) == -26);
        CHECK(call(u, "GetClassLongW", {w2, uint32_t(-24)}) == 0 && error() == 120);  // pointer class words never truncate host values
        supported = false; CHECK(call(u, "GetClassLongW", {w1, uint32_t(-26)}) == 0 && error() == 120);
        supported = true;
        host.window_call = nullptr;
        // GetClassInfoW cannot describe a registered class and cannot invent one
        const uint32_t wc = 0x7200;
        CHECK(call(u, "GetClassInfoW", {0, wide(u"GameWnd"), wc}) == 0 && error() == 50 && call(u, "GetClassInfoW", {0, wide(u"gamewnd"), wc}) == 0 && error() == 50);
        CHECK(call(u, "GetClassInfoW", {0, 0xC001, wc}) == 0 && error() == 50 && call(u, "GetClassInfoW", {0, wide(u"BUTTON"), wc}) == 0 && error() == 50);
        CHECK(call(u, "GetClassInfoW", {0, wide(u"Nope"), wc}) == 0 && error() == 1411 && call(u, "GetClassInfoW", {0, 0xC777, wc}) == 0 && error() == 1411);
        CHECK(call(u, "GetClassInfoW", {0, wide(u"GameWnd"), 0}) == 0 && error() == 87 && call(u, "GetClassInfoW", {0, 0, wc}) == 0 && error() == 87);
        CHECK(call(u, "GetClassInfoW", {0, wide(u"GameWnd"), kReadOnly}) == 0 && error() == 998 && call(u, "GetClassInfoW", {0, wide(u"GameWnd"), kPageEnd - 20}) == 0 && error() == 998);
        CHECK(call(u, "GetClassInfoW", {0, kUnmapped, wc}) == 0 && error() == 998);
        // GetSystemMenu belongs to the native window; no window is invented
        CHECK(call(u, "GetSystemMenu", {w1, 0}) == 0 && error() == 50 && call(u, "GetSystemMenu", {0x1234, 0}) == 0 && error() == 1400);
    }

    // user32: EnumWindows runs a real guest callback over the top-level windows, newest first
    {
        const char* u = "user32.dll";
        const uint8_t code[] = {0x8b, 0x44, 0x24, 0x04, 0x8b, 0x0d, 0x00, 0x00, 0x02, 0x00, 0x89, 0x04, 0x8d, 0x04, 0x00, 0x02, 0x00, 0xff, 0x05, 0x00, 0x00, 0x02, 0x00,
            0x8b, 0x44, 0x24, 0x08, 0xc2, 0x08, 0x00};  // records hwnd at 0x20004[count++], returns its lParam
        mem.write_bytes(0x10000, code, sizeof code);
        guest.host.window_handles = {{0xD0000001u, 1}, {0xD0000002u, 2}, {0xD0000003u, 3}, {0xD0000004u, 4}};
        guest.host.window_meta.clear(); guest.host.window_meta[0xD0000003u].child = true;
        mem.w32(0x20000, 0);
        CHECK(call(u, "EnumWindows", {0x10000, 1}) == 1 && mem.r32(0x20000) == 3);
        CHECK(mem.r32(0x20004) == 0xD0000004u && mem.r32(0x20008) == 0xD0000002u && mem.r32(0x2000c) == 0xD0000001u);  // the child window is not enumerated
        mem.w32(0x20000, 0);
        CHECK(call(u, "EnumWindows", {0x10000, 0}) == 0 && mem.r32(0x20000) == 1);  // a callback that returns zero stops it
        CHECK(call(u, "EnumWindows", {0, 0}) == 0 && error() == 87);
        guest.host.window_handles.clear(); mem.w32(0x20000, 0);
        CHECK(call(u, "EnumWindows", {0x10000, 1}) == 1 && mem.r32(0x20000) == 0);
        guest.host.window_meta.clear(); guest.host.window_threads.clear();
    }

    // user32: PostThreadMessageW feeds the queue GetQueueStatus reads
    {
        const char* u = "user32.dll";
        CHECK(call(u, "PostThreadMessageW", {99, 0x400, 1, 2}) == 0 && error() == 1444);
        CHECK(call(u, "GetQueueStatus", {0x4ff}) == 0);
        CHECK(call(u, "PostThreadMessageW", {5, 0x401, 3, 4}) == 1 && call(u, "PostThreadMessageW", {5, 0x402, 5, 6}) == 1);
        auto& queue = guest.host.thread_messages[5];
        CHECK(queue.size() == 2 && queue[0].message == 0x401 && queue[0].wp == 3 && queue[0].lp == 4 && queue[1].message == 0x402);
        CHECK(call(u, "GetQueueStatus", {0x2000}) == 0 && error() == 1004);
        CHECK(call(u, "GetQueueStatus", {0x1cff}) == ((0x8u << 16) | 0x8u));  // Win8+ QS_ALLINPUT (includes touch/pointer, not QS_ALLPOSTMESSAGE) is valid
        CHECK(call(u, "GetQueueStatus", {0x2}) == 0);  // mouse state is not tracked here
        CHECK(call(u, "GetQueueStatus", {0x8}) == 0);  // reported once by 0x1cff above: no longer new, no longer unseen
        CHECK(call(u, "GetQueueStatus", {0x100}) == 0x100);  // QS_ALLPOSTMESSAGE still counts the queued messages
        queue.clear(); CHECK(call(u, "GetQueueStatus", {0x1cff}) == 0);
        call(u, "PostThreadMessageW", {5, 0x403, 0, 0});
        CHECK(call(u, "GetQueueStatus", {0x108}) == ((0x108u << 16) | 0x108u));
        queue.clear();
    }

    // user32: the system palette is fixed, and an index outside it is an error
    {
        const char* u = "user32.dll";
        CHECK(call(u, "GetSysColor", {5}) == 0x00ffffff && call(u, "GetSysColor", {15}) == 0x00f0f0f0 && call(u, "GetSysColor", {8}) == 0);
        CHECK(call(u, "GetSysColor", {13}) == 0x00d77800 && call(u, "GetSysColor", {2}) == 0x00d1b499 && call(u, "GetSysColor", {30}) == 0x00f0f0f0);
        for (uint32_t index = 0; index <= 30; ++index) { if (index == 25) continue; call(u, "GetSysColor", {index}); CHECK(error() == 0); }
        CHECK(call(u, "GetSysColor", {31}) == 0 && error() == 87 && call(u, "GetSysColor", {25}) == 0 && error() == 87 && call(u, "GetSysColor", {kNo}) == 0 && error() == 87);
    }

    // user32: EnableMenuItem changes the grayed and disabled state of menus the guest owns
    {
        const char* u = "user32.dll";
        Guest::Menu main_menu, popup;
        Guest::MenuItem first, second, third, nested;
        first.id = 100; second.id = 101; second.state = 1; third.type = 0x10; third.submenu = 0x2000; nested.id = 200;
        main_menu.items = {first, second, third}; popup.items = {nested};
        guest.menus[0x1000] = main_menu; guest.menus[0x2000] = popup;
        auto state = [&](uint32_t menu, size_t index) { return guest.menus.at(menu).items[index].state; };
        CHECK(call(u, "EnableMenuItem", {0x1000, 100, 1}) == 0 && state(0x1000, 0) == 1);
        CHECK(call(u, "EnableMenuItem", {0x1000, 100, 0}) == 1 && state(0x1000, 0) == 0);
        CHECK(call(u, "EnableMenuItem", {0x1000, 100, 3}) == 0 && state(0x1000, 0) == 3);
        CHECK(call(u, "EnableMenuItem", {0x1000, 100, 2}) == 3 && state(0x1000, 0) == 2);
        CHECK(call(u, "EnableMenuItem", {0x1000, 1, 0x400 | 2}) == 1 && state(0x1000, 1) == 2);  // by position
        CHECK(call(u, "EnableMenuItem", {0x1000, 200, 1}) == 0 && state(0x2000, 0) == 1);  // a command in a submenu
        CHECK(call(u, "EnableMenuItem", {0x1000, 0x2000, 1}) == 0 && state(0x1000, 2) == 1);  // a popup by its handle
        CHECK(call(u, "EnableMenuItem", {0x1000, 999, 0}) == kNo && error() == 1456 && call(u, "EnableMenuItem", {0x1000, 3, 0x400}) == kNo && error() == 1456);
        CHECK(call(u, "EnableMenuItem", {0x3000, 100, 0}) == kNo && error() == 1401 && call(u, "EnableMenuItem", {0, 100, 0}) == kNo && error() == 1401);
        guest.menus.clear();
    }

    // user32: icons, hooks and the other routes the guest has no native side for
    {
        const char* u = "user32.dll";
        CHECK(call(u, "DrawIconEx", {0x100, 0, 0, 0x200, 16, 16, 0, 0, 3}) == 0 && error() == 50);
        CHECK(call(u, "DrawIconEx", {0x100, 0, 0, 0, 16, 16, 0, 0, 3}) == 0 && error() == 1402);
        CHECK(call(u, "DrawIconEx", {0, 0, 0, 0x200, 16, 16, 0, 0, 3}) == 0 && error() == 6);
        CHECK(call(u, "DrawIconEx", {0x100, 0, 0, 0x200, 16, 16, 0, 0, 0x20}) == 0 && error() == 87);
        CHECK(call(u, "SetWindowsHookExW", {2, 0x401000, 0, 5}) == 0 && error() == 50 && call(u, "SetWindowsHookExW", {uint32_t(-1), 0x401000, 0, 5}) == 0 && error() == 50);
        CHECK(call(u, "SetWindowsHookExW", {14, 0x401000, 0x400000, 0}) == 0 && error() == 50);
        CHECK(call(u, "SetWindowsHookExW", {15, 0x401000, 0, 5}) == 0 && error() == 1426 && call(u, "SetWindowsHookExW", {uint32_t(-2), 0x401000, 0, 5}) == 0 && error() == 1426);
        CHECK(call(u, "SetWindowsHookExW", {2, 0, 0, 5}) == 0 && error() == 1427);
        CHECK(call(u, "UnhookWindowsHookEx", {0x1234}) == 0 && error() == 1404 && call(u, "UnhookWindowsHookEx", {0}) == 0 && error() == 1404);
    }

    // dbghelp: ImageNtHeader walks a PE32 image in guest memory and refuses everything else without leaving it
    {
        const char* d = "dbghelp.dll";
        auto image = [&](uint32_t base, uint32_t lfanew, uint32_t signature, uint32_t optional_size, uint32_t magic) {
            mem.w(base, 0x5a4d, 2); mem.w32(base + 0x3c, lfanew);
            const uint64_t nt = uint64_t(base) + lfanew;
            if (nt + 28 <= kImageEnd) { mem.w32(uint32_t(nt), signature); mem.w(uint32_t(nt) + 20, optional_size, 2); mem.w(uint32_t(nt) + 24, magic, 2); }
        };
        image(kImage, 0x80, 0x4550, 0xe0, 0x10b); CHECK(call(d, "ImageNtHeader", {kImage}) == kImage + 0x80);
        image(kImage, 0x40, 0x4550, 0xe0, 0x10b); CHECK(call(d, "ImageNtHeader", {kImage}) == kImage + 0x40);
        CHECK(call(d, "ImageNtHeader", {0}) == 0 && call(d, "ImageNtHeader", {kUnmapped}) == 0 && call(d, "ImageNtHeader", {kReadOnly}) == 0);
        image(kImage, 0x80, 0x4550, 0xe0, 0x20b); CHECK(call(d, "ImageNtHeader", {kImage}) == 0);  // PE32+
        image(kImage, 0x80, 0x4551, 0xe0, 0x10b); CHECK(call(d, "ImageNtHeader", {kImage}) == 0);  // bad signature
        image(kImage, 0x80, 0x4550, 0xe0, 0x107); CHECK(call(d, "ImageNtHeader", {kImage}) == 0);  // a ROM image
        image(kImage, 0x80, 0x4550, 0, 0x10b); CHECK(call(d, "ImageNtHeader", {kImage}) == 0);  // no optional header
        image(kImage, 0x80, 0x4550, 0x1000, 0x10b); CHECK(call(d, "ImageNtHeader", {kImage}) == kImage + 0x80);  // an oversized optional header that still lies in the mapping
        image(kImage, 0x80, 0x4550, 0xe0, 0x10b); mem.w(kImage, 0x4d5a, 2); CHECK(call(d, "ImageNtHeader", {kImage}) == 0);  // no MZ
        image(kImage, 0x10000000u, 0x4550, 0xe0, 0x10b); CHECK(call(d, "ImageNtHeader", {kImage}) == 0);
        image(kImage, 0x0fffffffu, 0x4550, 0xe0, 0x10b); CHECK(call(d, "ImageNtHeader", {kImage}) == 0);  // the offset leaves the mapping
        image(kImage, 0xffffffffu, 0x4550, 0xe0, 0x10b); CHECK(call(d, "ImageNtHeader", {kImage}) == 0);
        image(kImage, 0x1000, 0x4550, 0xe0, 0x10b); CHECK(call(d, "ImageNtHeader", {kImage}) == kImage + 0x1000);
        image(kImage, 0x1f20, 0x4550, 0xe0, 0x10b); CHECK(call(d, "ImageNtHeader", {kImage}) == 0);  // the optional header would run past the mapping
        image(kImage, 0x1f20, 0x4550, 0x68, 0x10b); CHECK(call(d, "ImageNtHeader", {kImage}) == kImage + 0x1f20);  // a short optional header that fits
        mem.w(kImageEnd - 0x40, 0x5a4d, 2); mem.w32(kImageEnd - 0x40 + 0x3c, 0x80);
        CHECK(call(d, "ImageNtHeader", {kImageEnd - 0x40}) == 0);  // the NT headers lie past the end
        CHECK(call(d, "ImageNtHeader", {kImageEnd - 0x20}) == 0);  // the DOS header itself is cut off
        CHECK(call(d, "MiniDumpWriteDump", {kNo, 1, 0x5000, 2, 0, 0, 0}) == 0 && error() == 50);
    }

    // comdlg32: GetFileTitleW extracts the file part, and reports the size needed or an invalid name
    {
        const char* c = "comdlg32.dll";
        const uint32_t title = 0x7000;
        auto run = [&](const std::u16string& file, uint32_t capacity) { return call(c, "GetFileTitleW", {wide(file), title, capacity}); };
        CHECK(run(u"C:\\dir\\file.txt", 260) == 0 && guest.wstr(title) == u"file.txt");
        CHECK(run(u"file.txt", 260) == 0 && guest.wstr(title) == u"file.txt");
        CHECK(run(u"C:file.txt", 260) == 0 && guest.wstr(title) == u"file.txt");
        CHECK(run(u"dir/sub/x", 260) == 0 && guest.wstr(title) == u"x");
        CHECK(run(u"a\\b/c:d", 260) == 0 && guest.wstr(title) == u"d");
        mem.w(title, 0x5a5a, 2);
        CHECK(run(u"C:\\dir\\file.txt", 8) == 9 && mem.r(title, 2) == 0x5a5a);  // 8 characters need 9 with the terminator
        CHECK(run(u"C:\\dir\\file.txt", 9) == 0 && guest.wstr(title) == u"file.txt");
        CHECK(run(u"C:\\dir\\file.txt", 0x10000 | 9) == 0);  // the size is a WORD
        CHECK(run(u"C:\\dir\\file.txt", 0x10000) == 9);
        for (const char16_t* bad : {u"", u"dir\\", u"dir/", u"C:", u"a*b", u"a[b", u"a]b"}) CHECK(run(bad, 260) == kNo);
        CHECK(call(c, "GetFileTitleW", {wide(u"C:\\dir\\file.txt"), 0, 0}) == 9);
        CHECK(call(c, "GetFileTitleW", {0, title, 260}) == kNo && call(c, "GetFileTitleW", {wide(u"x"), 0, 260}) == kNo);
        CHECK(call(c, "GetFileTitleW", {kUnmapped, title, 260}) == kNo && call(c, "GetFileTitleW", {at_page_end(u"name", false), title, 260}) == kNo);
        CHECK(call(c, "GetFileTitleW", {wide(u"name"), kReadOnly, 260}) == kNo);
        CHECK(call(c, "GetFileTitleW", {wide(u"name"), kPageEnd - 4, 260}) == kNo);
    }

    // comdlg32: the file dialogs end as cancelled without writing the structure or following an invalid pointer
    {
        const char* c = "comdlg32.dll";
        const uint32_t ofn = 0x7000;
        for (const char* name : {"GetOpenFileNameA", "GetOpenFileNameW", "GetSaveFileNameA", "GetSaveFileNameW"}) {
            for (uint32_t size : {76u, 88u}) {
                for (uint32_t i = 0; i < 88; i += 4) mem.w32(ofn + i, 0x5a5a5a5a);
                mem.w32(ofn, size);
                const auto before = mem.read_bytes(ofn, 88);
                CHECK(call(c, name, {ofn}) == 0 && error() == 1223 && mem.read_bytes(ofn, 88) == before);
            }
            mem.w32(ofn, 80); CHECK(call(c, name, {ofn}) == 0 && error() == 87);
            mem.w32(ofn, 0); CHECK(call(c, name, {ofn}) == 0 && error() == 87);
            CHECK(call(c, name, {0}) == 0 && error() == 87);
            CHECK(call(c, name, {kUnmapped}) == 0 && error() == 998);
            mem.w32(kPageEnd - 4, 88); CHECK(call(c, name, {kPageEnd - 4}) == 0 && error() == 998);  // the declared size leaves the mapping
        }
    }

    std::printf("x86-owned-routes-2: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
