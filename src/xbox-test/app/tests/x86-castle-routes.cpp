// SPDX-License-Identifier: GPL-3.0-or-later
// ASan+UBSan offline contract test for x86_castle_and_sys.h
// Directly invokes register_castle_and_sys on a real Guest and checks all 72 routes
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>
#include "../host/x86/x86_guest.h"
#include "../host/x86/x86_castle_and_sys.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { \
    ++checks; \
    if (!(value)) { \
        ++failures; \
        std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); \
    } \
} while (0)

static void write_pe32_with_icons(Memory& mem, uint32_t base, uint32_t icon_count) {
    mem.map(base, 0x2000, PROT_R | PROT_W);
    std::vector<uint8_t> z(0x2000, 0);
    mem.write_bytes(base, z.data(), uint32_t(z.size()));
    mem.w8(base + 0, 'M');
    mem.w8(base + 1, 'Z');
    mem.w32(base + 0x3c, 0x80);
    const uint32_t nt = base + 0x80;
    mem.w32(nt, 0x00004550u);  // "PE\0\0"
    const uint32_t opt = nt + 24;
    mem.w32(opt + 56, 0x2000);   // SizeOfImage
    mem.w32(opt + 92, 16);       // NumberOfRvaAndSizes
    mem.w32(opt + 112, 0x1000);  // resource dir RVA
    mem.w32(opt + 116, 0x400);   // resource dir size
    if (icon_count == 0) return;

    const uint32_t rsrc = base + 0x1000;
    // Root directory: 1 ID entry for RT_GROUP_ICON (14) -> subdir at 0x18
    mem.w(rsrc + 14, 1, 2);
    mem.w32(rsrc + 16, 14);
    mem.w32(rsrc + 20, 0x80000018u);
    // Subdirectory at 0x18 with icon_count entries
    mem.w(rsrc + 0x18 + 14, uint16_t(icon_count), 2);
    for (uint32_t i = 0; i < icon_count; ++i) {
        mem.w32(rsrc + 0x18 + 16 + i * 8, i + 1);
        mem.w32(rsrc + 0x18 + 16 + i * 8 + 4, 0x80000080u);
    }
}

int main() {
    set_steam_client_registry(1, "steamclient.dll");
    Memory mem;
    mem.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X);
    mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    ThunkTable table;
    Host host;
    Registry reg;
    Guest guest(mem, host, reg);
    guest.cur_teb = 0x1000;
    guest.register_all();

    Cpu cpu(mem, table);
    cpu.reg[ESP] = 0x2f000;
    cpu.fs_base = 0x1000;

    auto err = [&]() { return mem.r32(cpu.fs_base + 0x34); };
    auto call = [&](const char* dll, const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
        auto it = reg.map.find({dll, Registry::key_sym(name)});
        CHECK(it != reg.map.end());
        if (it == reg.map.end()) return 0xdeadbeefu;
        CHECK(it->second.conv == Conv::Stdcall);
        CHECK(it->second.argc == args.size());
        unsigned idx = 0;
        for (uint32_t v : args) mem.w32(cpu.reg[ESP] + 4 + 4 * idx++, v);
        mem.w32(cpu.fs_base + 0x34, 0x12345678u);
        return it->second.fn(cpu);
    };
    auto ordinal = [&](const char* dll, uint16_t ord) -> std::string {
        auto it = reg.ordinals.find({dll, ord});
        return it == reg.ordinals.end() ? std::string() : it->second;
    };

    const uint32_t bad = 0xDEAD0000u;
    const uint32_t scratch = 0x5000u;

    // Verify zero collision with existing DirectInput8Create (registered under _WIN32)
#if defined(_WIN32)
    {
        auto it = reg.map.find({"dinput8.dll", Registry::key_sym("DirectInput8Create")});
        CHECK(it != reg.map.end() && it->second.conv == Conv::Stdcall && it->second.argc == 5);
    }
