#include "outdoor/internal.hpp"

namespace furniture {
// Vapecord Inventory::Opened and Game::BaseInvPointer, matched USA profile.
OF_COMPACT bool PocketsClosed() {
    u32 base, menu;
    u8 kind, open;
    if (!Process::Read32(OF_menuRoot, base))
        return false;
    if (!base)
        return true;
    if (!Process::Read32(base + 0xc, menu))
        return false;
    return !menu || (Process::Read8(menu + 0x24, kind) && kind == 0 &&
                     Process::Read8(menu + 0x1ec0 + 0x8419, open) && open == 0);
}
WorldLookup worldLookup{};
GyroidCommand gyroidCommand{};
KindTest isStageKind{};

OF_COMPACT u8* DisplayAt(int x, int z, u32 layer) {
    auto* display = AtUnit(x, z, nullptr, layer);
    auto* a = display && !display->retiring ? display->actor : nullptr;
    return a && a[14] == 1 && !a[15] && a[0x5f8] == 2 ? a : nullptr;
}

// Both BL sites share the stage predicate. The gateway branches without
// linking, so LR identifies the caller before any native call is made.
extern "C" OF_EXPORT __attribute__((naked)) void BedEntryCall() {
    asm volatile("mov r0,r8\nmov r1,r4\nmov r2,r7\nmov r3,r5\nb OutdoorSeatEntry");
}
extern "C" OF_EXPORT OF_COMPACT bool OutdoorSeatEntry(u8* actor, u8* contact, u8* chair, u8* chairContact) {
    const bool bed = reinterpret_cast<u32>(__builtin_return_address(0)) == sites[bedEntry] + 4;
    if (!bed) {
        actor = chair;
        contact = chairContact;
    }
    const bool native = OF_ORIGINAL(bedEntry, bool);
    if (!Campground(managedStage) || !contact || !ActiveDisplay(actor) || actor[14] != 1 ||
        actor[15] || actor[0x5f8] != 2)
        return native;
    // Retain both non-stage locks from 4E1518.
    auto* check = reinterpret_cast<const u8*>(OriginalCall(bedEntry));
    if (!native && ((*reinterpret_cast<const u8* const*>(check + 0x50))[3] ||
                    (**reinterpret_cast<const u8* const*>(check + 0x54) & 0x20)))
        return false;
    // Bed 6318D4 submits contact+44. Chair 18CE68 copies contact+32
    // for 5C5DF8, which requests the native sit action 0x79.
    *reinterpret_cast<float*>(contact + (bed ? 48 : 36)) =
        *reinterpret_cast<const float*>(actor + 0x18);
    return true;
}
// 7609FC transforms both side probes through AcFtr+548. 631714 selects
// the closer one, then 631720 checks the indoor grid. For AutoCamp use
// the actual outdoor cell and retain 57384C's player/NPC clearance test.
extern "C" OF_EXPORT __attribute__((naked)) void BedFloorCall() {
    asm volatile("mov r2,r8\nb OutdoorBedFloor");
}
extern "C" OF_EXPORT bool OutdoorBedFloor(int x, int z, u8* actor) {
    if (OF_ORIGINAL(bedFloorCall, bool, x, z))
        return true;
    if (!Campground(managedStage) || !ActiveDisplay(actor) || !FlatUnit(x, z))
        return false;
    auto* display = Owner(actor);
    auto* grid = *reinterpret_cast<void* const*>(sites[stateLookup] + 0x11c);
    if (!grid || tileLookup(grid, x, z, 0) || Occupied(x, z, display))
        return false;
    if (CurrentCell(*display, x, z))
        return true;
    int px, pz;
    Center to{};
    return At<bool (*)(int*, int*, u8, bool)>(playerTile)(&px, &pz, 4, true) &&
           WalkStep(px, pz, x, z, to) && to.y == *reinterpret_cast<const float*>(actor + 0x18);
}
// The outdoor furniture banks do not populate the indoor unit grid.
// Only substitute live placements while the local player is sitting on one.
// Native code still decides seat restrictions, passability, height and NPCs.
u8* SeatAt(void* grid, int x, int z, u32 layer) {
    if (managedScene && !layer && CurrentStage() == managedStage && RenderSession()) {
        const auto* player = localPlayer(4, false);
        if (player && player[0x1a9] == 0x7c) {
            int sx, sz;
            At<void (*)(int*, int*, const Center*)>(worldToUnit)(
                &sx, &sz, reinterpret_cast<const Center*>(player + 0x14));
            if (auto* seat = DisplayAt(sx, sz, 0)) {
                if (x == sx && z == sz)
                    return seat;
                if (auto* other = DisplayAt(x, z, 0))
                    return other;
            }
        }
    }
    return tileLookup(grid, x, z, layer);
}

u8* SwitchAt(void* manager, const Center* point, u32 layer) {
    if (managedScene && IsTown() && layer <= 1 && point && RenderSession() &&
        !At<bool (*)()>(saving)()) {
        int x, z;
        At<void (*)(int*, int*, const Center*)>(worldToUnit)(&x, &z, point);
        // ForwardSwitch passes the same ground-level point for both layers.
        auto* base = DisplayAt(x, z, 0);
        if (base && of_std::fabs(point->y - *reinterpret_cast<const float*>(base + 0x18)) <= 1.f) {
            if (!layer)
                return base;
            if (auto* top = DisplayAt(x, z, 1))
                return top;
        }
    }
    return worldLookup(manager, point, layer);
}

// Both the forward lookup and the grip-release lookup call this mutating
// native predicate. Keep probe calls read-only, and consume a tap only once.
bool actionProbe{};
bool (*nativeToggle)(u8*){};
} // namespace furniture
