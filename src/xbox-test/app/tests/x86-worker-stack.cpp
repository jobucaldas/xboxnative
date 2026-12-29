// SPDX-License-Identifier: GPL-3.0-or-later
// Off-device PE32 worker-stack run: the checks image (workers on their own stacks,
// VirtualQuery, dwStackSize clamping, nested workers, exit, park) and the overflow
// image (a worker writes below its StackLimit and must fault on the guard page).
// Usage: x86-worker-stack <checks-image> <overflow-image>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include "../host/x86/x86_play.h"
using namespace x86;

static std::vector<uint8_t> slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { std::fprintf(stderr, "cannot open %s\n", path.c_str()); std::exit(2); }
    return {std::istreambuf_iterator<char>(f), {}};
}

// Runs one fixture; everything the guest printed is appended to `text`.
static PlayResult run_fixture(const std::string& path, std::string& text) {
    return run_image(slurp(path), "worker-stack", "worker-stack",
                     [&text](const std::string& s) { text += s; }, nullptr, 500ull * 1000 * 1000);
}

int main(int argc, char** argv) {
    if (argc != 3) { std::fprintf(stderr, "usage: x86-worker-stack <checks-image> <overflow-image>\n"); return 2; }

    std::string checks;
    const PlayResult ok = run_fixture(argv[1], checks);
    std::printf("%s", checks.c_str());
    if (!ok.fault.empty()) {
        std::printf("x86-worker-stack: fault kind=%s %s\n", ok.fault_kind.c_str(), ok.fault.c_str());
        return 1;
    }
    if (!ok.finished || ok.exit_code != 42) {
        std::printf("x86-worker-stack: finished=%d exit=%u\n", ok.finished ? 1 : 0, ok.exit_code);
        return 1;
    }
    if (checks.find("worker-stack: all checks passed\n") == std::string::npos) return 1;

    // The guest prints the StackLimit it overflows; the write lands one dword below it, in the guard page.
    std::string overflow;
    const PlayResult fault = run_fixture(argv[2], overflow);
    std::printf("%s", overflow.c_str());
    const size_t at = overflow.find("guard limit=0x");
    if (fault.fault.empty() || fault.fault_kind != "AccessViolation" || at == std::string::npos) {
        std::printf("x86-worker-stack: overflow did not end as an access violation (kind=%s)\n",
                    fault.fault_kind.c_str());
        return 1;
    }
    const uint32_t limit = uint32_t(std::strtoul(overflow.c_str() + at + 14, nullptr, 16));
    const uint32_t target = limit - 8u;
    char wanted[32];
    std::snprintf(wanted, sizeof wanted, "at 0x%08x", target);
    if (fault.fault.find(wanted) == std::string::npos) {
        std::printf("x86-worker-stack: fault %s does not name %s\n", fault.fault.c_str(), wanted);
        return 1;
    }
    std::printf("x86-worker-stack: overflow faulted at guard page 0x%08x (limit 0x%08x)\n", target, limit);

    // Sparse-memory fallback (used when the 4 GiB VA reservation is unavailable) must release
    // host blocks on unmap rather than leaking one block per worker stack or TEB.
    {
        Memory sparse(/*force_sparse=*/true);
        for (uint32_t i = 0; i < 8; ++i) {
            sparse.map(0x78000000u, 0x100000u, PROT_R | PROT_W);
            sparse.w32(0x78000000u, 0x12345678u + i);
            sparse.unmap(0x78000000u, 0x100000u);
        }
        if (!sparse.blocks.empty()) {
            std::printf("x86-worker-stack: sparse unmap leaked %zu blocks\n", sparse.blocks.size());
            return 1;
        }
        // Partial unmap keeps the block alive until the last page is unmapped.
        sparse.map(0x78000000u, 0x40000u, PROT_R | PROT_W);
        sparse.w32(0x78020000u, 0xCAFEBABEu);
        sparse.unmap(0x78000000u, 0x20000u);
        if (sparse.blocks.size() != 1 || sparse.r32(0x78020000u) != 0xCAFEBABEu) {
            std::printf("x86-worker-stack: sparse partial unmap broke remaining pages\n");
            return 1;
        }
        sparse.unmap(0x78020000u, 0x20000u);
        if (!sparse.blocks.empty()) {
            std::printf("x86-worker-stack: sparse second-half unmap leaked %zu blocks\n", sparse.blocks.size());
            return 1;
        }
    }
    return 0;
}
