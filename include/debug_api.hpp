#pragma once
#include <stdint.h>

// The standalone IPS exposes its build identity but no callable debugger functions.
namespace furniture_debug {
constexpr uint32_t Magic = 0x3144464f;
constexpr uint32_t Version = 1;
constexpr uint32_t TitleLow = OF_titleLow;
struct Api {
    uint32_t magic, version, size, titleLow;
    // Linker placeholders. The packager fills the v2 read-only address directory.
    uint32_t reserved[10];
};
static_assert(sizeof(Api) == 56, "ARM32 descriptor layout changed");
} // namespace furniture_debug
