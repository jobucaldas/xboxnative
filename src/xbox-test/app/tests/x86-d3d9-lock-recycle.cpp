// SPDX-License-Identifier: GPL-3.0-or-later
// Focused test for recycling guest lock scratch ranges: the allocator, the lock records and the last Release, all from
// the portable part of host/x86/x86_d3d9.h. The COM bindings that call them are Windows-only.
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>
#include "../host/x86/x86_d3d9.h"

using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

namespace {
constexpr uint32_t KiB = 1024u, MiB = 1024u * 1024u;
using Ranges = std::vector<std::pair<uint32_t, uint32_t>>;

struct Fixture {
    Memory mem;
    ThunkTable table;
    Cpu cpu{mem, table};
    Host host;
    uint32_t alloc(uint32_t size) { return d3d9_guest_alloc(host, cpu, size); }
    void free(uint32_t at, uint32_t size) { d3d9_guest_free(host, at, size); }
    uint32_t used() const { return host.d3d9_guest_top - D3D9_GUEST_BASE; }
};

template <class Body> bool access_violation(Body body) {
    try { body(); } catch (const Fault& fault) { return fault.kind == FaultKind::AccessViolation; }
    return false;
}

void cycles_stay_in_the_window() {
    Fixture f;
    for (int i = 0; i < 64; ++i) {
        const uint32_t at = f.alloc(MiB);
        f.cpu.mem.w32(at + MiB - 4, uint32_t(i));
        f.free(at, MiB);
    }
    CHECK(f.used() == MiB);
    // Mixed sizes released out of order still merge back into one range.
    for (int i = 0; i < 64; ++i) {
        const uint32_t a = f.alloc(300 * KiB), b = f.alloc(17), c = f.alloc(700 * KiB);
        f.free(b, 17); f.free(a, 300 * KiB); f.free(c, 700 * KiB);
    }
    CHECK(f.used() < 2 * MiB);
    CHECK((f.host.d3d9_guest_free == Ranges{{D3D9_GUEST_BASE, f.used()}}));
}

void best_fit_and_split() {
    Fixture f;
    const uint32_t a = f.alloc(64 * KiB); f.alloc(16);
    const uint32_t b = f.alloc(16 * KiB); f.alloc(16);
    const uint32_t c = f.alloc(32 * KiB); f.alloc(16);
    f.free(a, 64 * KiB); f.free(b, 16 * KiB); f.free(c, 32 * KiB);
    const uint32_t top = f.host.d3d9_guest_top;
    CHECK(f.alloc(16 * KiB) == b);
    CHECK(f.alloc(24 * KiB - 7) == c);                       // smallest range that fits, rounded to 16 bytes
    CHECK((f.host.d3d9_guest_free == Ranges{{a, 64 * KiB}, {c + 24 * KiB, 8 * KiB}}));
    CHECK(f.alloc(8 * KiB) == c + 24 * KiB);
    CHECK(f.host.d3d9_guest_top == top);
}

void adjacent_ranges_coalesce() {
    Fixture f;
    const uint32_t a = f.alloc(4 * KiB), b = f.alloc(4 * KiB), c = f.alloc(4 * KiB);
    f.alloc(16);
    f.free(a, 4 * KiB); f.free(b, 4 * KiB);                  // joins the range on the left
    CHECK((f.host.d3d9_guest_free == Ranges{{a, 8 * KiB}}));
    CHECK(f.alloc(8 * KiB) == a);
    f.free(b, 4 * KiB); f.free(a, 4 * KiB);                  // joins the range on the right
    CHECK((f.host.d3d9_guest_free == Ranges{{a, 8 * KiB}}));
    CHECK(f.alloc(8 * KiB) == a);
    f.free(a, 4 * KiB); f.free(c, 4 * KiB);
    CHECK((f.host.d3d9_guest_free == Ranges{{a, 4 * KiB}, {c, 4 * KiB}}));
    f.free(b, 4 * KiB);                                      // joins both sides
    CHECK((f.host.d3d9_guest_free == Ranges{{a, 12 * KiB}}));
}

void tail_range_grows() {
    Fixture f;
    f.alloc(8 * KiB);
    const uint32_t last = f.alloc(4 * KiB);
    f.free(last, 4 * KiB);
    const uint32_t top = f.host.d3d9_guest_top;
    CHECK(f.alloc(64 * KiB) == last);
    CHECK(f.host.d3d9_guest_top == top + 60 * KiB);
    CHECK(f.host.d3d9_guest_free.empty());
    f.cpu.mem.w32(last + 64 * KiB - 4, 1);
}

void invalid_frees_are_ignored() {
    Fixture f;
    const uint32_t a = f.alloc(64), b = f.alloc(64);
    f.alloc(64);
    f.free(a, 64);
    const Ranges before = f.host.d3d9_guest_free;
    f.free(0, 64);
    f.free(b, 0);
    f.free(D3D9_GUEST_BASE - 64, 64);
    f.free(b + 8, 16);
    f.free(b, D3D9_GUEST_SIZE + 1u);
    f.free(b, 0xFFFFFFFFu);
    f.free(f.host.d3d9_guest_top, 64);
    f.free(a, 64);                                           // double free
    f.free(a + 16, 16);                                      // inside a free range
    f.free(a, 128);                                          // starts on one
    CHECK(f.host.d3d9_guest_free == before);
}

void bump_buffers_interoperate() {
    Fixture f;
    const uint32_t a = f.alloc(4 * KiB);
    f.free(a, 4 * KiB);
    const uint32_t odd = d3d9_guest_buffer(f.host, f.cpu, 5000);   // leaves the cursor unaligned
    CHECK(odd == a + 4 * KiB);
    const uint32_t big = f.alloc(64 * KiB);                        // cannot grow the tail: fresh window
    CHECK(big >= odd + 5000 && (big & 15u) == 0);
    CHECK(f.alloc(4 * KiB) == a);
    const uint32_t more = d3d9_guest_buffer(f.host, f.cpu, 3 * MiB);
    f.free(big, 64 * KiB);
    CHECK(f.alloc(64 * KiB) == big);
    CHECK(f.alloc(2 * MiB) >= more + 3 * MiB);
}

void exhaustion_keeps_the_free_list() {
    Fixture f;
    std::vector<uint32_t> live;
    for (int i = 0; i < 15; ++i) live.push_back(f.alloc(MiB));
    live.push_back(f.alloc(MiB - 4 * KiB));
    const uint32_t tail = f.alloc(4 * KiB);
    CHECK(f.used() == D3D9_GUEST_SIZE);
    CHECK(access_violation([&] { f.alloc(16); }));
    CHECK(f.host.d3d9_guest_free.empty());
    f.free(live[3], MiB);
    f.free(tail, 4 * KiB);
    const Ranges before = f.host.d3d9_guest_free;
    CHECK(access_violation([&] { f.alloc(2 * MiB); }));
    CHECK(access_violation([&] { f.alloc(0); }));
    CHECK(access_violation([&] { f.alloc(D3D9_GUEST_SIZE + 1u); }));
    CHECK(access_violation([&] { f.alloc(0xFFFFFFFFu); }));
    CHECK(f.host.d3d9_guest_free == before);
    CHECK(f.alloc(4 * KiB) == tail);
    CHECK(f.alloc(MiB) == live[3]);
}

void locks_are_recycled() {
    Fixture f;
    std::vector<uint8_t> resource(MiB, 0x11);
    for (int i = 0; i < 64; ++i) {
        const uint32_t at = d3d9_track_lock(f.host, f.cpu, 1, 0, resource.data(), MiB, false);
        f.cpu.mem.w32(at, uint32_t(i));
        d3d9_write_back_lock(f.host, f.cpu, 1, 0);
        d3d9_drop_lock(f.host, 1, 0);
    }
    CHECK(f.used() == MiB);
    CHECK(resource[0] == 63 && resource[4] == 0x11);
    CHECK(f.host.d3d9_locks.empty());

    // A read-only lock never writes back but still records the range it has to return.
    const uint32_t ro = d3d9_track_lock(f.host, f.cpu, 1, 0, resource.data(), MiB, true);
    const Host::D3d9Lock record = f.host.d3d9_locks.at({1, 0});
    CHECK(record.host == nullptr && record.write_size == 0 && record.guest == ro && record.alloc_size == MiB);
    f.cpu.mem.w32(ro, 0xDEADBEEFu);
    d3d9_write_back_lock(f.host, f.cpu, 1, 0);
    CHECK(resource[0] == 63);
    d3d9_drop_lock(f.host, 1, 0);
    CHECK((f.host.d3d9_guest_free == Ranges{{ro, MiB}}));

    // Locking a tracked key again replaces its range instead of leaking it.
    for (int i = 0; i < 64; ++i) d3d9_track_lock(f.host, f.cpu, 1, 0, resource.data(), MiB, false);
    CHECK(f.used() == MiB && f.host.d3d9_locks.size() == 1);
    d3d9_drop_lock(f.host, 1, 0);
    d3d9_drop_lock(f.host, 1, 0);
    CHECK((f.host.d3d9_guest_free == Ranges{{ro, MiB}}));
}

void the_last_release_recycles_open_locks() {
    Fixture f;
    int object = 0, neighbour = 0, host_releases = 0;
    f.host.com.interface_("ILockable", 3);
    const auto released = [&] { ++host_releases; };
    const uint32_t guest = f.host.com.create(f.cpu, "ILockable", &object, nullptr, released);
    CHECK(f.host.com.create(f.cpu, "ILockable", &object, nullptr, released) == guest);
    const uint32_t other = f.host.com.create(f.cpu, "ILockable", &neighbour, nullptr, released);
    uint8_t bytes[64] = {};
    d3d9_track_lock(f.host, f.cpu, guest, 0, bytes, sizeof bytes, false);
    d3d9_track_lock(f.host, f.cpu, guest, (5u << 16) | 2u, bytes, sizeof bytes, true);
    const uint32_t kept = d3d9_track_lock(f.host, f.cpu, other, 0, bytes, sizeof bytes, false);
    CHECK(d3d9_release_lockable(f.host, f.host.com.by_guest(guest), f.cpu) == 1);
    CHECK(f.host.d3d9_locks.size() == 3 && f.host.d3d9_guest_free.empty());
    CHECK(d3d9_release_lockable(f.host, f.host.com.by_guest(guest), f.cpu) == 0);
    CHECK(host_releases == 1);
    CHECK(f.host.d3d9_locks.size() == 1 && f.host.d3d9_locks.at({other, 0}).guest == kept);
    CHECK((f.host.d3d9_guest_free == Ranges{{D3D9_GUEST_BASE, 128}}));
}

void lent_copies_return_on_unwind() {
    Fixture f;
    const char text[] = "lent to a callback";
    uint32_t at = 0;
    try {
        const D3d9GuestCopy copy(f.host, f.cpu, text, sizeof text);
        at = copy.at;
        CHECK(std::memcmp(f.cpu.mem.read_bytes(at, sizeof text).data(), text, sizeof text) == 0);
        throw 1;
    } catch (int) {}
    CHECK((f.host.d3d9_guest_free == Ranges{{at, 32}}));
}
}  // namespace

int main() {
    cycles_stay_in_the_window();
    best_fit_and_split();
    adjacent_ranges_coalesce();
    tail_range_grows();
    invalid_frees_are_ignored();
    bump_buffers_interoperate();
    exhaustion_keeps_the_free_list();
    locks_are_recycled();
    the_last_release_recycles_open_locks();
    lent_copies_return_on_unwind();
    std::printf("x86-d3d9-lock-recycle: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
