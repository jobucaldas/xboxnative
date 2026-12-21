// SPDX-License-Identifier: GPL-3.0-or-later
// Focused guest route test for the owned-game import gaps: ws2_32 getaddrinfo, the wsock32 ordinal map, oleaut32 BSTR
// lengths, the kernel32/user32/shell32/shlwapi/advapi32/powrprof routes added with them. Each route is checked for its
// Win32 result and last error, including the failures a host without the native service must report instead of faking.
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>
#include "../host/x86/x86_guest.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

int main() {
    set_steam_client_registry(1, "steamclient.dll");  // read by Guest at construction
    Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X); mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    ThunkTable table; Host host; Registry reg; Guest guest(mem, host, reg); guest.cur_teb = 0x1000; guest.register_all();
    Cpu cpu(mem, table); cpu.reg[ESP] = 0x2f000; cpu.fs_base = 0x1000;
    auto call_with = [&](bool variadic, const char* dll, const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
        auto it = reg.map.find({dll, Registry::key_sym(name)}); CHECK(it != reg.map.end());
        if (it == reg.map.end()) return 0xdeadbeefu;
        CHECK(variadic ? it->second.argc <= args.size() : it->second.argc == args.size());
        unsigned index = 0; for (uint32_t value : args) mem.w32(cpu.reg[ESP] + 4 + 4 * index++, value);
        mem.w32(cpu.fs_base + 0x34, 0);
        return it->second.fn(cpu);
    };
    auto call = [&](const char* dll, const char* name, std::initializer_list<uint32_t> args) { return call_with(false, dll, name, args); };
    // A released guest heap block stays listed (coalesced) but is marked free.
    auto is_free = [&](uint32_t address) { for (const auto& b : guest.heap.blocks) if (address >= b.addr && address < b.addr + b.size) return b.free; return true; };
    auto error = [&]() { return mem.r32(cpu.fs_base + 0x34); };
    auto ordinal = [&](const char* dll, uint16_t value) { auto it = reg.ordinals.find({dll, value}); return it == reg.ordinals.end() ? std::string() : it->second; };

    // oleaut32: BSTRs carry a byte-length prefix; SysAllocStringLen copies raw characters and always terminates.
    {
        const char* o = "oleaut32.dll";
        CHECK(ordinal(o, 2) == "sysallocstring"); CHECK(ordinal(o, 4) == "sysallocstringlen"); CHECK(ordinal(o, 6) == "sysfreestring");
        CHECK(ordinal(o, 7) == "sysstringlen"); CHECK(ordinal(o, 8) == "variantinit"); CHECK(ordinal(o, 9) == "variantclear");
        uint32_t source = guest.put_wstr(u"abcdef");
        uint32_t bstr = call(o, "SysAllocStringLen", {source, 3});
        CHECK(bstr != 0 && call(o, "SysStringLen", {bstr}) == 3 && guest.wstr(bstr) == u"abc" && mem.r(bstr + 6, 2) == 0);
        uint32_t zeroed = call(o, "SysAllocStringLen", {0, 4});
        CHECK(zeroed != 0 && call(o, "SysStringLen", {zeroed}) == 4 && mem.r(zeroed, 2) == 0 && mem.r(zeroed + 6, 2) == 0 && mem.r(zeroed + 8, 2) == 0);
        uint32_t embedded = guest.put_wstr(u"a"); mem.w(embedded + 2, u'b', 2); mem.w(embedded + 4, 0, 2);
        uint32_t with_nul = call(o, "SysAllocStringLen", {embedded, 2}); CHECK(with_nul && mem.r(with_nul, 2) == u'a' && mem.r(with_nul + 2, 2) == u'b');
        uint32_t empty = call(o, "SysAllocStringLen", {source, 0}); CHECK(empty != 0 && call(o, "SysStringLen", {empty}) == 0 && mem.r(empty, 2) == 0);
        CHECK(call(o, "SysAllocStringLen", {source, 0xffffffffu}) == 0);
        CHECK(call(o, "SysStringLen", {0}) == 0);
        CHECK(call(o, "SysStringLen", {2}) == 0);
        uint32_t plain = call(o, "SysAllocString", {source}); CHECK(call(o, "SysStringLen", {plain}) == 6);
        for (uint32_t b : {bstr, zeroed, with_nul, empty, plain}) call(o, "SysFreeString", {b});
    }

    // kernel32: GlobalMemoryStatus fills the 32-byte structure from the guest address space and the host.
    {
        const uint32_t p = 0x5000; mem.w32(p, 0);
        CHECK(call("kernel32.dll", "GlobalMemoryStatus", {p}) == 0 && mem.r32(p) == 32);
        CHECK(mem.r32(p + 4) <= 100 && mem.r32(p + 24) == 0x7FFE0000u);
        CHECK(mem.r32(p + 28) > 0 && mem.r32(p + 28) < mem.r32(p + 24));  // the test's own mappings are not free
        CHECK(mem.r32(p + 8) <= 0x7FFFFFFFu && mem.r32(p + 12) <= mem.r32(p + 8) && mem.r32(p + 20) <= mem.r32(p + 16));
        call("kernel32.dll", "GlobalMemoryStatus", {0});  // NULL: no crash
    }

    // kernel32: no overlapped I/O is ever outstanding and no pipe exists, so the answers depend only on the handle.
    {
        CHECK(call("kernel32.dll", "CancelIo", {0x6666}) == 0 && error() == 6);
        CHECK(call("kernel32.dll", "CancelIo", {Host::H_STDOUT}) == 1);
        CHECK(call("kernel32.dll", "PeekNamedPipe", {0x6666, 0, 0, 0, 0, 0}) == 0 && error() == 6);
        CHECK(call("kernel32.dll", "PeekNamedPipe", {Host::H_STDIN, 0, 0, 0, 0, 0}) == 0 && error() == 1);
    }

    // kernel32: file routes reach the host file layer with the Win32 arguments, and its failure code comes back.
    {
        Host::FileCall::Kind kind{}; std::u16string first, second; uint32_t attributes = 0, move_flags = 0; Host::FileCall::Operation operation{};
        bool succeed = true; uint32_t fail_with = 5, calls = 0;
        host.destructive_file_guard = [](const char*, const std::u16string&) { return true; };
        host.file_call = [&](Host::FileCall& q) { ++calls; kind = q.kind; first = q.path_w; second = q.path2_w; attributes = q.args[0]; move_flags = q.args[0]; operation = q.operation;
            q.succeeded = succeed; q.error = succeed ? 0 : fail_with; };
        uint32_t name = guest.put_str("save.dat"), target = guest.put_wstr(u"save.bak"), source = guest.put_wstr(u"save.tmp");
        CHECK(call("kernel32.dll", "SetFileAttributesA", {name, 0x21}) == 1 && kind == Host::FileCall::Kind::SetAttributesW && first == u"save.dat" && attributes == 0x21);
        CHECK(call("kernel32.dll", "SetFileAttributesA", {0, 0x21}) == 0 && error() == 87);
        CHECK(call("kernel32.dll", "MoveFileW", {source, target}) == 1 && kind == Host::FileCall::Kind::Move && operation == Host::FileCall::Operation::MoveFileExW &&
              first == u"save.tmp" && second == u"save.bak" && move_flags == 2);
        CHECK(call("kernel32.dll", "MoveFileW", {0, target}) == 0 && error() == 87);
        CHECK(call("kernel32.dll", "MoveFileW", {source, 0}) == 0 && error() == 87);
        succeed = false;
        CHECK(call("kernel32.dll", "SetFileAttributesA", {name, 0x21}) == 0 && error() == 5);
        CHECK(call("kernel32.dll", "MoveFileW", {source, target}) == 0 && error() == 5);
        host.destructive_file_guard = [](const char*, const std::u16string&) { return false; };
        calls = 0; succeed = true;
        CHECK(call("kernel32.dll", "MoveFileW", {source, target}) == 0 && calls == 0);
        CHECK(call("kernel32.dll", "SetFileAttributesA", {name, 0x21}) == 0 && calls == 0);
        host.destructive_file_guard = [](const char*, const std::u16string&) { return true; }; host.file_call = nullptr;
        CHECK(call("kernel32.dll", "MoveFileW", {source, target}) == 0 && error() == 120);
        host.destructive_file_guard = nullptr;
        CHECK(call("kernel32.dll", "MoveFileW", {source, target}) == 0 && error() == 5);  // no policy: fails closed
    }

    // kernel32: GetFullPathNameA agrees with the wide route and writes the narrowed path and file-part pointer.
    {
        uint32_t name = guest.put_str("C:\\game\\..\\save\\slot1.dat"), wide = guest.put_wstr(u"C:\\game\\..\\save\\slot1.dat");
        const uint32_t out_a = 0x7000, out_w = 0x7400, part = 0x7800;
        CHECK(call("kernel32.dll", "GetFullPathNameA", {name, 260, out_a, part}) == 0 && error() == 120);  // no current directory
        host.file_call = [&](Host::FileCall& q) {
            q.succeeded = q.kind == Host::FileCall::Kind::GetCurrentDirectoryW;
            for (char16_t ch : std::u16string(u"C:\\work", 8)) { q.data.push_back(uint8_t(ch)); q.data.push_back(uint8_t(ch >> 8)); } };
        uint32_t want = call("kernel32.dll", "GetFullPathNameW", {wide, 260, out_w, 0});
        uint32_t got = call("kernel32.dll", "GetFullPathNameA", {name, 260, out_a, part});
        CHECK(want == 17 && got == want && guest.str(out_a) == "C:\\save\\slot1.dat" && mem.r32(part) == out_a + 8);
        mem.w8(out_a, 'Z'); CHECK(call("kernel32.dll", "GetFullPathNameA", {name, 4, out_a, 0}) == want + 1 && mem.r8(out_a) == 'Z');  // size with terminator
        CHECK(call("kernel32.dll", "GetFullPathNameA", {guest.put_str("rel\\x.txt"), 260, out_a, 0}) == 17 && guest.str(out_a) == "C:\\work\\rel\\x.txt");
        CHECK(call("kernel32.dll", "GetFullPathNameA", {0, 260, out_a, 0}) == 0 && error() == 87);
        host.file_call = nullptr;
    }

    // kernel32: ExpandEnvironmentStringsA follows the guest environment and reports the size with its terminator.
    {
        guest.guest_environment["foo"] = "bar";
        uint32_t src = guest.put_str("a%FOO%b%NOPE%%FOO%%tail"), out = 0x7000;
        const std::string want = "abarb%NOPE%bar%tail";
        CHECK(call("kernel32.dll", "ExpandEnvironmentStringsA", {src, out, 100}) == want.size() + 1 && guest.str(out) == want);
        mem.w8(out, 'Z'); CHECK(call("kernel32.dll", "ExpandEnvironmentStringsA", {src, out, 5}) == want.size() + 1 && mem.r8(out) == 'Z');
        CHECK(call("kernel32.dll", "ExpandEnvironmentStringsA", {src, 0, 0}) == want.size() + 1);
        CHECK(call("kernel32.dll", "ExpandEnvironmentStringsA", {0, out, 10}) == 0 && error() == 87);
    }

    // kernel32: system directories and the UI language come from the native call or fail with a code; none is invented.
    {
        CHECK(call("kernel32.dll", "GetSystemDirectoryA", {0x7000, 260}) == 0 && error() == 120);
        CHECK(call("kernel32.dll", "GetWindowsDirectoryA", {0x7000, 260}) == 0 && error() == 120);
        CHECK(call("kernel32.dll", "GetUserDefaultUILanguage", {}) == 0);
    }

    // kernel32: locale enumeration, validity, and the ANSI date/time forms ride the host NLS and locale services.
    {
        CHECK(call("kernel32.dll", "EnumSystemLocalesW", {0x8000, 1}) == 0 && error() == 120);
        CHECK(call("kernel32.dll", "IsValidLocale", {0x409, 1}) == 0 && error() == 120);
        host.nls_call = [](const Host::NlsRequest& q) {
            Host::NlsResponse r{};
            if (q.operation == Host::NlsOperation::GetUserDefaultLocaleName) { const char16_t name[] = u"en-US"; r.result = 6; for (char16_t ch : name) { r.output.push_back(uint8_t(ch)); r.output.push_back(uint8_t(ch >> 8)); } }
            else if (q.operation == Host::NlsOperation::LocaleNameToLCID) r.result = q.locale_name == u"en-US" ? 0x409u : 0u;
            else if (q.operation == Host::NlsOperation::GetLocaleInfoW) r.result = q.locale == 0x409 && q.type == 0x5c ? 6u : 0u;
            return r; };
        // Callback: mov eax,[esp+4]; mov [0x8100],eax; mov eax,1; ret 4
        const uint8_t callback[] = {0x8B, 0x44, 0x24, 0x04, 0xA3, 0x00, 0x81, 0x00, 0x00, 0xB8, 0x01, 0x00, 0x00, 0x00, 0xC2, 0x04, 0x00};
        mem.write_bytes(0x8000, callback, sizeof(callback)); mem.w32(0x8100, 0);
        CHECK(call("kernel32.dll", "EnumSystemLocalesW", {0x8000, 1}) == 1 && mem.r32(0x8100) != 0 && guest.wstr(mem.r32(0x8100)) == u"00000409");
        host.nls_call = [](const Host::NlsRequest& q) {
            Host::NlsResponse r{};
            if (q.operation == Host::NlsOperation::GetUserDefaultLocaleName) { const char16_t name[] = u"es-ES"; r.result = 6; for (char16_t ch : name) { r.output.push_back(uint8_t(ch)); r.output.push_back(uint8_t(ch >> 8)); } }
            else if (q.operation == Host::NlsOperation::LocaleNameToLCID) r.result = q.locale_name == u"es-ES" ? 0x040au : 0u;
            return r; };
        mem.w32(0x8100, 0);
        CHECK(call("kernel32.dll", "EnumSystemLocalesW", {0x8000, 1}) == 1 && mem.r32(0x8100) != 0 && guest.wstr(mem.r32(0x8100)) == u"0000040a");
        host.nls_call = [](const Host::NlsRequest& q) {
            Host::NlsResponse r{};
            if (q.operation == Host::NlsOperation::GetUserDefaultLocaleName) { const char16_t name[] = u"en-US"; r.result = 6; for (char16_t ch : name) { r.output.push_back(uint8_t(ch)); r.output.push_back(uint8_t(ch >> 8)); } }
            else if (q.operation == Host::NlsOperation::LocaleNameToLCID) r.result = q.locale_name == u"en-US" ? 0x409u : 0u;
            else if (q.operation == Host::NlsOperation::GetLocaleInfoW) r.result = q.locale == 0x409 && q.type == 0x5c ? 6u : 0u;
            return r; };
        CHECK(call("kernel32.dll", "EnumSystemLocalesW", {0, 1}) == 0 && error() == 87);
        CHECK(call("kernel32.dll", "IsValidLocale", {0x409, 1}) == 1);
        CHECK(call("kernel32.dll", "IsValidLocale", {0x1234, 1}) == 0);
        CHECK(call("kernel32.dll", "IsValidLocale", {0, 1}) == 0 && call("kernel32.dll", "IsValidLocale", {0x400, 1}) == 0 && call("kernel32.dll", "IsValidLocale", {0x800, 1}) == 0);

        bool seen_date = false; std::u16string picture;
        host.locale_call = [&](Host::LocaleCall& q) {
            seen_date = q.date; picture = q.format; const std::u16string text = u"2026-12-21"; q.succeeded = true; q.result = int32_t(text.size() + 1);
            if (q.has_output_buffer && q.buffer_chars > 0) { for (char16_t ch : text) { q.data.push_back(uint8_t(ch)); q.data.push_back(uint8_t(ch >> 8)); } q.data.push_back(0); q.data.push_back(0); } };
        uint32_t format = guest.put_str("yyyy-MM-dd"), out = 0x7000;
        CHECK(call("kernel32.dll", "GetDateFormatA", {0x409, 0, 0, format, out, 32}) == 11 && seen_date && picture == u"yyyy-MM-dd" && guest.str(out) == "2026-12-21");
        CHECK(call("kernel32.dll", "GetTimeFormatA", {0x409, 0, 0, 0, 0, 0}) == 11 && !seen_date);
        host.locale_call = nullptr;
        CHECK(call("kernel32.dll", "GetDateFormatA", {0x409, 0, 0, format, out, 32}) == 0 && error() == 120);
        host.nls_call = nullptr;
    }

    // user32: CharUpperBuffA/CharLowerBuffA convert code page 1252 in place and return the length they were given.
    {
        const uint8_t before[] = {'a', 'z', 'A', 0xE0, 0xFE, 0xF7, 0xDF, 0x9A, 0x9C, 0x9E, 0xFF, '1'};
        const uint8_t upper[] = {'A', 'Z', 'A', 0xC0, 0xDE, 0xF7, 0xDF, 0x8A, 0x8C, 0x8E, 0x9F, '1'};
        const uint8_t lower[] = {'a', 'z', 'a', 0xE0, 0xFE, 0xF7, 0xDF, 0x9A, 0x9C, 0x9E, 0xFF, '1'};
        const uint32_t p = 0x7000;
        mem.write_bytes(p, before, sizeof(before)); CHECK(call("user32.dll", "CharUpperBuffA", {p, sizeof(before)}) == sizeof(before) && !memcmp(mem.read_bytes(p, sizeof(before)).data(), upper, sizeof(before)));
        mem.write_bytes(p, before, sizeof(before)); CHECK(call("user32.dll", "CharLowerBuffA", {p, sizeof(before)}) == sizeof(before) && !memcmp(mem.read_bytes(p, sizeof(before)).data(), lower, sizeof(before)));
        mem.write_bytes(p, before, sizeof(before)); CHECK(call("user32.dll", "CharUpperBuffA", {p, 2}) == 2 && mem.r8(p + 2) == 'A' && mem.r8(p + 3) == 0xE0);
        CHECK(call("user32.dll", "CharUpperBuffA", {0, 5}) == 0 && call("user32.dll", "CharLowerBuffA", {p, 0}) == 0);
    }

    // user32: wvsprintfA formats like wsprintfA but takes a va_list; both stay in step.
    {
        uint32_t format = guest.put_str("%d-%s-%x"), text = guest.put_str("ab"), list = 0x7100, dst = 0x7200;
        mem.w32(list, 42); mem.w32(list + 4, text); mem.w32(list + 8, 255);
        CHECK(call("user32.dll", "wvsprintfA", {dst, format, list}) == 8 && guest.str(dst) == "42-ab-ff");
        CHECK(call_with(true, "user32.dll", "wsprintfA", {dst, format, 42, text, 255}) == 8 && guest.str(dst) == "42-ab-ff");
        CHECK(call("user32.dll", "wvsprintfA", {0, format, list}) == 0 && error() == 87);
        CHECK(reg.map.at({"user32.dll", "wvsprintfa"}).conv == Conv::Stdcall && reg.map.at({"user32.dll", "wsprintfa"}).conv == Conv::Cdecl);
    }

    // user32: window classes, ANSI forms.
    {
        std::vector<std::u16string> registered, unregistered; bool known = true;
        host.register_window_class = [&](const std::u16string& name) { registered.push_back(name); return true; };
        host.unregister_window_class = [&](const std::u16string& name) { unregistered.push_back(name); return known; };
        const uint32_t wc = 0x7300; uint8_t zero[40]{}; mem.write_bytes(wc, zero, sizeof(zero));
        mem.w32(wc + 4, 0x401000); mem.w32(wc + 36, guest.put_str("OwnedClass"));
        uint32_t atom = call("user32.dll", "RegisterClassA", {wc});
        CHECK(atom >= 0xC000 && registered.size() == 1 && registered[0] == u"OwnedClass");
        CHECK(host.window_class_procs[u"OwnedClass"] == 0x401000 && host.window_class_atoms[atom] == u"OwnedClass");
        mem.w32(wc + 36, 0); CHECK(call("user32.dll", "RegisterClassA", {wc}) == 0 && error() == 87);
        CHECK(call("user32.dll", "UnregisterClassA", {guest.put_str("OwnedClass"), 0x400000}) == 1 && unregistered.size() == 1 && unregistered[0] == u"OwnedClass" && !host.window_class_atoms.count(atom));
        known = false; CHECK(call("user32.dll", "UnregisterClassA", {guest.put_str("OwnedClass"), 0}) == 0 && error() == 1411);
        CHECK(call("user32.dll", "UnregisterClassA", {0, 0}) == 0 && error() == 120);
        host.register_window_class = nullptr; host.unregister_window_class = nullptr;
    }

    // user32: ChangeDisplaySettingsA only accepts the mode that already exists.
    {
        host.system_metrics = [](int index, int& value) { value = index == 0 ? 800 : 600; return true; };
        const uint32_t mode = 0x7400; uint8_t zero[156]{}; mem.write_bytes(mode, zero, sizeof(zero));
        auto set = [&](uint32_t fields, uint32_t bits, uint32_t width, uint32_t height, uint32_t rate) {
            mem.w(mode + 36, 156, 2); mem.w32(mode + 40, fields); mem.w32(mode + 104, bits); mem.w32(mode + 108, width); mem.w32(mode + 112, height); mem.w32(mode + 120, rate); };
        CHECK(call("user32.dll", "ChangeDisplaySettingsA", {0, 0}) == 0);
        set(0x40000 | 0x80000 | 0x100000 | 0x400000, 32, 800, 600, 60); CHECK(call("user32.dll", "ChangeDisplaySettingsA", {mode, 0}) == 0);
        set(0x80000 | 0x100000, 0, 800, 600, 0); CHECK(call("user32.dll", "ChangeDisplaySettingsA", {mode, 0}) == 0);
        set(0x400000, 0, 0, 0, 1); CHECK(call("user32.dll", "ChangeDisplaySettingsA", {mode, 0}) == 0);
        set(0x80000 | 0x100000, 0, 1024, 768, 0); CHECK(call("user32.dll", "ChangeDisplaySettingsA", {mode, 0}) == uint32_t(-2));
        set(0x40000, 16, 0, 0, 0); CHECK(call("user32.dll", "ChangeDisplaySettingsA", {mode, 0}) == uint32_t(-2));
        set(0x400000, 0, 0, 0, 144); CHECK(call("user32.dll", "ChangeDisplaySettingsA", {mode, 0}) == uint32_t(-2));
        mem.w(mode + 36, 44, 2); CHECK(call("user32.dll", "ChangeDisplaySettingsA", {mode, 0}) == uint32_t(-5));
        host.system_metrics = nullptr;
    }

    // user32: cursor, capture, input and window-info routes need the host window records; without them they fail 120.
    {
        CHECK(call("user32.dll", "SetCursorPos", {10, 20}) == 0 && error() == 120);
        CHECK(call("user32.dll", "ReleaseCapture", {}) == 0 && error() == 120);
        CHECK(call("user32.dll", "WaitMessage", {}) == 0 && error() == 120);
        CHECK(call("user32.dll", "SetCapture", {0x1234}) == 0 && error() == 1400);
        CHECK(call("user32.dll", "GetWindowInfo", {0x1234, 0x7500}) == 0 && error() == 1400);
        const uint32_t tme = 0x7500; mem.w32(tme, 12); CHECK(call("user32.dll", "TrackMouseEvent", {tme}) == 0 && error() == 87);
        mem.w32(tme, 16); mem.w32(tme + 4, 0x40000000u); CHECK(call("user32.dll", "TrackMouseEvent", {tme}) == 0 && error() == 120);
        const uint32_t info = 0x7600; mem.w32(info, 16); CHECK(call("user32.dll", "GetCursorInfo", {info}) == 0 && error() == 87);
        mem.w32(info, 20); CHECK(call("user32.dll", "GetCursorInfo", {info}) == 0 && error() == 120);
        CHECK(call("user32.dll", "SendInput", {1, 0x7700, 28}) == 0 && error() == 120);
        CHECK(call("user32.dll", "SendInput", {1, 0x7700, 20}) == 0 && error() == 87);
        CHECK(call("user32.dll", "SendInput", {0, 0x7700, 28}) == 0 && error() == 87);
        CHECK(call("user32.dll", "SendInput", {1, 0, 28}) == 0 && error() == 87);

        std::string last; std::vector<uint8_t> input_seen;
        host.window_call = [&](Host::WindowCall& q) {
            last = q.name; q.supported = true; q.result = 1;
            if (q.name == "SendInput") { input_seen = q.input; q.result = q.args[0]; }
            if (q.name == "TrackMouseEvent") { q.args[0] = 0x2; q.args[1] = 0; q.args[2] = 400; }
            if (q.name == "GetCursorInfo") { q.args[0] = 1; q.args[1] = 0; q.args[2] = 640; q.args[3] = 480; } };
        CHECK(call("user32.dll", "SetCursorPos", {10, 20}) == 1 && last == "SetCursorPos");
        CHECK(call("user32.dll", "ReleaseCapture", {}) == 1 && last == "ReleaseCapture");
        uint8_t inputs[56]; for (size_t i = 0; i < sizeof(inputs); ++i) inputs[i] = uint8_t(i); mem.write_bytes(0x7700, inputs, sizeof(inputs));
        CHECK(call("user32.dll", "SendInput", {2, 0x7700, 28}) == 2 && input_seen.size() == 56 && !memcmp(input_seen.data(), inputs, 56));
        mem.w32(tme + 4, 0x40000000u); CHECK(call("user32.dll", "TrackMouseEvent", {tme}) == 1 && mem.r32(tme + 4) == 2 && mem.r32(tme + 12) == 400);
        CHECK(call("user32.dll", "GetCursorInfo", {info}) == 1 && mem.r32(info + 4) == 1 && mem.r32(info + 12) == 640 && mem.r32(info + 16) == 480);
        mem.w32(0x1024, 0); host.timers.clear();
        host.timers.emplace_back(); last.clear(); CHECK(call("user32.dll", "WaitMessage", {}) == 1 && last.empty());  // a guest timer is outstanding
        host.timers.clear(); host.thread_messages[0].push_back({}); CHECK(call("user32.dll", "WaitMessage", {}) == 1 && last.empty());
        host.thread_messages.clear(); CHECK(call("user32.dll", "WaitMessage", {}) == 1 && last == "WaitMessage");
        host.window_call = nullptr;
        uint32_t win = host.map_native_window(0x5555, 1);
        host.window_meta[win].class_name = u"OwnedClass";
        host.window_class_atoms[0xC001] = u"OwnedClass";
        host.window_call = [&](Host::WindowCall& q) {
            q.supported = true; q.result = 1;
            if (q.name == "GetWindowRect") { int32_t rc[4] = {100, 100, 916, 739}; q.output.resize(16); memcpy(q.output.data(), rc, 16); }
            else if (q.name == "GetClientRect") { int32_t rc[4] = {0, 0, 800, 600}; q.output.resize(16); memcpy(q.output.data(), rc, 16); }
            else if (q.name == "ClientToScreen") { int32_t pt[2] = {108, 131}; q.output.resize(8); memcpy(q.output.data(), pt, 8); }
            else if (q.name == "GetWindowLongW") q.result = int32_t(q.args[1]) == -16 ? 0x10CF0000u : 0x100u;
            else if (q.name == "GetActiveWindow") q.result = 0x5555;
        };
        const uint32_t wi = 0x7800;
        CHECK(call("user32.dll", "GetWindowInfo", {win, wi}) == 1);
        CHECK(mem.r32(wi) == 60 && mem.r32(wi + 4) == 100 && mem.r32(wi + 8) == 100 && mem.r32(wi + 12) == 916 && mem.r32(wi + 16) == 739);
        CHECK(mem.r32(wi + 20) == 108 && mem.r32(wi + 24) == 131 && mem.r32(wi + 28) == 908 && mem.r32(wi + 32) == 731);
        CHECK(mem.r32(wi + 36) == 0x10CF0000u && mem.r32(wi + 40) == 0x100u && mem.r32(wi + 44) == 1);
        CHECK(mem.r32(wi + 48) == 8 && mem.r32(wi + 52) == 8 && mem.r(wi + 56, 2) == 0xC001 && mem.r(wi + 58, 2) == 0x0400);
        host.window_call = nullptr; host.window_meta.erase(win); host.window_class_atoms.erase(0xC001);
    }

    // shell32: no drop target exists; PIDLs are guest heap items; unknown folders and foreign PIDLs are refused.
    {
        CHECK(call("shell32.dll", "DragQueryFileA", {0x1234, 0xffffffffu, 0, 0}) == 0 && call("shell32.dll", "DragQueryFileA", {0x1234, 0, 0x7000, 260}) == 0);
        const uint32_t out = 0x7800; mem.w32(out, 0xdead);
        CHECK(call("shell32.dll", "SHGetSpecialFolderLocation", {0, 5, out}) == 0x80004005u && mem.r32(out) == 0);
        CHECK(call("shell32.dll", "SHGetSpecialFolderLocation", {0, 5, 0}) == 0x80070057u);
        const std::u16string folder = u"C:\\Users\\owned\\Documents"; const uint32_t item = uint32_t(6 + (folder.size() + 1) * 2), pidl = guest.heap.alloc(item + 2);
        mem.w(pidl, item, 2); mem.write_bytes(pidl + 2, "XNPD", 4); for (size_t i = 0; i <= folder.size(); ++i) mem.w(pidl + 6 + uint32_t(i * 2), i < folder.size() ? folder[i] : 0, 2); mem.w(pidl + item, 0, 2);
        const uint32_t path = 0x7900;
        CHECK(call("shell32.dll", "SHGetPathFromIDListA", {pidl, path}) == 1 && guest.str(path) == "C:\\Users\\owned\\Documents");
        CHECK(!is_free(pidl) && call("ole32.dll", "CoTaskMemFree", {pidl}) == 0 && is_free(pidl));
        mem.w8(path, 'x'); CHECK(call("shell32.dll", "SHGetPathFromIDListA", {0, path}) == 0 && mem.r8(path) == 0);
        const uint32_t foreign = guest.heap.alloc(32); mem.w(foreign, 10, 2); mem.w32(foreign + 2, 0x11111111u);
        mem.w8(path, 'x'); CHECK(call("shell32.dll", "SHGetPathFromIDListA", {foreign, path}) == 0 && mem.r8(path) == 0);
        CHECK(call("shell32.dll", "SHGetPathFromIDListA", {foreign, 0}) == 0);
    }

    // shlwapi: PathAppend skips leading backslashes, keeps an absolute suffix, canonicalizes and fails at MAX_PATH.
    {
        const uint32_t dst = 0x7000, big = 0x9000;
        auto append_a = [&](const char* base, const char* leaf, uint32_t& ret) {
            const std::string b = base; mem.write_bytes(dst, b.c_str(), uint32_t(b.size() + 1)); ret = call("shlwapi.dll", "PathAppendA", {dst, guest.put_str(leaf)}); return guest.str(dst); };
        uint32_t ret = 0;
        CHECK(append_a("C:\\a\\b", "..\\c", ret) == "C:\\a\\c" && ret == 1);
        CHECK(append_a("C:\\a\\\\b", "..\\c", ret) == "C:\\a\\c" && ret == 1);
        CHECK(append_a("C:\\a\\\\", "..\\b", ret) == "C:\\b" && ret == 1);
        CHECK(append_a("C:\\a", "/b", ret) == "C:\\a\\/b" && ret == 1);
        CHECK(append_a(("C:\\" + std::string(150, 'a')).c_str(), ("..\\" + std::string(150, 'b')).c_str(), ret) == "C:\\" + std::string(150, 'b') && ret == 1);
        CHECK(append_a("C:\\a\\", "\\b", ret) == "C:\\a\\b" && ret == 1);
        CHECK(append_a("C:\\a", ".\\b\\.\\c", ret) == "C:\\a\\b\\c" && ret == 1);
        CHECK(append_a("C:\\a", "D:\\z", ret) == "D:\\z" && ret == 1);
        CHECK(append_a("C:\\a", "..\\..\\..\\b", ret) == "C:\\b" && ret == 1);
        CHECK(append_a("C:\\a", "dir\\", ret) == "C:\\a\\dir\\" && ret == 1);
        CHECK(append_a("\\\\srv\\share\\x", "..\\..\\..\\y", ret) == "\\\\srv\\share\\y" && ret == 1);
        CHECK(append_a("", "name", ret) == "name" && ret == 1);
        CHECK(append_a("C:\\a", "", ret) == "C:\\a" && ret == 1);
        mem.w32(dst, 0); CHECK(call("shlwapi.dll", "PathAppendA", {0, dst}) == 0 && call("shlwapi.dll", "PathAppendA", {dst, 0}) == 0);
        std::string long_leaf(300, 'x'); mem.write_bytes(dst, "C:\\a", 5);
        CHECK(call("shlwapi.dll", "PathAppendA", {dst, guest.put_str(long_leaf)}) == 0 && mem.r8(dst) == 0);
        const uint32_t wide_base = guest.put_wstr(u"C:\\a\\b"); mem.write_bytes(big, mem.read_bytes(wide_base, 14).data(), 14); mem.w(big + 12, 0, 2);
        CHECK(call("shlwapi.dll", "PathAppendW", {big, guest.put_wstr(u"..\\c\\\u00e9")}) == 1 && guest.wstr(big) == u"C:\\a\\c\\\u00e9");
        mem.write_bytes(big, mem.read_bytes(wide_base, 14).data(), 14); mem.w(big + 12, 0, 2);
        CHECK(call("shlwapi.dll", "PathAppendW", {big, guest.put_wstr(std::u16string(300, u'x'))}) == 0 && mem.r(big, 2) == 0);
    }

    // advapi32: absolute security descriptors and the legacy registry opens.
    {
        const uint32_t sd = 0x7a00; mem.w32(sd + 4, 0xffffffffu);
        CHECK(call("advapi32.dll", "InitializeSecurityDescriptor", {sd, 2}) == 0 && error() == 1305);
        CHECK(call("advapi32.dll", "InitializeSecurityDescriptor", {0, 1}) == 0 && error() == 87);
        CHECK(call("advapi32.dll", "InitializeSecurityDescriptor", {sd, 1}) == 1 && mem.r8(sd) == 1 && mem.r8(sd + 1) == 0 && mem.r(sd + 2, 2) == 0 && mem.r32(sd + 4) == 0 && mem.r32(sd + 16) == 0);
        CHECK(call("advapi32.dll", "SetSecurityDescriptorDacl", {sd, 1, 0x7b00, 0}) == 1 && mem.r(sd + 2, 2) == 0x4 && mem.r32(sd + 16) == 0x7b00);
        CHECK(call("advapi32.dll", "SetSecurityDescriptorDacl", {sd, 1, 0x7b00, 1}) == 1 && mem.r(sd + 2, 2) == 0xC);
        CHECK(call("advapi32.dll", "SetSecurityDescriptorDacl", {sd, 1, 0x7b00, 0}) == 1 && mem.r(sd + 2, 2) == 0x4);
        CHECK(call("advapi32.dll", "SetSecurityDescriptorDacl", {sd, 0, 0, 0}) == 1 && mem.r(sd + 2, 2) == 0);
        mem.w(sd + 2, 0x8000, 2); CHECK(call("advapi32.dll", "SetSecurityDescriptorDacl", {sd, 1, 0, 0}) == 0 && error() == 1338);
        mem.w8(sd, 2); CHECK(call("advapi32.dll", "SetSecurityDescriptorDacl", {sd, 1, 0, 0}) == 0 && error() == 1305);
        CHECK(call("advapi32.dll", "SetSecurityDescriptorDacl", {0, 1, 0, 0}) == 0 && error() == 87);

        const uint32_t out = 0x7c00; mem.w32(out, 0);
        CHECK(call("advapi32.dll", "RegOpenKeyA", {0x80000002u, 0, out}) == 0 && mem.r32(out) == 0x80000002u);
        mem.w32(out, 0); CHECK(call("advapi32.dll", "RegOpenKeyA", {0x80000001u, guest.put_str(""), out}) == 0 && mem.r32(out) == 0x80000001u);
        CHECK(call("advapi32.dll", "RegOpenKeyA", {0x12345678u, 0, out}) == 6);
        CHECK(call("advapi32.dll", "RegOpenKeyA", {0x80000002u, 0, 0}) == 87);
        uint32_t sub = guest.put_str("SOFTWARE\\Owned");
        const uint32_t via_a = call("advapi32.dll", "RegOpenKeyA", {0x80000002u, sub, out});
        const uint32_t via_ex = call("advapi32.dll", "RegOpenKeyExA", {0x80000002u, sub, 0, 0x02000000u, out});
        CHECK(via_a == via_ex);
        const uint32_t name = 0x7d00, size = 0x7e00;
        mem.w32(size, 260); const uint32_t enum_ex = call("advapi32.dll", "RegEnumKeyExA", {0x80000002u, 0, name, size, 0, 0, 0, 0});
        CHECK(call("advapi32.dll", "RegEnumKeyA", {0x80000002u, 0, name, 260}) == enum_ex);
        CHECK(call("advapi32.dll", "RegEnumKeyA", {0x12345678u, 0, name, 260}) == call("advapi32.dll", "RegEnumKeyExA", {0x12345678u, 0, name, size, 0, 0, 0, 0}));
    }

    // powrprof: only ProcessorInformation can be asked, and only where the native call exists; no data is made up.
    {
        const uint32_t buffer = 0x7f00;
        CHECK(call("powrprof.dll", "CallNtPowerInformation", {5, 0, 0, buffer, 24}) == 0xC0000002u);
        CHECK(call("powrprof.dll", "CallNtPowerInformation", {11, 0, 0, 0, 24}) == 0xC0000023u);
        CHECK(call("powrprof.dll", "CallNtPowerInformation", {11, 0, 0, buffer, 23}) == 0xC0000023u);
#if !defined(_WIN32)
        CHECK(call("powrprof.dll", "CallNtPowerInformation", {11, 0, 0, buffer, 24}) == 0xC0000002u);
#endif
    }

    // ws2_32 getaddrinfo/freeaddrinfo: IPv4 only, one addrinfo per address and socket type, released as a chain.
    {
        const uint32_t res = 0x8200; auto field = [&](uint32_t ai, uint32_t offset) { return mem.r32(ai + offset); };
        uint32_t node = guest.put_str("192.168.1.9"), service = guest.put_str("8080");
        CHECK(call("ws2_32.dll", "getaddrinfo", {node, service, 0, res}) == 10093 && error() == 10093 && mem.r32(res) == 0);
        host.wsa_startup_count = 1;
        CHECK(call("ws2_32.dll", "getaddrinfo", {node, service, 0, 0}) == 11003);
        CHECK(call("ws2_32.dll", "getaddrinfo", {0, 0, 0, res}) == 11001);
        CHECK(call("ws2_32.dll", "getaddrinfo", {node, service, 0, res}) == 0);
        uint32_t tcp = mem.r32(res), udp = tcp ? field(tcp, 28) : 0;
        CHECK(tcp && udp && field(udp, 28) == 0);
        if (tcp && udp) {
            CHECK(field(tcp, 4) == 2 && field(tcp, 8) == 1 && field(tcp, 12) == 6 && field(tcp, 16) == 16 && field(tcp, 20) == 0);
            CHECK(field(udp, 4) == 2 && field(udp, 8) == 2 && field(udp, 12) == 17);
            const uint32_t sa = field(tcp, 24); CHECK(mem.r(sa, 2) == 2 && mem.r8(sa + 2) == 0x1F && mem.r8(sa + 3) == 0x90);
            CHECK(mem.r8(sa + 4) == 192 && mem.r8(sa + 5) == 168 && mem.r8(sa + 6) == 1 && mem.r8(sa + 7) == 9);
            CHECK(!is_free(tcp) && !is_free(udp) && call("ws2_32.dll", "freeaddrinfo", {tcp}) == 0 && is_free(tcp) && is_free(udp));
        }
        uint32_t hints = 0x8300; uint8_t zero[32]{}; mem.write_bytes(hints, zero, sizeof(zero));
        mem.w32(hints + 8, 2); CHECK(call("ws2_32.dll", "getaddrinfo", {node, service, hints, res}) == 0);
        uint32_t only = mem.r32(res); CHECK(only && field(only, 8) == 2 && field(only, 12) == 17 && field(only, 28) == 0); call("ws2_32.dll", "freeaddrinfo", {only});
        mem.w32(hints + 8, 9); CHECK(call("ws2_32.dll", "getaddrinfo", {node, service, hints, res}) == 10044 && mem.r32(res) == 0);
        mem.w32(hints, 0); mem.w32(hints + 4, 0); mem.w32(hints + 8, 0); mem.w32(hints + 12, 6);
        CHECK(call("ws2_32.dll", "getaddrinfo", {node, service, hints, res}) == 0);
        only = mem.r32(res); CHECK(only && field(only, 0) == 0 && field(only, 8) == 1 && field(only, 12) == 6 && field(only, 28) == 0); call("ws2_32.dll", "freeaddrinfo", {only});
        mem.w32(hints + 12, 17);
        CHECK(call("ws2_32.dll", "getaddrinfo", {node, service, hints, res}) == 0);
        only = mem.r32(res); CHECK(only && field(only, 0) == 0 && field(only, 8) == 2 && field(only, 12) == 17 && field(only, 28) == 0); call("ws2_32.dll", "freeaddrinfo", {only});
        mem.w32(hints + 12, 99);
        CHECK(call("ws2_32.dll", "getaddrinfo", {node, service, hints, res}) == 10043 && mem.r32(res) == 0);
        mem.w32(hints + 8, 1); mem.w32(hints + 12, 17);
        CHECK(call("ws2_32.dll", "getaddrinfo", {node, service, hints, res}) == 10043 && mem.r32(res) == 0);
        mem.w32(hints, 2); mem.w32(hints + 8, 1); mem.w32(hints + 12, 0);
        CHECK(call("ws2_32.dll", "getaddrinfo", {node, guest.put_str(""), hints, res}) == 0);
        only = mem.r32(res); CHECK(only && field(only, 0) == 0 && mem.r8(field(only, 24) + 2) == 0 && mem.r8(field(only, 24) + 3) == 0); call("ws2_32.dll", "freeaddrinfo", {only});
        mem.w32(hints, 0); mem.w32(hints + 12, 0);
        mem.w32(hints + 8, 1); mem.w32(hints + 4, 23); CHECK(call("ws2_32.dll", "getaddrinfo", {node, service, hints, res}) == 10047);
        mem.w32(hints + 4, 0); mem.w32(hints, 1);  // AI_PASSIVE
        CHECK(call("ws2_32.dll", "getaddrinfo", {0, service, hints, res}) == 0);
        only = mem.r32(res); CHECK(only && mem.r32(field(only, 24) + 4) == 0); call("ws2_32.dll", "freeaddrinfo", {only});
        mem.w32(hints, 0); CHECK(call("ws2_32.dll", "getaddrinfo", {0, service, hints, res}) == 0);
        only = mem.r32(res); CHECK(only && mem.r32(field(only, 24) + 4) == 0x0100007Fu); call("ws2_32.dll", "freeaddrinfo", {only});
        mem.w32(hints, 2); CHECK(call("ws2_32.dll", "getaddrinfo", {0, service, hints, res}) == 10022);
        mem.w32(hints, 4); CHECK(call("ws2_32.dll", "getaddrinfo", {guest.put_str("example.test"), service, hints, res}) == 11001);
        mem.w32(hints, 0); CHECK(call("ws2_32.dll", "getaddrinfo", {node, guest.put_str("http"), hints, res}) == 10109);
        CHECK(call("ws2_32.dll", "getaddrinfo", {node, guest.put_str("70000"), hints, res}) == 10109);
        CHECK(call("ws2_32.dll", "getaddrinfo", {guest.put_str("999.1.1.1"), service, hints, res}) == 11003);  // not dotted-quad and no resolver

        bool resolved = true;
        host.socket_call = [&](Host::SocketCall& q) {
            q.supported = true; if (q.kind != Host::SocketCall::Kind::GetHostByName) return;
            if (!resolved) { q.result = -1; q.last_error = 11001; return; }
            q.result = 0; q.name = "canon.example.test"; q.host_addrtype = 2; q.host_length = 4; q.host_addrs = {{10, 1, 2, 3}, {10, 1, 2, 4}}; };
        mem.w32(hints, 2); mem.w32(hints + 8, 1);  // AI_CANONNAME, SOCK_STREAM
        CHECK(call("ws2_32.dll", "getaddrinfo", {guest.put_str("alias.test"), service, hints, res}) == 0);
        uint32_t a = mem.r32(res), b = a ? field(a, 28) : 0;
        CHECK(a && b && field(b, 28) == 0 && field(a, 20) != 0 && guest.str(field(a, 20)) == "canon.example.test" && field(b, 20) == 0);
        if (a && b) CHECK(mem.r8(field(a, 24) + 7) == 3 && mem.r8(field(b, 24) + 7) == 4);
        call("ws2_32.dll", "freeaddrinfo", {a});
        resolved = false; CHECK(call("ws2_32.dll", "getaddrinfo", {guest.put_str("alias.test"), service, hints, res}) == 11001 && mem.r32(res) == 0);
        host.socket_call = nullptr; host.wsa_startup_count = 0;
        CHECK(call("ws2_32.dll", "freeaddrinfo", {0}) == 0);
    }

    // wsock32: Winsock 1.1 ordinals and exports, over the ws2_32 routes; IPPROTO_IP option numbers are translated.
    {
        const char* w = "wsock32.dll";
        CHECK(ordinal(w, 1) == "accept" && ordinal(w, 10) == "inet_addr" && ordinal(w, 11) == "inet_ntoa" && ordinal(w, 12) == "ioctlsocket" && ordinal(w, 23) == "socket");
        CHECK(ordinal(w, 52) == "gethostbyname" && ordinal(w, 57) == "gethostname" && ordinal(w, 111) == "wsagetlasterror" && ordinal(w, 115) == "wsastartup" && ordinal(w, 151) == "__wsafdisset");
        CHECK(ordinal("ws2_32.dll", 11) == "inet_addr" && ordinal("ws2_32.dll", 12) == "inet_ntoa" && ordinal("ws2_32.dll", 10) == "ioctlsocket");
        for (const auto& entry : reg.ordinals) if (entry.first.first == w) {
            auto here = reg.map.find({w, entry.second}), there = reg.map.find({"ws2_32.dll", entry.second});
            CHECK(here != reg.map.end() && there != reg.map.end() && here->second.argc == there->second.argc && here->second.conv == there->second.conv);
        }
        std::vector<std::pair<uint32_t, uint32_t>> seen;  // level, option as the host receives them
        host.socket_call = [&](Host::SocketCall& q) { q.supported = true; if (q.kind == Host::SocketCall::Kind::SetSockOpt || q.kind == Host::SocketCall::Kind::GetSockOpt) seen.push_back({q.args[0], q.args[1]}); q.result = 0; };
        const uint32_t value = 0x8400, length = 0x8410; mem.w32(value, 5); mem.w32(length, 4);
        const std::pair<uint32_t, uint32_t> map11[] = {{1, 1}, {2, 9}, {3, 10}, {4, 11}, {5, 12}, {6, 13}, {7, 4}, {8, 3}, {9, 14}};
        for (const auto& option : map11) {
            seen.clear(); call(w, "setsockopt", {0x41000001u, 0, option.first, value, 4});
            CHECK(seen.size() == 1 && seen[0].first == 0 && seen[0].second == option.second);
            CHECK(mem.r32(cpu.reg[ESP] + 12) == option.first);  // the guest's own argument is left as it was
        }
        seen.clear(); call(w, "setsockopt", {0x41000001u, 0xffff, 7, value, 4}); CHECK(seen.size() == 1 && seen[0].first == 0xffff && seen[0].second == 7);
        seen.clear(); call(w, "setsockopt", {0x41000001u, 0, 12, value, 4}); CHECK(seen.size() == 1 && seen[0].second == 12);
        seen.clear(); call(w, "getsockopt", {0x41000001u, 0, 7, value, length}); CHECK(seen.size() == 1 && seen[0].second == 4);
        host.socket_call = nullptr;
    }

    std::printf("x86-owned-routes: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
