#include "route.h"
#include <cstdio>
#define CHECK(x) do { if (!(x)) { printf("FAIL %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main() {
    CHECK(!xapofx_core::resolve(nullptr, "CreateFX") && !xapofx_core::resolve("xapofx1_5.dll", nullptr));
    CHECK(!xapofx_core::resolve("xapofx1_4.dll", "CreateFX"));
    CHECK(!xapofx_core::resolve("xapofx1_5.dll", "createfx"));
    auto create = reinterpret_cast<decltype(&xapofx_core::create_fx)>(
        xapofx_core::resolve("XAPOFX1_5.dll", "CreateFX"));
    CHECK(create);

    // CLSID_FXReverb as xapofx 1.5 declares it
    const GUID reverb{0xa90bc001, 0xe897, 0xe897, {0x74, 0x39, 0x43, 0x55, 0, 0, 0, 2}};
    void* effect = reinterpret_cast<void*>(0x1234);
    CHECK(create(&reverb, &effect) == CLASS_E_CLASSNOTAVAILABLE && !effect);
    effect = reinterpret_cast<void*>(0x1234);
    CHECK(create(nullptr, &effect) == E_INVALIDARG && !effect);
    CHECK(create(&reverb, nullptr) == E_INVALIDARG);
    puts("XAPOFX OFFDEVICE PASS");
}
