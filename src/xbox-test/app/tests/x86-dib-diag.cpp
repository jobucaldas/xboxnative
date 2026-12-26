// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device PE32 run for CreateDIBSection at each bit depth and for the bounded PE32 diagnostic
// lines (OutputDebugStringA/W, first-chance exceptions, TerminateProcess, int 0x29), built with
// ASan+UBSan. Usage: x86-dib-diag <fixture.exe> <dib|quiet|unhandled|terminate|fastfail>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include "../host/x86/x86_play.h"

namespace {
int failures = 0;
void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) ++failures;
}
bool has(const std::vector<std::string>& lines, const std::string& needle) {
    for (const auto& line : lines) if (line.find(needle) != std::string::npos) return true;
    return false;
}
size_t count_prefix(const std::vector<std::string>& lines, const std::string& prefix) {
    size_t n = 0;
    for (const auto& line : lines) if (line.compare(0, prefix.size(), prefix) == 0) ++n;
    return n;
}
size_t count_containing(const std::vector<std::string>& lines, const std::string& needle) {
    size_t n = 0;
    for (const auto& line : lines) if (line.find(needle) != std::string::npos) ++n;
    return n;
}
size_t count_exact(const std::vector<std::string>& lines, const std::string& text) {
    size_t n = 0;
    for (const auto& line : lines) if (line == text) ++n;
    return n;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 3) { std::puts("usage: x86-dib-diag <fixture.exe> <dib|quiet|unhandled|terminate|fastfail>"); return 2; }
    const std::string mode = argv[2];
    std::ifstream in(argv[1], std::ios::binary);
    std::vector<uint8_t> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (file.empty()) { std::puts("X86-DIB-DIAG FAIL empty fixture"); return 1; }

    std::string out;
    std::vector<std::string> diag;
    const bool traced = mode != "quiet";
    auto result = x86::run_image(file, "x86-dib-diag.exe", "x86-dib-diag.exe",
        [&out](const std::string& text) { out += text; }, nullptr, 20'000'000, nullptr, traced, nullptr, nullptr,
        [&diag](x86::Host& host) { host.diag = [&diag](const std::string& line) { diag.push_back(line); }; });
    check(result.loaded, "fixture loaded");

    if (mode == "dib" || mode == "quiet") {
        check(result.finished && result.exit_code == 0, "DIB fixture finished with exit 0");
        check(out.find("checks=28 fails=0") != std::string::npos,
              "CreateDIBSection depth, stride, color table, rejection and cap checks all pass");
        check(out.find("FAIL ") == std::string::npos, "no guest check reported FAIL");
    }
    if (mode == "dib") {
        check(has(diag, "PE32 OutputDebugStringA: dbg\\x01tab\\x09end\\x0a"), "ANSI debug text escapes control characters");
        check(has(diag, "PE32 OutputDebugStringW: wide\\x7f\\xe9\\u3042"), "wide debug text escapes non-ASCII units");
        check(has(diag, "PE32 OutputDebugStringA: " + std::string(512, 'A') + "..."), "debug text stops at 512 units with an ellipsis");
        check(has(diag, "PE32 OutputDebugStringA: a\\x5cb"), "backslash is escaped as \\x5c");
        check(has(diag, "PE32 OutputDebugStringA: <unreadable>") && has(diag, "PE32 OutputDebugStringW: <unreadable>"),
              "unmapped ANSI and wide pointers trace as <unreadable> without faulting");
        check(count_containing(diag, "<unreadable>") == 2, "the unreadable call past the budget traces nothing");
        check(count_exact(diag, "PE32 OutputDebugStringA: ") == 0, "a NULL pointer traces nothing");
        check(count_prefix(diag, "PE32 OutputDebugString") == 64, "debug text lines stop at the 64-line budget");
        check(count_prefix(diag, "PE32 diagnostics: further lines") == 1, "exactly one suppression note after the budget");
        check(has(diag, "PE32 first-chance exception code=0xE0000001 eip=0x"), "RaiseException logged first-chance before its filter resumed");
    }
    if (mode == "quiet") {
        check(count_prefix(diag, "PE32 OutputDebugString") == 0 && count_prefix(diag, "PE32 first-chance") == 0,
              "tracing off: no debug-text or first-chance lines");
    }
    if (mode == "unhandled") {
        check(!result.finished && result.fault_kind == "AccessViolation", "unhandled write to address 0 ends the run with an access violation");
        check(has(diag, "PE32 first-chance exception code=0xC0000005 eip=0x"), "access violation logged first-chance");
        check(has(diag, " access=write address=0x00000000"), "first-chance line names the write and the address");
    }
    if (mode == "terminate") {
        check(result.finished && result.exit_code == 0x40000015u, "TerminateProcess(self) ends the process with its exit code");
        check(has(diag, "PE32 TerminateProcess: handle=0xffffffff (self) exit=0x40000015"), "TerminateProcess logs the handle and exit code");
    }
    if (mode == "fastfail") {
        check(!result.finished && result.fault.find("int imm8") != std::string::npos, "int 0x29 still stops the interpreter");
        check(has(diag, "PE32 int 0x29 (__fastfail) code=0x40000015"), "int 0x29 logs its fast-fail code from ECX");
    }
    return failures ? 1 : 0;
}
