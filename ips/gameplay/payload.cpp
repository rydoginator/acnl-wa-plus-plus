#include "support.hpp"
#include "native.hpp"
#include "outdoor.hpp"
#include "debug_api.hpp"
#include "native_fs.hpp"
using namespace of_support;
namespace of_support {
extern unsigned hookCount;
}
extern "C" {
__attribute__((section(".state.status"), used)) volatile u32 payload_status = 0;
void OutdoorReservePools();
constexpr u32 CaptureLayout = 148;
// RAM-only boot and last menu snapshot. No SD access during early startup.
__attribute__((used, section(".state.status"))) volatile u32 ofBoot[26] = {0x4d52464f,
                                                                           CaptureLayout};
using Init = void (*)();
extern Init __init_array_start[], __init_array_end[];
}
namespace {
void Trace(const char* m) {
    furniture::fs::Trace(m, strlen(m));
}
} // namespace
extern "C" __attribute__((used, section(".of_debug_api")))
const furniture_debug::Api of_debug_api = {furniture_debug::Magic,
                                           furniture_debug::Version,
                                           sizeof(furniture_debug::Api),
                                           furniture_debug::TitleLow,
                                           {}};
extern "C" __attribute__((section(".text.entry"), used)) void payload_entry() {
    if (payload_status)
        return;
    // We're entering through a game hook, so we have to run our C++ initializers here.
    for (Init* init = __init_array_start; init != __init_array_end; ++init)
        (*init)();
    Trace("OF EXPAND OK\n");
    ofBoot[2] = 1;
    if (!furniture::Resolve(OF_title)) {
        Trace("OF GAME RESOLVE FAIL\n");
        return;
    }
    ofBoot[3] = 0;
    ofBoot[2] = 2;
    const bool installed = furniture::Install();
    if (installed)
        ofBoot[2] = 3;
    if (!ofBoot[3])
        ofBoot[3] = hookCount;
    if (!installed || hookCount != OF_HOOK_COUNT || !ActivateHooks()) {
        furniture::Remove();
        Trace("OF GAME HOOKS FAIL\n");
        return;
    }
    // Only tell the rest of the mod we're ready once every hook is live.
    __atomic_store_n(&payload_status, 0x4f46524e, __ATOMIC_RELEASE);
    OutdoorReservePools();
    ofBoot[2] = 4;
    Trace("OF GAME HOOKS OK\n");
}
