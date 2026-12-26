// SPDX-License-Identifier: GPL-3.0-or-later
// Install script registry seeding (steam_install_vdf.h, issue #553).
// usage: steam-install-vdf <scratch-dir>   (the directory must exist and be empty)
#include "../steam_install_vdf.h"
#include "../host/x86/x86_steam.h"

#include <cstdio>
#include <fstream>
#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace fs = std::filesystem;
using namespace steam_install_vdf;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

// Stand-in for the guest registry: same seed_if_missing contract as RegbRegistry.
struct MockRegistry {
    std::map<std::string, Entry> values;  // "hive|key|name" lowercase
    static std::string id(const Entry& e) {
        std::string s = (e.hive == Hive::CurrentUser ? "hkcu|" : "hklm|") + e.key + "|" + e.name;
        for (char& c : s) c = lower_ascii(c);
        return s;
    }
    bool seed_if_missing(const Entry& e) { return values.emplace(id(e), e).second; }
};

static std::string utf16le(const std::string& ascii, bool bom = true) {
    std::string out;
    if (bom) { out.push_back(char(0xFF)); out.push_back(char(0xFE)); }
    for (char c : ascii) { out.push_back(c); out.push_back('\0'); }
    return out;
}

static const char kScript[] =
    "// install script\n"
    "\"InstallScript\"\n{\n"
    "  \"Registry\"\n  {\n"
    "    \"HKEY_LOCAL_MACHINE\\\\SOFTWARE\\\\Vendor\\\\Game\"\n    {\n"
    "      \"string\"\n      {\n"
    "        \"Install Location\"  \"%INSTALLDIR%\\\\\"\n"
    "        \"Data\"  \"%installdir%\\\\data\"\n"
    "        \"Quote\"  \"say \\\"hi\\\"\"\n"
    "      }\n"
    "      \"dword\"\n      {\n"
    "        \"Installed\"  \"1\"\n"
    "        \"Flags\"  \"0x10\"\n"
    "      }\n"
    "    }\n"
    "    \"HKCU\\\\Software\\\\Vendor\\\\User\"\n    {\n"
    "      \"string\" { \"Name\" \"Player\" }\n"
    "    }\n"
    "  }\n"
    "  \"Run Process\"\n  {\n    \"Tool\"\n    {\n      \"Process 1\" \"%INSTALLDIR%\\\\tool\"\n    }\n  }\n"
    "  \"Firewall\"\n  {\n    \"Rule\" { \"Name\" \"x\" }\n  }\n"
    "  \"HasRunKey\"\n  {\n    \"HKEY_LOCAL_MACHINE\\\\Software\\\\Ignored\" { \"string\" { \"V\" \"1\" } }\n  }\n"
    "}\n";

static const Entry* find(const std::vector<Entry>& v, const char* name) {
    for (const Entry& e : v) if (e.name == name) return &e;
    return nullptr;
}

