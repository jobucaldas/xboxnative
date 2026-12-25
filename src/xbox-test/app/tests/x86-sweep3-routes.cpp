// SPDX-License-Identifier: GPL-3.0-or-later
// Offline contract test for the Sweep #3 routes (x86_sweep3_routes.h): the 25 exports must be absent from
// Guest::register_all() and present afterwards with their stdcall slot counts, then each route that runs without a
// native host is driven through the registry and checked for its Win32 result and last error.
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <set>
#include <string>
#include <vector>
#include "../host/x86/x86_sweep3_routes.h"
using namespace x86;

static int checks, failures;
#define CHECK(value) do { ++checks; if (!(value)) { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #value); } } while (0)

struct Expected { const char* dll; const char* name; unsigned argc; };
// Independent copy of the export list and stdcall slot counts (32-bit SDK prototypes; 64-bit parameters take two slots).
static const Expected expected[] = {
    {"dbghelp.dll", "StackWalk", 9}, {"dbghelp.dll", "SymCleanup", 1}, {"dbghelp.dll", "SymFromAddr", 5},
    {"dbghelp.dll", "SymFunctionTableAccess", 2}, {"dbghelp.dll", "SymGetModuleBase", 2}, {"dbghelp.dll", "SymGetSymFromAddr", 4},
    {"dbghelp.dll", "SymInitialize", 3}, {"dbghelp.dll", "SymSetOptions", 1},
    {"iphlpapi.dll", "GetAdaptersAddresses", 5}, {"iphlpapi.dll", "if_nametoindex", 1},
    {"kernel32.dll", "CancelWaitableTimer", 1}, {"kernel32.dll", "GetDynamicTimeZoneInformation", 1},
    {"kernel32.dll", "GetLogicalProcessorInformation", 2}, {"kernel32.dll", "GetPriorityClass", 1},
    {"kernel32.dll", "RtlCaptureStackBackTrace", 4}, {"kernel32.dll", "SignalObjectAndWait", 4},
    {"ole32.dll", "CoGetInterfaceAndReleaseStream", 3}, {"ole32.dll", "CoMarshalInterThreadInterfaceInStream", 3},
    {"setupapi.dll", "SetupDiGetDeviceInterfaceAlias", 4}, {"setupapi.dll", "SetupDiGetDeviceInterfaceDetailW", 6},
    {"setupapi.dll", "SetupDiGetDeviceRegistryPropertyW", 7}, {"setupapi.dll", "SetupDiOpenDeviceInterfaceRegKey", 4},
    {"ws2_32.dll", "WSAEnumNetworkEvents", 3}, {"ws2_32.dll", "inet_ntop", 4}, {"ws2_32.dll", "inet_pton", 3},
};

// Guest addresses used by the cases. The stack sits at 0x2f000 and grows down into 0x2ec00..0x2efff.
constexpr uint32_t kText = 0x2d000, kOut = 0x2d080, kBuf = 0x2d0c0, kInfo = 0x2d200, kLenPtr = 0x2d300;
constexpr uint32_t kTz = 0x2d400, kIface = 0x2d700, kIfaceBad = 0x2d740, kRegType = 0x2d760, kRequired = 0x2d780;
constexpr uint32_t kTraceOut = 0x2d500, kTraceHash = 0x2d600, kSymDisp = 0x2d800;
constexpr uint32_t kFakeModule = 0x28000, kFrameA = 0x2a000, kFrameB = 0x2a100, kStackFrame = 0x2b000;
constexpr uint32_t kObject = 0x2c000, kVtbl = 0x2c100, kQi = 0x2c200, kAddRef = 0x2c240, kRelease = 0x2c260;
constexpr uint32_t kRiid = 0x2c300, kMarshalOut = 0x2c400, kGetOut = 0x2c404, kIidStream = 0x2c500, kIidOther = 0x2c520;
constexpr uint32_t kStack = 0x2f000;
constexpr uint32_t kErrInvalidHandle = 6u, kErrInvalidParameter = 87u, kErrNotSupported = 50u;
constexpr uint32_t kErrModNotFound = 126u;
constexpr uint32_t kInvalid = 0xffffffffu, kCurrent = 0xffffffffu, kWaitFailed = 0xffffffffu;
constexpr uint32_t kFdRead = 0x01u, kFdWrite = 0x02u;

