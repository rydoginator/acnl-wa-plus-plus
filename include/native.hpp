#pragma once
#include <stdint.h>

namespace furniture {
bool ModuleTextMatches(unsigned address, unsigned bytes, unsigned crc);
constexpr unsigned Street = 1, Island = 0x68, CampWest = 159, CampEast = 160;
constexpr bool Campground(unsigned stage) {
    return stage == CampWest || stage == CampEast;
}
constexpr bool OutdoorStage(unsigned stage) {
    return stage == 0 || stage == Street || stage == Island || Campground(stage);
}
unsigned CurrentStage();
// Only the injected manager gets extra slots. The shared field table stays intact.
constexpr unsigned FurnitureCapacity(unsigned stage, unsigned native) {
    if (!OutdoorStage(stage))
        return native;
    // Size the sound pool and manager from the same ceiling. Streaming
    // reserves one live bank for Display after heap and VRAM limits apply.
    // Seven native campground actors plus twelve player models and Display.
    return stage == Street ? 16u : stage == Island ? 12u : Campground(stage) ? 20u : native;
}
// A chair can go off screen and give up its model bank while the placement stays put.
// Keep the actor count and the number of borrowed banks separate.
struct Scene {
    unsigned stage, occupied, capacity, leased;
    bool manager, linked;
};
bool Resolve(uint64_t title);
bool OwnsTownSlot(unsigned slot, const void* argument);
bool InFurnitureSlots(const Scene& scene, const void* actor);
bool ReadScene(Scene& scene);
} // namespace furniture