static void parse_rules() {
    std::vector<Entry> e;
    CHECK(parse_entries(kScript, "C:/Games/Demo/", e));
    CHECK(e.size() == 6);
    const Entry* loc = find(e, "Install Location");
    CHECK(loc && loc->hive == Hive::LocalMachine && loc->key == "SOFTWARE\\Vendor\\Game" && !loc->is_dword);
    CHECK(loc && loc->text == "C:\\Games\\Demo\\");                    // slashes normalized, trailing one not doubled
    const Entry* data = find(e, "Data");
    CHECK(data && data->text == "C:\\Games\\Demo\\data");                // %installdir% is case-insensitive
    const Entry* quote = find(e, "Quote");
    CHECK(quote && quote->text == "say \"hi\"");
    const Entry* installed = find(e, "Installed");
    CHECK(installed && installed->is_dword && installed->number == 1);
    const Entry* flags = find(e, "Flags");
    CHECK(flags && flags->is_dword && flags->number == 16);
    const Entry* user = find(e, "Name");
    CHECK(user && user->hive == Hive::CurrentUser && user->key == "Software\\Vendor\\User" && user->text == "Player");
    // Ignored blocks contribute nothing, however they are spelled.
    CHECK(!find(e, "Process 1") && !find(e, "V") && !find(e, "Rule"));

    // Top level Registry block, short hive names, mixed case section names.
    CHECK(parse_entries("\"registry\" { \"hklm\\\\Software\\\\A\" { \"DWORD\" { \"N\" \"7\" } } }", "D:\\g", e));
    CHECK(e.size() == 1 && e[0].is_dword && e[0].number == 7 && e[0].key == "Software\\A");
    CHECK(parse_entries("\"installscript\" { \"REGISTRY\" { \"hkcu\\\\Software\\\\B\" { \"String\" { \"S\" \"v\" } } } }", "D:\\g", e));
    CHECK(e.size() == 1 && e[0].hive == Hive::CurrentUser);

    // A dword that is not a 32-bit number is dropped, not guessed.
    CHECK(parse_entries("\"Registry\" { \"HKLM\\\\K\" { \"dword\" { \"A\" \"abc\" \"B\" \"4294967296\" \"C\" \"-1\" \"D\" \"4294967295\" } } }", "x", e));
    CHECK(e.size() == 1 && e[0].name == "D" && e[0].number == 0xFFFFFFFFu);

    // Strict numbers: decimal ("010" is ten) or 0x hex; no sign, no spaces, no bare prefix.
    CHECK(parse_entries("\"Registry\" { \"HKLM\\\\K\" { \"dword\" { \"A\" \"010\" \"B\" \"-1\" \"C\" \" 5\" \"D\" \"+5\" \"E\" \"0x\" \"F\" \"0XfF\" \"G\" \"1e3\" } } }", "x", e));
    CHECK(e.size() == 2 && e[0].name == "A" && e[0].number == 10 && e[1].name == "F" && e[1].number == 255);

    // (Default) names the unnamed value, in any case.
    CHECK(parse_entries("\"Registry\" { \"HKLM\\\\K\" { \"string\" { \"(default)\" \"v\" } \"dword\" { \"(DEFAULT)\" \"3\" } } }", "x", e));
    CHECK(e.size() == 2 && e[0].name.empty() && e[1].name.empty());

    // An embedded NUL in a name or value drops that entry (UTF-16 input can carry one).
    const std::string nul = utf16le("\"Registry\" { \"HKLM\\\\K\" { \"string\" { \"A\" \"x") + std::string("\0\0", 2) + utf16le("y\" \"B\" \"ok\" } } }", false);
    CHECK(parse_entries(nul, "x", e));
    CHECK(e.size() == 1 && e[0].name == "B");

    // Drive roots keep their separator and do not double it.
    CHECK(parse_entries("\"Registry\" { \"HKLM\\\\K\" { \"string\" { \"A\" \"%INSTALLDIR%\\\\data\" \"B\" \"%INSTALLDIR%\" } } }", "C:/", e));
    CHECK(e.size() == 2 && e[0].text == "C:\\data" && e[1].text == "C:\\");
    CHECK(parse_entries("\"Registry\" { \"HKLM\\\\K\" { \"string\" { \"A\" \"%INSTALLDIR%\\\\data\" } } }", "D:\\Games\\", e));
    CHECK(e.size() == 1 && e[0].text == "D:\\Games\\data");

    // Unknown hive or empty key path: skipped.
    CHECK(parse_entries("\"Registry\" { \"HKEY_CLASSES_ROOT\\\\K\" { \"string\" { \"A\" \"1\" } } \"HKLM\" { \"string\" { \"B\" \"1\" } } }", "x", e));
    CHECK(e.empty());
}

static void encodings() {
    const std::string ascii = kScript;
    std::vector<Entry> a, b, c, d;
    CHECK(parse_entries(ascii, "C:\\g", a));
    CHECK(parse_entries("\xEF\xBB\xBF" + ascii, "C:\\g", b));          // UTF-8 BOM
    CHECK(parse_entries(utf16le(ascii), "C:\\g", c));                  // UTF-16LE BOM
    CHECK(a.size() == 6 && b.size() == 6 && c.size() == 6);
    for (std::size_t i = 0; i < a.size() && i < c.size(); ++i) CHECK(a[i].name == c[i].name && a[i].text == c[i].text);
    // Non-ASCII survives both encodings.
    const std::string u8 = "\"Registry\" { \"HKCU\\\\K\" { \"string\" { \"N\" \"caf\xC3\xA9\" } } }";
    CHECK(parse_entries(u8, "x", d) && d.size() == 1 && d[0].text == "caf\xC3\xA9");
    std::string wide = utf16le("\"Registry\" { \"HKCU\\\\K\" { \"string\" { \"N\" \"caf");
    wide += std::string("\xE9\x00", 2) + utf16le("\" } } }", false);
    CHECK(parse_entries(wide, "x", d) && d.size() == 1 && d[0].text == "caf\xC3\xA9");
    // Broken UTF-16: odd length, lone surrogate.
    CHECK(!parse_entries(utf16le("\"a\" \"b\"") + "x", "x", d));
    CHECK(!parse_entries(std::string("\xFF\xFE\x00\xD8", 4), "x", d));
}