// Unified sample case for inet_pton and inet_ntop: canonical is null for text that must be rejected.
struct AddressCase { uint32_t family; const char* text; const char* canonical; };
static const AddressCase address_cases[] = {
    {2, "10.0.0.255", "10.0.0.255"}, {2, "01.2.3.4", nullptr}, {2, "256.1.1.1", nullptr}, {2, "1.2.3", nullptr},
    {23, "2001:db8::1", "2001:db8::1"}, {23, "::", "::"}, {23, "::ffff:1.2.3.4", "::ffff:1.2.3.4"},
    {23, "1:0:0:2:0:0:0:3", "1:0:0:2::3"}, {23, "1:0:2:0:3:0:4:0", "1:0:2:0:3:0:4:0"}, {23, "1:0:0:0:0:0:0:1", "1::1"},
    {23, "2001:DB8::1", "2001:db8::1"}, {23, "fe80::1", "fe80::1"}, {23, "1:::2", nullptr}, {23, "12345::", nullptr},
    {23, "1::2::3", nullptr}, {23, "1:2:3:4:5:6:7:8:9", nullptr}, {23, "1.2.3.4", nullptr},
};

// Writes a minimal PE32 header at `base` whose image spans 0x2000 bytes.
static void write_fake_pe(Memory& mem, uint32_t base) {
    mem.w(base, 0x5a4du, 2);
    mem.w32(base + 0x3c, 0x80u);
    mem.w32(base + 0x80, 0x00004550u);
    mem.w32(base + 0x80 + 80, 0x2000u);
}