#endif

    // ---- winhttp.dll (12) ----
    {
        const char* d = "winhttp.dll";
        mem.w32(scratch, 0xCAFEBABEu);
        CHECK(call(d, "WinHttpOpen", {0, 0, 0, 0, 0}) == 0 && err() == 50);
        CHECK(call(d, "WinHttpCloseHandle", {0}) == 0 && err() == 87);
        CHECK(call(d, "WinHttpCloseHandle", {1}) == 0 && err() == 6);
        CHECK(call(d, "WinHttpConnect", {0, 0, 80, 0}) == 0 && err() == 87);
        CHECK(call(d, "WinHttpConnect", {1, 0, 80, 0}) == 0 && err() == 6);
        CHECK(call(d, "WinHttpOpenRequest", {0, 0, 0, 0, 0, 0, 0}) == 0 && err() == 87);
        CHECK(call(d, "WinHttpOpenRequest", {1, 0, 0, 0, 0, 0, 0}) == 0 && err() == 6);
        CHECK(call(d, "WinHttpAddRequestHeaders", {1, 0, 0, 0}) == 0 && err() == 6);
        CHECK(call(d, "WinHttpSendRequest", {1, 0, 0, 0, 0, 0, 0}) == 0 && err() == 6);
        CHECK(call(d, "WinHttpReceiveResponse", {1, 0}) == 0 && err() == 6);
        CHECK(call(d, "WinHttpQueryDataAvailable", {1, scratch}) == 0 && err() == 6 && mem.r32(scratch) == 0);
        CHECK(call(d, "WinHttpQueryDataAvailable", {0, bad}) == 0 && err() == 87);
        mem.w32(scratch, 99);
        CHECK(call(d, "WinHttpQueryHeaders", {1, 0, 0, 0, scratch, 0}) == 0 && err() == 6 && mem.r32(scratch) == 0);
        mem.w32(scratch, 77);
        CHECK(call(d, "WinHttpReadData", {1, 0, 16, scratch}) == 0 && err() == 6 && mem.r32(scratch) == 0);
        CHECK(call(d, "WinHttpReadData", {1, 0, 16, bad}) == 0 && err() == 6);
        CHECK(call(d, "WinHttpSetStatusCallback", {1, 0, 0, 0}) == 0xFFFFFFFFu && err() == 6);
        CHECK(call(d, "WinHttpSetStatusCallback", {0, 0, 0, 0}) == 0xFFFFFFFFu && err() == 87);
        CHECK(call(d, "WinHttpSetTimeouts", {1, 1000, 1000, 1000, 1000}) == 0 && err() == 6);
    }

    // ---- setupapi.dll (7) ----
    {
        const char* d = "setupapi.dll";
        uint32_t set1 = call(d, "SetupDiGetClassDevsA", {0, 0, 0, 0});
        CHECK(set1 != 0xFFFFFFFFu && set1 != 0 && err() == 0);
        uint32_t set2 = call(d, "SetupDiGetClassDevsA", {0, 0, 0, 0});
        CHECK(set2 != 0xFFFFFFFFu && set2 != set1);

        mem.w32(scratch, 28);
        CHECK(call(d, "SetupDiEnumDeviceInfo", {set1, 0, scratch}) == 0 && err() == 259);
        mem.w32(scratch, 20);  // wrong cbSize
        CHECK(call(d, "SetupDiEnumDeviceInfo", {set1, 0, scratch}) == 0 && err() == 1784);
        CHECK(call(d, "SetupDiEnumDeviceInfo", {set1, 0, bad}) == 0 && err() == 1784);
        CHECK(call(d, "SetupDiEnumDeviceInfo", {0x1234, 0, scratch}) == 0 && err() == 6);

        uint32_t guid = scratch + 0x40;
        mem.w32(scratch, 28);
        CHECK(call(d, "SetupDiEnumDeviceInterfaces", {set1, 0, guid, 0, scratch}) == 0 && err() == 259);
        CHECK(call(d, "SetupDiEnumDeviceInterfaces", {set1, 0, bad, 0, scratch}) == 0 && err() == 1784);
        mem.w32(scratch, 12);
        CHECK(call(d, "SetupDiEnumDeviceInterfaces", {set1, 0, guid, 0, scratch}) == 0 && err() == 1784);
        CHECK(call(d, "SetupDiEnumDeviceInterfaces", {0x1234, 0, guid, 0, scratch}) == 0 && err() == 6);

        mem.w32(scratch, 55);
        CHECK(call(d, "SetupDiGetDeviceInstanceIdA", {set1, 0, 0, 0, scratch}) == 0 && err() == 87 && mem.r32(scratch) == 0);
        CHECK(call(d, "SetupDiGetDeviceInstanceIdA", {0x1234, 0, 0, 0, bad}) == 0 && err() == 6);
        mem.w32(scratch, 55);
        CHECK(call(d, "SetupDiGetDeviceInterfaceDetailA", {set1, 0, 0, 0, scratch, 0}) == 0 && err() == 87 && mem.r32(scratch) == 0);
        CHECK(call(d, "SetupDiGetDeviceInterfaceDetailA", {0x1234, 0, 0, 0, 0, 0}) == 0 && err() == 6);
        mem.w32(scratch, 55);
        mem.w32(scratch + 4, 66);
        CHECK(call(d, "SetupDiGetDeviceRegistryPropertyA", {set1, 0, 0, scratch, 0, 0, scratch + 4}) == 0 &&
              err() == 87 && mem.r32(scratch) == 0 && mem.r32(scratch + 4) == 0);
        CHECK(call(d, "SetupDiGetDeviceRegistryPropertyA", {0x1234, 0, 0, 0, 0, 0, 0}) == 0 && err() == 6);

        CHECK(call(d, "SetupDiDestroyDeviceInfoList", {set1}) == 1 && err() == 0);
        CHECK(call(d, "SetupDiDestroyDeviceInfoList", {set1}) == 0 && err() == 6);
        CHECK(call(d, "SetupDiDestroyDeviceInfoList", {set2}) == 1 && err() == 0);

        // Verify the 64-set cap
        std::vector<uint32_t> sets;
        for (int i = 0; i < 64; ++i) sets.push_back(call(d, "SetupDiGetClassDevsA", {0, 0, 0, 0}));
        CHECK(sets.back() != 0xFFFFFFFFu);
        CHECK(call(d, "SetupDiGetClassDevsA", {0, 0, 0, 0}) == 0xFFFFFFFFu && err() == 8);
        for (uint32_t h : sets) CHECK(call(d, "SetupDiDestroyDeviceInfoList", {h}) == 1);
    }

    // ---- hid.dll (2) ----
    {
        const char* d = "hid.dll";
        static constexpr uint8_t want[16] = {
            0xB2, 0x55, 0x1E, 0x4D, 0x6F, 0xF1, 0xCF, 0x11,
            0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30
        };
        call(d, "HidD_GetHidGuid", {scratch});
        auto got = mem.read_bytes(scratch, 16);
        CHECK(std::memcmp(got.data(), want, 16) == 0);
        call(d, "HidD_GetHidGuid", {0});
        CHECK(err() == 87);
        call(d, "HidD_GetHidGuid", {bad});
        CHECK(err() == 87);
        CHECK(call(d, "HidD_GetSerialNumberString", {1, scratch, 64}) == 0 && err() == 6);
    }

    // ---- wtsapi32.dll (2) ----
    {
        const char* d = "wtsapi32.dll";
        CHECK(call(d, "WTSRegisterSessionNotification", {0, 0}) == 0 && err() == 1400);
        CHECK(call(d, "WTSRegisterSessionNotification", {0x100, 0}) == 0 && err() == 50);
        CHECK(call(d, "WTSUnRegisterSessionNotification", {0}) == 0 && err() == 1400);
        CHECK(call(d, "WTSUnRegisterSessionNotification", {0x100}) == 0 && err() == 50);
    }

    // ---- shell32.dll (7 named + 4 ordinals) ----
    {
        const char* d = "shell32.dll";
        CHECK(ordinal(d, 2) == "shchangenotifyregister");
        CHECK(ordinal(d, 4) == "shchangenotifyderegister");
        CHECK(ordinal(d, 644) == "shchangenotification_lock");
        CHECK(ordinal(d, 645) == "shchangenotification_unlock");

        uint32_t path_in = guest.put_wstr(u"C:\\Games\\Castle");
        uint32_t ppidl = scratch, attrs = scratch + 4, out_w = scratch + 0x100;
        mem.w32(attrs, 0xFF);
        CHECK(call(d, "SHParseDisplayName", {path_in, 0, ppidl, 0xFFFFFFFFu, attrs}) == 0);
        uint32_t pidl = mem.r32(ppidl);
        CHECK(pidl != 0 && mem.r32(attrs) == 0);
        CHECK(call(d, "SHGetPathFromIDListW", {pidl, out_w}) == 1 && guest.wstr(out_w) == u"C:\\Games\\Castle");
        guest.heap.release(pidl);

        CHECK(call(d, "SHParseDisplayName", {0, 0, ppidl, 0, 0}) == 0x80070057u && mem.r32(ppidl) == 0);
        CHECK(call(d, "SHParseDisplayName", {path_in, 0, bad, 0, 0}) == 0x80004003u);
        CHECK(call(d, "SHParseDisplayName", {guest.put_wstr(u""), 0, ppidl, 0, 0}) == 0x80070057u);

        // Bad / non-XNPD PIDLs must fail and clear output
        mem.w(out_w, u'X', 2);
        CHECK(call(d, "SHGetPathFromIDListW", {0, out_w}) == 0 && mem.r(out_w, 2) == 0);
        mem.w(out_w, u'X', 2);
        CHECK(call(d, "SHGetPathFromIDListW", {bad, out_w}) == 0 && mem.r(out_w, 2) == 0);
        uint32_t bogus = scratch + 0x400;
        mem.w(bogus, 10, 2);
        mem.write_bytes(bogus + 2, "NOPE", 4);
        CHECK(call(d, "SHGetPathFromIDListW", {bogus, out_w}) == 0 && mem.r(out_w, 2) == 0);
        CHECK(call(d, "SHGetPathFromIDListW", {bogus, bad}) == 0);

        uint32_t riid = scratch + 0x40, ppv = scratch + 0x80;
        mem.w32(ppv, 0x1111);
        CHECK(call(d, "SHCreateItemFromIDList", {bogus, riid, ppv}) == 0x80004001u && mem.r32(ppv) == 0);
        CHECK(call(d, "SHCreateItemFromIDList", {0, riid, ppv}) == 0x80070057u);
        CHECK(call(d, "SHCreateItemFromIDList", {bogus, riid, bad}) == 0x80004003u);
        mem.w32(ppv, 0x2222);
        CHECK(call(d, "SHCreateItemFromParsingName", {path_in, 0, riid, ppv}) == 0x80004001u && mem.r32(ppv) == 0);
        CHECK(call(d, "SHCreateItemFromParsingName", {0, 0, riid, ppv}) == 0x80070057u);
        CHECK(call(d, "SHCreateItemFromParsingName", {path_in, 0, bad, ppv}) == 0x80070057u);
        CHECK(call(d, "SHCreateItemFromParsingName", {path_in, 0, riid, bad}) == 0x80004003u);

        CHECK(call(d, "SHBrowseForFolderW", {0}) == 0);
        CHECK(call(d, "Shell_NotifyIconW", {0, 0}) == 0 && err() == 87);
        CHECK(call(d, "Shell_NotifyIconW", {0, scratch}) == 0 && err() == 50);

        // ExtractIconW with synthetic PE32 containing 2 RT_GROUP_ICON entries
        write_pe32_with_icons(mem, 0x00400000u, 2);
        guest.exe_path = "C:\\game\\castle.exe";
        guest.image_base = 0x00400000u;
        guest.image_size = 0x2000u;
        guest.image_entry = 0x00401000u;
        CHECK(call(d, "ExtractIconW", {0, guest.put_wstr(u"castle.exe"), 0xFFFFFFFFu}) == 2 && err() == 0);
        CHECK(call(d, "ExtractIconW", {0, guest.put_wstr(u"castle.exe"), 0}) == 0 && err() == 50);
        CHECK(call(d, "ExtractIconW", {0, guest.put_wstr(u"missing.exe"), 0xFFFFFFFFu}) == 0 && err() == 1813);
        CHECK(call(d, "ExtractIconW", {0, 0, 0}) == 0 && err() == 87);

        CHECK(call(d, "SHChangeNotifyRegister", {0, 0, 0, 0, 0, 0}) == 0 && err() == 50);
        CHECK(call(d, "SHChangeNotifyDeregister", {1}) == 0 && err() == 6);
        mem.w32(scratch, 0xAAAA);
        mem.w32(scratch + 4, 0xBBBB);
        CHECK(call(d, "SHChangeNotification_Lock", {1, 2, scratch, scratch + 4}) == 0 &&
              err() == 6 && mem.r32(scratch) == 0 && mem.r32(scratch + 4) == 0);
        CHECK(call(d, "SHChangeNotification_Unlock", {1}) == 0 && err() == 6);
    }

    // ---- normaliz.dll (1) ----
    {
        const char* d = "normaliz.dll";
        const std::u16string unicode_host = u"b\u00fccher.example";
        const std::u16string want_host = u"xn--bcher-kva.example";
        uint32_t src = guest.put_wstr(unicode_host);
        uint32_t out = scratch + 0x200;
        CHECK(call(d, "IdnToAscii", {0, src, 0xFFFFFFFFu, 0, 0}) == uint32_t(want_host.size() + 1) && err() == 0);
        CHECK(call(d, "IdnToAscii", {0, src, 0xFFFFFFFFu, out, 4}) == 0 && err() == 122);
        CHECK(call(d, "IdnToAscii", {0, src, 0xFFFFFFFFu, out, 64}) == uint32_t(want_host.size() + 1) && err() == 0);
        CHECK(guest.wstr(out) == want_host);

        // Explicit length (no NUL included)
        CHECK(call(d, "IdnToAscii", {0, src, uint32_t(unicode_host.size()), out, 64}) == uint32_t(want_host.size()) && err() == 0);
        // Explicit length including trailing NUL on non-ASCII input
        const std::u16string bucher = u"b\u00fccher";
        const std::u16string bucher_want = u"xn--bcher-kva";
        uint32_t bsrc = guest.put_wstr(bucher);
        CHECK(call(d, "IdnToAscii", {0, bsrc, uint32_t(bucher.size() + 1), out, 64}) == uint32_t(bucher_want.size() + 1) &&
              err() == 0 && guest.wstr(out) == bucher_want);

        // Plain ASCII passthrough and STD3 rule check
        uint32_t ascii_src = guest.put_wstr(u"example.com.");
        CHECK(call(d, "IdnToAscii", {0, ascii_src, 0xFFFFFFFFu, out, 64}) == 13 && guest.wstr(out) == u"example.com.");
        uint32_t bad_std3 = guest.put_wstr(u"bad_host.example");
        CHECK(call(d, "IdnToAscii", {2, bad_std3, 0xFFFFFFFFu, out, 64}) == 0 && err() == 13);
        uint32_t bad_std3_uni = guest.put_wstr(u"\u00fc_x");
        CHECK(call(d, "IdnToAscii", {2, bad_std3_uni, 0xFFFFFFFFu, out, 64}) == 0 && err() == 13);
        uint32_t empty_label = guest.put_wstr(u"a..b");
        CHECK(call(d, "IdnToAscii", {0, empty_label, 0xFFFFFFFFu, out, 64}) == 0 && err() == 13);
        CHECK(call(d, "IdnToAscii", {0, 0, 0xFFFFFFFFu, out, 64}) == 0 && err() == 87);
        CHECK(call(d, "IdnToAscii", {0, src, 0, out, 64}) == 0 && err() == 87);
        CHECK(call(d, "IdnToAscii", {0, src, 0xFFFFFFFFu, 0, 10}) == 0 && err() == 87);

        // Unpaired surrogate must fail
        uint32_t surr = scratch + 0x300;
        mem.w(surr, 0xD800, 2);
        mem.w(surr + 2, 0, 2);
        CHECK(call(d, "IdnToAscii", {0, surr, 0xFFFFFFFFu, out, 64}) == 0 && err() == 13);
    }

    // ---- dwmapi.dll (3) ----
    {
        const char* d = "dwmapi.dll";
        mem.w32(scratch, 0);
        CHECK(call(d, "DwmIsCompositionEnabled", {scratch}) == 0 && mem.r32(scratch) == 1);
        CHECK(call(d, "DwmIsCompositionEnabled", {0}) == 0x80070057u);
        CHECK(call(d, "DwmIsCompositionEnabled", {bad}) == 0x80070057u);
        CHECK(call(d, "DwmExtendFrameIntoClientArea", {0, scratch}) == 0x80070006u);
        CHECK(call(d, "DwmExtendFrameIntoClientArea", {0x100, 0}) == 0x80070057u);
        CHECK(call(d, "DwmExtendFrameIntoClientArea", {0x100, bad}) == 0x80070057u);
        CHECK(call(d, "DwmExtendFrameIntoClientArea", {0x100, scratch}) == 0x80004001u);
        mem.w32(scratch, 99);
        CHECK(call(d, "DwmDefWindowProc", {0x100, 0x84, 0, 0, scratch}) == 0 && mem.r32(scratch) == 0);
        CHECK(call(d, "DwmDefWindowProc", {0x100, 0x84, 0, 0, bad}) == 0);
    }

    // ---- uxtheme.dll (7) ----
    {
        const char* d = "uxtheme.dll";
        CHECK(call(d, "IsThemeActive", {}) == 0);
        CHECK(call(d, "OpenThemeData", {0x100, guest.put_wstr(u"BUTTON")}) == 0);
        CHECK(call(d, "DrawThemeBackground", {1, 2, 0, 0, 0, 0}) == 0x80070006u);
        CHECK(call(d, "DrawThemeTextEx", {1, 2, 0, 0, 0, 0, 0, 0, 0}) == 0x80070006u);
        mem.w32(scratch, 0xFF00FFu);
        CHECK(call(d, "GetThemeColor", {1, 0, 0, 0, scratch}) == 0x80070006u && mem.r32(scratch) == 0);
        mem.w8(scratch, 0xAA);
        mem.w8(scratch + 91, 0xBB);
        CHECK(call(d, "GetThemeSysFont", {1, 0, scratch}) == 0x80004001u && mem.r8(scratch) == 0 && mem.r8(scratch + 91) == 0);
        CHECK(call(d, "GetThemeSysFont", {1, 0, 0}) == 0x80004003u);
        CHECK(call(d, "GetThemeSysFont", {1, 0, bad}) == 0x80004003u);
        CHECK(call(d, "SetWindowThemeAttribute", {0, 1, scratch, 8}) == 0x80070006u);
        CHECK(call(d, "SetWindowThemeAttribute", {0x100, 1, 0, 8}) == 0x80070057u);
        CHECK(call(d, "SetWindowThemeAttribute", {0x100, 1, scratch, 8}) == 0x80004001u);
    }

    // ---- crypt32.dll (16) ----
    {
        const char* d = "crypt32.dll";
        CHECK(call(d, "CertOpenStore", {0, 0, 0, 0, 0}) == 0 && err() == 50);
        CHECK(call(d, "CertCloseStore", {0, 0}) == 0 && err() == 87);
        CHECK(call(d, "CertCloseStore", {1, 0}) == 0 && err() == 6);
        mem.w32(scratch, 1);
        CHECK(call(d, "CertAddCertificateContextToStore", {1, 2, 0, scratch}) == 0 && err() == 6 && mem.r32(scratch) == 0);
        CHECK(call(d, "CertEnumCertificatesInStore", {1, 0}) == 0 && err() == 0x80092004u);
        CHECK(call(d, "CertEnumCertificatesInStore", {0, 0}) == 0 && err() == 6);
        CHECK(call(d, "CertFindCertificateInStore", {1, 0, 0, 0, 0, 0}) == 0 && err() == 0x80092004u);
        CHECK(call(d, "CertFreeCertificateContext", {0}) == 0 && err() == 87);
        CHECK(call(d, "CertFreeCertificateContext", {1}) == 0 && err() == 6);
        mem.w32(scratch, 1);
        CHECK(call(d, "CertCreateCertificateChainEngine", {0, scratch}) == 0 && err() == 50 && mem.r32(scratch) == 0);
        CHECK(call(d, "CertCreateCertificateChainEngine", {0, bad}) == 0 && err() == 87);
        CHECK(call(d, "CertFreeCertificateChainEngine", {1}) == 0);
        mem.w32(scratch, 1);
        CHECK(call(d, "CertGetCertificateChain", {0, 0, 0, 0, 0, 0, 0, scratch}) == 0 && err() == 50 && mem.r32(scratch) == 0);
        CHECK(call(d, "CertGetCertificateChain", {0, 0, 0, 0, 0, 0, 0, bad}) == 0 && err() == 87);
        CHECK(call(d, "CertFreeCertificateChain", {1}) == 0);
        mem.w8(scratch, 'A');
        CHECK(call(d, "CertGetNameStringA", {1, 0, 0, 0, scratch, 16}) == 0 && err() == 6 && mem.r8(scratch) == 0);
        mem.w32(scratch, 42);
        CHECK(call(d, "CryptMsgGetParam", {1, 0, 0, 0, scratch}) == 0 && err() == 6 && mem.r32(scratch) == 0);
        for (unsigned i = 0; i < 6; ++i) mem.w32(scratch + i * 4, 0xF0 + i);
        CHECK(call(d, "CryptQueryObject", {0, 0, 0, 0, 0, scratch, scratch + 4, scratch + 8, scratch + 12, scratch + 16, scratch + 20}) == 0 && err() == 50);
        for (unsigned i = 0; i < 6; ++i) CHECK(mem.r32(scratch + i * 4) == 0);
        mem.w32(scratch, 8);
        mem.w32(scratch + 4, 0x1234);
        CHECK(call(d, "CryptProtectData", {0, 0, 0, 0, 0, 0, scratch}) == 0 && err() == 50 && mem.r32(scratch) == 0 && mem.r32(scratch + 4) == 0);
        mem.w32(scratch, 8);
        mem.w32(scratch + 4, 0x1234);
        mem.w32(scratch + 8, 0x5678);
        CHECK(call(d, "CryptUnprotectData", {0, scratch + 8, 0, 0, 0, 0, scratch}) == 0 &&
              err() == 50 && mem.r32(scratch) == 0 && mem.r32(scratch + 4) == 0 && mem.r32(scratch + 8) == 0);

        // CryptStringToBinaryA: Base64, PEM header, Hex, Binary, ANY, errors
        uint32_t pcb = scratch, pskip = scratch + 4, pflags = scratch + 8, dst = scratch + 0x40;
        uint32_t b64 = guest.put_str("AQID");
        CHECK(call(d, "CryptStringToBinaryA", {b64, 0, 1, 0, pcb, 0, 0}) == 1 && err() == 0 && mem.r32(pcb) == 3);
        mem.w32(pcb, 2);
        CHECK(call(d, "CryptStringToBinaryA", {b64, 0, 1, dst, pcb, 0, 0}) == 0 && err() == 234 && mem.r32(pcb) == 3);
        mem.w32(pcb, 16);
        CHECK(call(d, "CryptStringToBinaryA", {b64, 0, 1, dst, pcb, 0, 0}) == 1 && err() == 0 && mem.r32(pcb) == 3);
        CHECK(mem.r8(dst) == 1 && mem.r8(dst + 1) == 2 && mem.r8(dst + 2) == 3);

        uint32_t pem = guest.put_str("-----BEGIN TEST-----\nAQID\n-----END TEST-----\n");
        mem.w32(pcb, 16);
        CHECK(call(d, "CryptStringToBinaryA", {pem, 0, 7, dst, pcb, pskip, pflags}) == 1 &&
              err() == 0 && mem.r32(pcb) == 3 && mem.r32(pskip) == 0 && mem.r32(pflags) == 0);
        CHECK(mem.r8(dst) == 1 && mem.r8(dst + 1) == 2 && mem.r8(dst + 2) == 3);
        uint32_t pem_pre = guest.put_str("junk-----BEGIN TEST-----\nAQID\n-----END TEST-----\n");
        mem.w32(pcb, 16);
        CHECK(call(d, "CryptStringToBinaryA", {pem_pre, 0, 0, dst, pcb, pskip, 0}) == 1 &&
              err() == 0 && mem.r32(pcb) == 3 && mem.r32(pskip) == 4);
        for (uint32_t hdr_fmt : {3u, 9u}) {
            mem.w32(pcb, 16);
            CHECK(call(d, "CryptStringToBinaryA", {pem, 0, hdr_fmt, dst, pcb, 0, 0}) == 1 && mem.r32(pcb) == 3);
        }
        mem.w32(pcb, 16);
        CHECK(call(d, "CryptStringToBinaryA", {guest.put_str("AQID\r\n"), 0, 0x20000001u, dst, pcb, 0, 0}) == 1 && mem.r32(pcb) == 3);
        mem.w32(pcb, 16);
        CHECK(call(d, "CryptStringToBinaryA", {guest.put_str("hello world!"), 0, 7, dst, pcb, 0, pflags}) == 1 &&
              mem.r32(pcb) == 12 && mem.r32(pflags) == 2);

        uint32_t hex = guest.put_str("de ad be ef");
        mem.w32(pcb, 16);
        CHECK(call(d, "CryptStringToBinaryA", {hex, 0, 4, dst, pcb, 0, 0}) == 1 && mem.r32(pcb) == 4);
        CHECK(mem.r8(dst) == 0xDE && mem.r8(dst + 1) == 0xAD && mem.r8(dst + 2) == 0xBE && mem.r8(dst + 3) == 0xEF);
        mem.w32(pcb, 16);
        CHECK(call(d, "CryptStringToBinaryA", {hex, 0, 12, dst, pcb, 0, 0}) == 0 && err() == 13);  // HEXRAW rejects whitespace
        CHECK(call(d, "CryptStringToBinaryA", {guest.put_str("!!!"), 0, 1, dst, pcb, 0, 0}) == 0 && err() == 13);
        CHECK(call(d, "CryptStringToBinaryA", {0, 0, 1, dst, pcb, 0, 0}) == 0 && err() == 87);
        CHECK(call(d, "CryptStringToBinaryA", {b64, 0, 1, dst, bad, 0, 0}) == 0 && err() == 87);
    }

    // ---- wintrust.dll (4) ----
    {
        const char* d = "wintrust.dll";
        CHECK(call(d, "WinVerifyTrust", {0, scratch, scratch + 0x20}) == 0x800B0001u);
        CHECK(call(d, "WinVerifyTrust", {0, 0, scratch + 0x20}) == 0x80070057u);
        CHECK(call(d, "WinVerifyTrust", {0, bad, scratch + 0x20}) == 0x80070057u);
        CHECK(call(d, "WTHelperProvDataFromStateData", {1}) == 0);
        CHECK(call(d, "WTHelperGetProvSignerFromChain", {1, 0, 0, 0}) == 0);
        CHECK(call(d, "WTHelperGetProvCertFromChain", {1, 0}) == 0);
    }

    // ---- psapi.dll (2) ----
    {
        const char* d = "psapi.dll";
        auto& dll = guest.dlls["helper.dll"];
        dll.image.base = 0x10000000u;
        dll.image.size = 0x4000u;
        dll.image.entry = 0x10001000u;
        guest.dll_order.push_back("helper.dll");
        guest.modules["helper.dll"] = 0x10000000u;

        uint32_t mods = scratch, needed = scratch + 0x40;
        CHECK(call(d, "EnumProcessModules", {0xFFFFFFFFu, mods, 4, needed}) == 1 && err() == 0);
        CHECK(mem.r32(needed) == 8 && mem.r32(mods) == 0x00400000u);
        CHECK(call(d, "EnumProcessModules", {0xFFFFFFFFu, mods, 16, needed}) == 1 && err() == 0);
        CHECK(mem.r32(needed) == 8 && mem.r32(mods) == 0x00400000u && mem.r32(mods + 4) == 0x10000000u);
        CHECK(call(d, "EnumProcessModules", {0x1234, mods, 16, needed}) == 0 && err() == 6);
        CHECK(call(d, "EnumProcessModules", {0xFFFFFFFFu, mods, 16, bad}) == 0 && err() == 87);

        uint32_t info = scratch + 0x80;
        CHECK(call(d, "GetModuleInformation", {0xFFFFFFFFu, 0, info, 12}) == 1 && err() == 0);
        CHECK(mem.r32(info) == 0x00400000u && mem.r32(info + 4) == 0x2000u && mem.r32(info + 8) == 0x00401000u);
        CHECK(call(d, "GetModuleInformation", {0xFFFFFFFFu, 0x10000000u, info, 12}) == 1 && err() == 0);
        CHECK(mem.r32(info) == 0x10000000u && mem.r32(info + 4) == 0x4000u && mem.r32(info + 8) == 0x10001000u);
        auto& noentry = guest.dlls["noentry.dll"];
        noentry.image.base = 0x11000000u;
        noentry.image.size = 0x2000u;
        noentry.image.entry = 0x11000000u;
        CHECK(call(d, "GetModuleInformation", {0xFFFFFFFFu, 0x11000000u, info, 12}) == 1 &&
              mem.r32(info) == 0x11000000u && mem.r32(info + 4) == 0x2000u && mem.r32(info + 8) == 0u);
        guest.os_modules["kernel32.dll"] = 0x68000000u;
        guest.modules["kernel32.dll"] = 0x68000000u;
        CHECK(call(d, "GetModuleInformation", {0xFFFFFFFFu, 0x68000000u, info, 12}) == 1 && err() == 0 &&
              mem.r32(info) == 0x68000000u && mem.r32(info + 4) == Guest::kOsModuleStride && mem.r32(info + 8) == 0u);
        CHECK(call(d, "GetModuleInformation", {0xFFFFFFFFu, 0x20000000u, info, 12}) == 0 && err() == 6);
        CHECK(call(d, "GetModuleInformation", {0xFFFFFFFFu, 0, info, 8}) == 0 && err() == 122);
        CHECK(call(d, "GetModuleInformation", {0xFFFFFFFFu, 0, bad, 12}) == 0 && err() == 87);
        CHECK(call(d, "GetModuleInformation", {0x1234, 0, info, 12}) == 0 && err() == 6);
    }

    // ---- rpcrt4.dll (1) ----
    {
        const char* d = "rpcrt4.dll";
        host.random_bytes = [](uint8_t* dst, uint32_t n) {
            for (uint32_t i = 0; i < n; ++i) dst[i] = uint8_t(0x40 + i);
            return true;
        };
        uint32_t u1 = scratch, u2 = scratch + 16;
        CHECK(call(d, "UuidCreateSequential", {u1}) == 1824);
        CHECK(call(d, "UuidCreateSequential", {u2}) == 1824);
        auto b1 = mem.read_bytes(u1, 16);
        auto b2 = mem.read_bytes(u2, 16);
        CHECK(b1 != b2);
        CHECK((b1[7] & 0xF0) == 0x10);  // version 1
        CHECK((b1[8] & 0xC0) == 0x80);  // RFC 4122 variant
        CHECK((b1[10] & 0x03) == 0x03); // multicast + local bit
        CHECK(call(d, "UuidCreateSequential", {0}) == 87);
        CHECK(call(d, "UuidCreateSequential", {bad}) == 87);
    }

    // ---- netapi32.dll (2) ----
    {
        const char* d = "netapi32.dll";
        mem.w32(scratch, 1);
        mem.w32(scratch + 4, 2);
        mem.w32(scratch + 8, 3);
        CHECK(call(d, "NetShareEnum", {0, 1, scratch, 0xFFFFFFFFu, scratch + 4, scratch + 8, 0}) == 50);
        CHECK(mem.r32(scratch) == 0 && mem.r32(scratch + 4) == 0 && mem.r32(scratch + 8) == 0);
        CHECK(call(d, "NetApiBufferFree", {0}) == 0);
        CHECK(call(d, "NetApiBufferFree", {0x1234}) == 87);
    }

    // ---- mpr.dll (1) ----
    {
        const char* d = "mpr.dll";
        uint32_t p = guest.put_wstr(u"C:\\file.txt");
        mem.w32(scratch, 64);
        CHECK(call(d, "WNetGetUniversalNameW", {p, 1, scratch + 4, scratch}) == 2250);
        CHECK(call(d, "WNetGetUniversalNameW", {0, 1, scratch + 4, scratch}) == 87);
        CHECK(call(d, "WNetGetUniversalNameW", {p, 1, scratch + 4, bad}) == 87);
    }

    // ---- userenv.dll (1) ----
    {
        const char* d = "userenv.dll";
        uint32_t sz = scratch, out = scratch + 0x40;
        guest.guest_environment.erase("userprofile");
        mem.w32(sz, 64);
        CHECK(call(d, "GetUserProfileDirectoryW", {1, out, sz}) == 0 && err() == 50);
        CHECK(call(d, "GetUserProfileDirectoryW", {1, out, bad}) == 0 && err() == 87);

        guest.guest_environment["userprofile"] = "C:\\Users\\Guest";
        mem.w32(sz, 4);
        CHECK(call(d, "GetUserProfileDirectoryW", {1, out, sz}) == 0 && err() == 122 && mem.r32(sz) == 15);
        CHECK(call(d, "GetUserProfileDirectoryW", {1, 0, sz}) == 0 && err() == 122 && mem.r32(sz) == 15);
        mem.w32(sz, 64);
        CHECK(call(d, "GetUserProfileDirectoryW", {1, out, sz}) == 1 && err() == 0 &&
              mem.r32(sz) == 15 && guest.wstr(out) == u"C:\\Users\\Guest");
    }

    std::printf("x86-castle-routes: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