static void rejects_bad_input() {
    std::vector<Entry> e;
    CHECK(!parse_entries("\"Registry\" {", "x", e) && e.empty());                  // unclosed block
    CHECK(!parse_entries("\"Registry\" { } }", "x", e));                           // stray close
    CHECK(!parse_entries("\"Registry\" { \"HKLM\\\\K\" { \"string\" { \"A\" \"unterminated } } }", "x", e));
    CHECK(!parse_entries("\"Registry\"", "x", e));                                 // key with no value
    CHECK(!parse_entries("{ }", "x", e));
    CHECK(parse_entries("", "x", e) && e.empty());
    CHECK(parse_entries("// only a comment", "x", e) && e.empty());

    // Nesting: kMaxDepth blocks parse, one more is rejected.
    auto nested = [](int n) {
        std::string s;
        for (int i = 0; i < n; ++i) s += "\"a\" {";
        for (int i = 0; i < n; ++i) s += "}";
        return s;
    };
    CHECK(parse_entries(nested(kMaxDepth), "x", e));
    CHECK(!parse_entries(nested(kMaxDepth + 1), "x", e));
    CHECK(!parse_entries(nested(100000), "x", e));

    // Size: at the cap is read, over it is rejected whole.
    std::string pad = "// ";
    pad.append(kMaxFileBytes - pad.size(), 'x');
    CHECK(pad.size() == kMaxFileBytes && parse_entries(pad, "x", e));
    CHECK(!parse_entries(pad + "x", "x", e));
}

static void seeding_keeps_guest_values() {
    std::vector<Entry> e;
    CHECK(parse_entries(kScript, "C:\\g", e));
    MockRegistry reg;
    Entry guest;
    guest.hive = Hive::LocalMachine; guest.key = "software\\vendor\\game"; guest.name = "INSTALLED";
    guest.is_dword = true; guest.number = 99;
    reg.values[MockRegistry::id(guest)] = guest;                       // written by the guest first
    CHECK(seed_into(reg, e) == 5);                                    // six entries, one already present
    CHECK(reg.values[MockRegistry::id(guest)].number == 99);
    CHECK(seed_into(reg, e) == 0);                                    // a second pass changes nothing
    CHECK(reg.values.size() == 6);
}

static void write_file(const fs::path& p, const std::string& body) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << body;
}

static void discovery(const fs::path& scratch) {
    const fs::path root = scratch / "root";
    fs::create_directories(root / "installscript.vdf.d");               // a directory with a matching prefix is not a script
    write_file(root / "InstallScript.vdf", kScript);
    write_file(root / "31170_install.vdf", "\"Registry\" { \"HKCU\\\\K\" { \"string\" { \"Second\" \"2\" } } }");
    write_file(root / "99_installscript.VDF", utf16le("\"Registry\" { \"HKCU\\\\K\" { \"dword\" { \"Third\" \"3\" } } }"));
    write_file(root / "notes.vdf", "\"Registry\" { \"HKCU\\\\K\" { \"string\" { \"Never\" \"1\" } } }");
    write_file(root / "broken_install.vdf", "\"Registry\" {");
    write_file(root / "huge_install.vdf", std::string(kMaxFileBytes + 1, ' '));
    CHECK(discover(root).size() == 5);
    const std::vector<Entry> e = read_game_root(root, "C:\\Games\\Demo");
    CHECK(e.size() == 8);
    CHECK(find(e, "Second") && find(e, "Third") && find(e, "Installed"));
    CHECK(!find(e, "Never"));
    CHECK(discover(scratch / "missing").empty());
}

static void active_process_gate() {
    CHECK(x86::is_steam_client_path("C:\\LocalState\\steam\\1\\steamclient.dll"));
    CHECK(x86::is_steam_client_path("steamclient.dll"));
    CHECK(x86::is_steam_client_path("/tmp/SteamClient.DLL"));
    CHECK(!x86::is_steam_client_path("C:\\x\\steam_api.dll"));
    CHECK(!x86::is_steam_client_path("C:\\x\\mysteamclient.dll"));
    CHECK(!x86::is_steam_client_path(""));
}

int main(int argc, char** argv) {
    if (argc != 2) { std::puts("usage: steam-install-vdf <scratch-dir>"); return 2; }
    parse_rules();
    encodings();
    rejects_bad_input();
    seeding_keeps_guest_values();
    discovery(argv[1]);
    active_process_gate();
    if (failures) { std::printf("STEAM-INSTALL-VDF FAIL: %d check(s)\n", failures); return 1; }
    std::puts("STEAM-INSTALL-VDF PASS: UTF-8, BOM and UTF-16LE scripts, HKLM and HKCU string and dword values, %INSTALLDIR% expansion, "
              "Run Process and Firewall ignored, malformed, deep and oversized input rejected, seed_if_missing keeps guest values, "
              "discovery by file name, steamclient.dll gate");
    return 0;
}