int main() {
    Memory mem; mem.map(0x1000, 0x30000, PROT_R | PROT_W | PROT_X); mem.map(TEB_ADDR, 0x1000, PROT_R | PROT_W);
    ThunkTable table; Host host; Registry reg; Guest guest(mem, host, reg); guest.cur_teb = 0x1000;
    Cpu cpu(mem, table); cpu.reg[ESP] = kStack; cpu.fs_base = 0x1000;

    // Registration: absent from register_all(), present after register_sweep3_routes(), slot counts match.
    guest.register_all();
    for (const Expected& e : expected) CHECK(reg.map.find({e.dll, Registry::key_sym(e.name)}) == reg.map.end());
    register_sweep3_routes(guest);
    for (const Expected& e : expected) {
        auto it = reg.map.find({e.dll, Registry::key_sym(e.name)});
        CHECK(it != reg.map.end());
        if (it != reg.map.end()) CHECK(it->second.argc == e.argc);
    }
    CHECK(sizeof expected / sizeof expected[0] == 25);
    const size_t routes_after_first = reg.map.size();
    register_sweep3_routes(guest);  // a second call is a no-op
    CHECK(reg.map.size() == routes_after_first);

    auto call = [&](const char* dll, const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
        auto it = reg.map.find({dll, Registry::key_sym(name)});
        CHECK(it != reg.map.end());
        if (it == reg.map.end()) return 0xdeadbeefu;
        uint32_t index = 0;
        for (uint32_t v : args) mem.w32(cpu.reg[ESP] + 4 + 4 * index++, v);
        mem.w32(cpu.fs_base + 0x34, 0);
        return it->second.fn(cpu);
    };
    auto last_error = [&]() { return mem.r32(cpu.fs_base + 0x34); };
    // Runs a route with argc stdcall dwords and a sentinel dword just past them. The route must leave it alone.
    auto guarded = [&](const char* dll, const char* name, std::initializer_list<uint32_t> args) -> uint32_t {
        const uint32_t sentinel_at = cpu.reg[ESP] + 4 + 4 * uint32_t(args.size());
        mem.w32(sentinel_at, 0xdeadbeefu);
        const uint32_t ret = call(dll, name, args);
        CHECK(mem.r32(sentinel_at) == 0xdeadbeefu);
        return ret;
    };
    // Calls slot `slot` of the vtable of obj. obj is passed as the first argument.
    auto vcall = [&](uint32_t obj, uint32_t slot, std::initializer_list<uint32_t> args) -> uint32_t {
        const Thunk* t = table.at(mem.r32(mem.r32(obj) + 4 * slot));
        CHECK(t != nullptr);
        if (!t) return 0xdeadbeefu;
        uint32_t index = 0;
        mem.w32(cpu.reg[ESP] + 4 + 4 * index++, obj);
        for (uint32_t v : args) mem.w32(cpu.reg[ESP] + 4 + 4 * index++, v);
        return t->fn(cpu);
    };

    // ---- inet_pton / inet_ntop ----
    for (const AddressCase& k : address_cases) {
        mem.write_bytes(kText, k.text, uint32_t(std::strlen(k.text) + 1));
        const uint32_t parsed = call("ws2_32.dll", "inet_pton", {k.family, kText, kOut});
        if (!k.canonical) { CHECK(parsed == 0); continue; }
        CHECK(parsed == 1);
        CHECK(call("ws2_32.dll", "inet_ntop", {k.family, kOut, kBuf, 46}) == kBuf);
        CHECK(mem.read_cstr(kBuf) == k.canonical);
    }
    mem.write_bytes(kText, "10.0.0.1", 9);
    CHECK(call("ws2_32.dll", "inet_pton", {99, kText, kOut}) == kInvalid && last_error() == 10047u);
    CHECK(call("ws2_32.dll", "inet_pton", {2, 0, kOut}) == kInvalid && last_error() == 10014u);
    CHECK(call("ws2_32.dll", "inet_ntop", {2, kOut, kBuf, 8}) == 0 && last_error() == 10022u);  // "255.255.255.255" needs 16
    CHECK(call("ws2_32.dll", "inet_ntop", {99, kOut, kBuf, 16}) == 0 && last_error() == 10047u);

    // ---- RtlCaptureStackBackTrace: [ESP] is the return into the caller, then the EBP chain ----
    mem.w32(kStack, 0x401000u);
    cpu.reg[EBP] = kFrameA;
    mem.w32(kFrameA, kFrameB);
    mem.w32(kFrameA + 4, 0x402000u);
    mem.w32(kFrameB, 0u);
    mem.w32(kFrameB + 4, 0x403000u);
    CHECK(call("kernel32.dll", "RtlCaptureStackBackTrace", {0, 8, kTraceOut, kTraceHash}) == 3);
    CHECK(mem.r32(kTraceOut) == 0x401000u && mem.r32(kTraceOut + 4) == 0x402000u && mem.r32(kTraceOut + 8) == 0x403000u);
    CHECK(mem.r32(kTraceHash) != 0u);
    CHECK(call("kernel32.dll", "RtlCaptureStackBackTrace", {1, 1, kTraceOut, 0}) == 1 && mem.r32(kTraceOut) == 0x402000u);
    CHECK(call("kernel32.dll", "RtlCaptureStackBackTrace", {2, 5, kTraceOut, 0}) == 1 && mem.r32(kTraceOut) == 0x403000u);
    CHECK(call("kernel32.dll", "RtlCaptureStackBackTrace", {0, 0, kTraceOut, 0}) == 0);
    CHECK(call("kernel32.dll", "RtlCaptureStackBackTrace", {40, 30, kTraceOut, 0}) == 0);  // skip + capture must stay below 63

    // ---- GetLogicalProcessorInformation: 1 active processor gives core + NUMA + package records ----
    mem.w32(kLenPtr, 0u);
    CHECK(call("kernel32.dll", "GetLogicalProcessorInformation", {0, kLenPtr}) == 0);
    CHECK(last_error() == 122u && mem.r32(kLenPtr) == 72u);
    CHECK(call("kernel32.dll", "GetLogicalProcessorInformation", {kInfo, kLenPtr}) == 1);
    const uint32_t expect_rel[3] = {0u, 1u, 3u};  // RelationProcessorCore, RelationNumaNode, RelationProcessorPackage
    for (uint32_t i = 0; i < 3; ++i) {
        CHECK(mem.r32(kInfo + 24 * i) == 1u);
        CHECK(mem.r32(kInfo + 24 * i + 4) == expect_rel[i]);
    }

    // ---- GetDynamicTimeZoneInformation: prefix from GetTimeZoneInformation, tail empty ----
    mem.write_bytes(kTz, std::vector<uint8_t>(432, 0xaa).data(), 432);
    CHECK(call("kernel32.dll", "GetDynamicTimeZoneInformation", {kTz}) == 0);
    {
        const std::vector<uint8_t> tail = mem.read_bytes(kTz + 172, 260);
        bool zero = true;
        for (uint8_t b : tail) zero = zero && b == 0;
        CHECK(zero);
    }
    CHECK(call("kernel32.dll", "GetDynamicTimeZoneInformation", {0}) == kInvalid && last_error() == kErrInvalidParameter);

    // ---- priority class: SetPriorityClass results are mirrored ----
    CHECK(call("kernel32.dll", "GetPriorityClass", {kCurrent}) == 0x20u);
    CHECK(call("kernel32.dll", "SetPriorityClass", {kCurrent, 0x80u}) == 1);
    CHECK(call("kernel32.dll", "GetPriorityClass", {kCurrent}) == 0x80u);
    CHECK(call("kernel32.dll", "SetPriorityClass", {kCurrent, 0x12345u}) == 0);
    CHECK(call("kernel32.dll", "GetPriorityClass", {kCurrent}) == 0x80u);
    CHECK(call("kernel32.dll", "GetPriorityClass", {0x1234u}) == 0 && last_error() == kErrInvalidHandle);

    CHECK(call("kernel32.dll", "CancelWaitableTimer", {0x1234u}) == 0 && last_error() == kErrInvalidHandle);

    // ---- SignalObjectAndWait: an event is signalled, then the wait succeeds ----
    Guest::SyncObject event{};
    event.kind = Guest::SyncKind::Event;
    guest.sync_objects[7] = event;
    guest.sync_handles[0x1234u] = 7;
    CHECK(call("kernel32.dll", "SignalObjectAndWait", {0x1234u, 0x1234u, 0u, 0u}) == 0u);
    CHECK(call("kernel32.dll", "SignalObjectAndWait", {0x9999u, 0x1234u, 0u, 0u}) == kWaitFailed && last_error() == kErrInvalidHandle);

    // ---- dbghelp: SymInitialize gates the rest, module extents come from PE headers in guest memory ----
    guest.add_module("fake.dll", kFakeModule);
    write_fake_pe(mem, kFakeModule);
    CHECK(call("dbghelp.dll", "SymInitialize", {0x1234u, 0, 0}) == 0 && last_error() == kErrInvalidHandle);
    CHECK(call("dbghelp.dll", "SymGetModuleBase", {kCurrent, 0x28500u}) == 0 && last_error() == kErrInvalidHandle);
    CHECK(call("dbghelp.dll", "SymInitialize", {kCurrent, 0, 0}) == 1);
    CHECK(call("dbghelp.dll", "SymSetOptions", {0x40u}) == 0);
    CHECK(call("dbghelp.dll", "SymSetOptions", {0x80u}) == 0x40u);
    CHECK(call("dbghelp.dll", "SymGetModuleBase", {kCurrent, 0x28500u}) == kFakeModule);
    CHECK(call("dbghelp.dll", "SymGetModuleBase", {kCurrent, kFrameA}) == 0 && last_error() == kErrModNotFound);
    CHECK(call("dbghelp.dll", "SymFromAddr", {kCurrent, 0x28500u, 0u, kSymDisp, kSymDisp}) == 0 && last_error() == 1168u);
    CHECK(call("dbghelp.dll", "SymGetSymFromAddr", {kCurrent, 0x28500u, 0u, kSymDisp}) == 0 && last_error() == 1168u);
    CHECK(call("dbghelp.dll", "SymFromAddr", {kCurrent, kFrameA, 0u, kSymDisp, kSymDisp}) == 0 && last_error() == kErrModNotFound);
    CHECK(call("dbghelp.dll", "SymFunctionTableAccess", {kCurrent, 0x28500u}) == 0 && last_error() == 1168u);
    CHECK(call("dbghelp.dll", "SymCleanup", {kCurrent}) == 1);
    CHECK(call("dbghelp.dll", "SymCleanup", {kCurrent}) == 0 && last_error() == kErrInvalidHandle);

    // StackWalk unwinds one caller per call. The final frame (AddrFrame 0) is reported as FALSE; the call after it
    // ends with ERROR_NO_MORE_ITEMS. FuncTableEntry, Params, Far and Virtual are cleared on each step.
    mem.w32(kFrameA, kFrameB);
    mem.w32(kFrameA + 4, 0x402000u);
    mem.w32(kFrameB, 0u);
    mem.w32(kFrameB + 4, 0x403000u);
    mem.w32(kStackFrame + 24, kFrameA);
    for (uint32_t off = 48; off < 76; off += 4) mem.w32(kStackFrame + off, 0xaaaaaaaau);
    CHECK(call("dbghelp.dll", "StackWalk", {0x14cu, kCurrent, 0, kStackFrame, 0, 0, 0, 0, 0}) == 1);
    CHECK(mem.r32(kStackFrame) == 0x402000u && mem.r32(kStackFrame + 24) == kFrameB);
    for (uint32_t off = 48; off < 76; off += 4) CHECK(mem.r32(kStackFrame + off) == 0u);
    CHECK(call("dbghelp.dll", "StackWalk", {0x14cu, kCurrent, 0, kStackFrame, 0, 0, 0, 0, 0}) == 0);
    CHECK(mem.r32(kStackFrame) == 0x403000u && mem.r32(kStackFrame + 24) == 0u);
    CHECK(call("dbghelp.dll", "StackWalk", {0x14cu, kCurrent, 0, kStackFrame, 0, 0, 0, 0, 0}) == 0 && last_error() == 259u);
    CHECK(call("dbghelp.dll", "StackWalk", {0x8664u, kCurrent, 0, kStackFrame, 0, 0, 0, 0, 0}) == 0 && last_error() == kErrNotSupported);

    // ---- iphlpapi: argument checks, then an honest "not supported" (no adapter source) ----
    mem.w32(kLenPtr, 0u);
    CHECK(call("iphlpapi.dll", "GetAdaptersAddresses", {0, 0, 0, kBuf, kLenPtr}) == kErrNotSupported);
    CHECK(call("iphlpapi.dll", "GetAdaptersAddresses", {0, 0, 0, kBuf, 0}) == kErrInvalidParameter);
    CHECK(call("iphlpapi.dll", "GetAdaptersAddresses", {99, 0, 0, kBuf, kLenPtr}) == kErrInvalidParameter);
    CHECK(call("iphlpapi.dll", "if_nametoindex", {kText}) == 0 && last_error() == kErrNotSupported);
    CHECK(call("iphlpapi.dll", "if_nametoindex", {0}) == 0 && last_error() == kErrInvalidParameter);

    // ---- setupapi: the device-set probe, then validation of the SDK structure sizes ----
    const uint32_t hdev = call("setupapi.dll", "SetupDiGetClassDevsA", {0, 0, 0, 0});
    CHECK(hdev != kInvalid);
    mem.w32(kIface, 28u);
    mem.w32(kIfaceBad, 20u);
    mem.w32(kRequired, 0xffffffffu);
    CHECK(call("setupapi.dll", "SetupDiGetDeviceInterfaceDetailW", {hdev, kIface, 0, 0, kRequired, 0}) == 0);
    CHECK(last_error() == kErrInvalidParameter && mem.r32(kRequired) == 0u);
    CHECK(call("setupapi.dll", "SetupDiGetDeviceInterfaceDetailW", {0x1234u, kIface, 0, 0, kRequired, 0}) == 0 && last_error() == kErrInvalidHandle);
    CHECK(call("setupapi.dll", "SetupDiGetDeviceInterfaceAlias", {hdev, kIfaceBad, kIface, kIface}) == 0 && last_error() == 1784u);
    CHECK(call("setupapi.dll", "SetupDiGetDeviceInterfaceAlias", {hdev, kIface, kIface, kIfaceBad}) == 0 && last_error() == 1784u);
    CHECK(call("setupapi.dll", "SetupDiGetDeviceInterfaceAlias", {hdev, kIface, kIface, kIface}) == 0 && last_error() == kErrInvalidParameter);
    CHECK(call("setupapi.dll", "SetupDiGetDeviceRegistryPropertyW", {hdev, kIface, 0, kRegType, 0, 0, kRequired}) == 0);
    CHECK(last_error() == kErrInvalidParameter && mem.r32(kRegType) == 0u);
    CHECK(call("setupapi.dll", "SetupDiOpenDeviceInterfaceRegKey", {hdev, kIface, 0, 0x3fu}) == kInvalid);
    CHECK(call("setupapi.dll", "SetupDiOpenDeviceInterfaceRegKey", {0x1234u, kIface, 0, 0x3fu}) == kInvalid && last_error() == kErrInvalidHandle);

    // ---- WSAEnumNetworkEvents: startup and socket checks come first ----
    CHECK(call("ws2_32.dll", "WSAEnumNetworkEvents", {0x41000001u, 0, kOut}) == kInvalid && last_error() == 10093u);
    host.wsa_startup_count = 1;
    CHECK(call("ws2_32.dll", "WSAEnumNetworkEvents", {0x41000001u, 0, kOut}) == kInvalid && last_error() == 10038u);

    // ---- ole32 IStream from CoMarshalInterThreadInterfaceInStream: the stream holds one reference to the object ----
    // Guest stubs: QueryInterface stores `this` at *ppv and AddRefs; AddRef and Release adjust the count at +4.
    const uint8_t qi_code[] = {0x8B, 0x44, 0x24, 0x04, 0x8B, 0x54, 0x24, 0x0C, 0x89, 0x02, 0xFF, 0x40, 0x04, 0x31, 0xC0, 0xC2, 0x0C, 0x00};
    const uint8_t addref_code[] = {0x8B, 0x4C, 0x24, 0x04, 0xFF, 0x41, 0x04, 0x8B, 0x41, 0x04, 0xC2, 0x04, 0x00};
    const uint8_t release_code[] = {0x8B, 0x4C, 0x24, 0x04, 0xFF, 0x49, 0x04, 0x8B, 0x41, 0x04, 0xC2, 0x04, 0x00};
    const uint8_t iid_stream[16] = {0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46};
    const uint8_t iid_other[16] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10};
    mem.write_bytes(kQi, qi_code, sizeof qi_code);
    mem.write_bytes(kAddRef, addref_code, sizeof addref_code);
    mem.write_bytes(kRelease, release_code, sizeof release_code);
    mem.write_bytes(kIidStream, iid_stream, sizeof iid_stream);
    mem.write_bytes(kIidOther, iid_other, sizeof iid_other);
    mem.w32(kVtbl, kQi);
    mem.w32(kVtbl + 4, kAddRef);
    mem.w32(kVtbl + 8, kRelease);
    mem.w32(kObject, kVtbl);
    mem.w32(kObject + 4, 1u);
    auto marshal = [&]() -> uint32_t {
        CHECK(call("ole32.dll", "CoMarshalInterThreadInterfaceInStream", {kRiid, kObject, kMarshalOut}) == 0u);
        return mem.r32(kMarshalOut);
    };
    mem.w32(kMarshalOut, 0xffffffffu);
    CHECK(call("ole32.dll", "CoMarshalInterThreadInterfaceInStream", {kRiid, 0, kMarshalOut}) == 0x80070057u);
    const uint32_t stm = marshal();
    CHECK(stm != 0u && mem.r32(stm) != 0u && mem.r32(kObject + 4) == 2u);

    // AddRef and QueryInterface(IID_IStream) count on the stream; an unknown IID is refused and leaves ppv NULL.
    CHECK(vcall(stm, 1, {}) == 2u);
    CHECK(vcall(stm, 0, {kIidStream, kGetOut}) == 0u && mem.r32(kGetOut) == stm);
    CHECK(vcall(stm, 0, {kIidOther, kGetOut}) == 0x80004002u && mem.r32(kGetOut) == 0u);

    // Release drops the stream's count. The last release frees the stream and releases the held IUnknown.
    CHECK(vcall(stm, 2, {}) == 2u);
    CHECK(vcall(stm, 2, {}) == 1u);
    CHECK(vcall(stm, 2, {}) == 0u && mem.r32(kObject + 4) == 1u);
    CHECK(call("ole32.dll", "CoGetInterfaceAndReleaseStream", {stm, kRiid, kGetOut}) == 0x80070057u);

    // CoGetInterfaceAndReleaseStream consumes the stream on invalid riid or ppv too, and releases the held IUnknown.
    const uint32_t stm_bad_riid = marshal();
    CHECK(mem.r32(kObject + 4) == 2u);
    CHECK(call("ole32.dll", "CoGetInterfaceAndReleaseStream", {stm_bad_riid, 0, kGetOut}) == 0x80070057u);
    CHECK(mem.r32(kObject + 4) == 1u);
    CHECK(call("ole32.dll", "CoGetInterfaceAndReleaseStream", {stm_bad_riid, kRiid, kGetOut}) == 0x80070057u);
    const uint32_t stm_bad_ppv = marshal();
    CHECK(call("ole32.dll", "CoGetInterfaceAndReleaseStream", {stm_bad_ppv, kRiid, 0}) == 0x80004003u);
    CHECK(mem.r32(kObject + 4) == 1u);
    CHECK(call("ole32.dll", "CoGetInterfaceAndReleaseStream", {stm_bad_ppv, kRiid, kGetOut}) == 0x80070057u);

    // The normal path: the interface comes out with its own reference, and the stream's reference is consumed.
    const uint32_t stm_ok = marshal();
    CHECK(call("ole32.dll", "CoGetInterfaceAndReleaseStream", {stm_ok, kRiid, kGetOut}) == 0u);
    CHECK(mem.r32(kGetOut) == kObject && mem.r32(kObject + 4) == 2u);
    CHECK(call("ole32.dll", "CoGetInterfaceAndReleaseStream", {stm_ok, kRiid, kGetOut}) == 0x80070057u);

    // ---- SetupDi routes: the device-set probe must not write past the caller's own stdcall arguments ----
    CHECK(guarded("setupapi.dll", "SetupDiGetDeviceInterfaceDetailW", {hdev, kIface, 0, 0, kRequired, 0}) == 0);
    CHECK(guarded("setupapi.dll", "SetupDiGetDeviceInterfaceDetailW", {0x1234u, kIface, 0, 0, kRequired, 0}) == 0);
    CHECK(guarded("setupapi.dll", "SetupDiGetDeviceRegistryPropertyW", {hdev, kIface, 0, kRegType, 0, 0, kRequired}) == 0);
    CHECK(guarded("setupapi.dll", "SetupDiGetDeviceRegistryPropertyW", {0x1234u, kIface, 0, kRegType, 0, 0, kRequired}) == 0);
    CHECK(guarded("setupapi.dll", "SetupDiGetDeviceInterfaceAlias", {hdev, kIface, kIface, kIface}) == 0);
    CHECK(guarded("setupapi.dll", "SetupDiGetDeviceInterfaceAlias", {0x1234u, kIface, kIface, kIface}) == 0);
    CHECK(guarded("setupapi.dll", "SetupDiOpenDeviceInterfaceRegKey", {hdev, kIface, 0, 0x3fu}) == kInvalid);
    CHECK(guarded("setupapi.dll", "SetupDiOpenDeviceInterfaceRegKey", {0x1234u, kIface, 0, 0x3fu}) == kInvalid);

    // ---- WSAEventSelect -> WSAEnumNetworkEvents -> closesocket, against a mock host socket layer ----
    std::set<uintptr_t> ready_read, ready_write;
    uint32_t closes = 0;
    host.socket_call = [&](Host::SocketCall& q) {
        q.supported = true;
        q.result = 0;
        if (q.kind == Host::SocketCall::Kind::CloseSocket) ++closes;
        if (q.kind == Host::SocketCall::Kind::Select) {
            for (uintptr_t fd : q.read_fds) q.result += ready_read.count(fd) ? 1 : 0;
            for (uintptr_t fd : q.write_fds) q.result += ready_write.count(fd) ? 1 : 0;
        }
    };
    const uint32_t sock = host.map_native_socket(0x55u);
    guest.sync_objects[7].signaled = true;
    CHECK(call("ws2_32.dll", "WSAEventSelect", {sock, 0x1234u, kFdRead | kFdWrite}) == 0u);
    ready_read.insert(0x55u);
    CHECK(call("ws2_32.dll", "WSAEnumNetworkEvents", {sock, 0x1234u, kOut}) == 0u);
    CHECK(mem.r32(kOut) == kFdRead);  // FD_READ is ready; FD_WRITE is selected but not ready
    for (uint32_t i = 1; i <= 10; ++i) CHECK(mem.r32(kOut + 4 * i) == 0u);
    CHECK(!guest.sync_objects[7].signaled);  // the event is reset after the report

    ready_read.clear();
    ready_write.insert(0x55u);
    guest.sync_objects[7].signaled = true;
    CHECK(call("ws2_32.dll", "WSAEnumNetworkEvents", {sock, 0x1234u, kOut}) == 0u && mem.r32(kOut) == kFdWrite);
    CHECK(!guest.sync_objects[7].signaled);

    ready_write.clear();
    guest.sync_objects[7].signaled = true;
    CHECK(call("ws2_32.dll", "WSAEnumNetworkEvents", {sock, 0x1234u, kOut}) == 0u && mem.r32(kOut) == 0u);
    CHECK(!guest.sync_objects[7].signaled);  // reset even when nothing is ready

    // A zero mask clears the binding, so nothing is reported even when the socket is readable.
    ready_read.insert(0x55u);
    CHECK(call("ws2_32.dll", "WSAEventSelect", {sock, 0x1234u, 0u}) == 0u);
    CHECK(call("ws2_32.dll", "WSAEnumNetworkEvents", {sock, 0x1234u, kOut}) == 0u && mem.r32(kOut) == 0u);

    // closesocket through both DLL names: the host sees the close and the token is gone afterwards.
    CHECK(call("ws2_32.dll", "WSAEventSelect", {sock, 0x1234u, kFdRead}) == 0u);
    CHECK(call("ws2_32.dll", "closesocket", {sock}) == 0u && closes == 1u);
    CHECK(call("ws2_32.dll", "WSAEnumNetworkEvents", {sock, 0u, kOut}) == kInvalid && last_error() == 10038u);
    const uint32_t sock2 = host.map_native_socket(0x56u);
    CHECK(call("ws2_32.dll", "WSAEventSelect", {sock2, 0x1234u, kFdRead}) == 0u);
    CHECK(call("wsock32.dll", "closesocket", {sock2}) == 0u && closes == 2u);
    CHECK(call("ws2_32.dll", "WSAEnumNetworkEvents", {sock2, 0u, kOut}) == kInvalid && last_error() == 10038u);

    std::printf("x86-sweep3-routes: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
