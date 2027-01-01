#include "outdoor/internal.hpp"

namespace furniture {
// The payload runs .init_array before installing any hooks. Keep all three
// dynamic initializers together, in native startup order.
StereoState fallbackStereo;
Hook seatHooks[bedFloorCall - seatFront + 1];
OF_EXPORT Hook groundHooks[visitMessage - pattern0 + 1];

OF_COMPACT bool Install() {
    return InstallHooks();
}

OF_COMPACT void Remove() {
    RemoveHooks();
}
} // namespace furniture
