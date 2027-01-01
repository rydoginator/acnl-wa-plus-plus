#include "outdoor/internal.hpp"

namespace furniture {
// AcFtr splits the pivot between its origin (574CC8) and the yawed
// model translation (752C64). BsGeneralObj needs the combined center.
bool Loose(const Placement& placement) {
    return placement.layer && placement.type == 0xff;
}
void ModelCenter(Center& pos, const Placement& placement) {
    At<void (*)(Center*, int, int)>(groundCenter)(&pos, placement.x, placement.z);
    if (placement.layer)
        pos.y = SurfaceHeight(placement.x, placement.z);
    Footprint footprint{};
    At<void (*)(Footprint*, const Item*, u32)>(makeFootprint)(&footprint, &placement.item,
                                                              placement.rotation);
    const auto n = At<u32 (*)(const Footprint*)>(unitCount)(&footprint);
    int left = 0, right = 0, top = 0, bottom = 0;
    for (unsigned i = 1; i < n && i < maxFootprintUnits; ++i) {
        auto delta = At<const int* (*)(const Footprint*, u32)>(unitOffset)(&footprint, i);
        left = of_std::min(left, delta[0]);
        right = of_std::max(right, delta[0]);
        top = of_std::min(top, delta[1]);
        bottom = of_std::max(bottom, delta[1]);
    }
    pos.x += 16.f * (left + right);
    pos.z += 16.f * (top + bottom);
}
OF_COMPACT bool Covers(const Placement& arg, int x, int z) {
    if (Loose(arg))
        return arg.x == x && arg.z == z;
    Footprint footprint{};
    At<void (*)(Footprint*, const Item*, u32)>(makeFootprint)(&footprint, &arg.item, arg.rotation);
    unsigned n = At<u32 (*)(const Footprint*)>(unitCount)(&footprint);
    for (unsigned i = 0; i < n && i < maxFootprintUnits; ++i) {
        const int* delta = At<const int* (*)(const Footprint*, u32)>(unitOffset)(&footprint, i);
        if (x == arg.x + delta[0] && z == arg.z + delta[1])
            return true;
    }
    return false;
}

// Index by 4x4 anchor blocks. Native footprints reach at most two
// tiles from the anchor. Hash collisions still require an exact unit match.
Displayed* tiles[32]{};  // Several blocks can land in the same bucket.
Displayed*& Block(int x, int z) {
    return tiles[(unsigned(x) + 7u * unsigned(z)) & 31];
}
OF_COMPACT void Index(Displayed& display) {
    auto& secondDisplay = Block(display.placed.x >> 2, display.placed.z >> 2);
    display.tileNext = secondDisplay;
    secondDisplay = &display;
}
OF_COMPACT void Unindex(Displayed& display) {
    auto** link = &Block(display.placed.x >> 2, display.placed.z >> 2);
    while (*link && *link != &display)
        link = &(*link)->tileNext;
    if (*link)
        *link = display.tileNext;
    display.tileNext = nullptr;
}
OF_COMPACT Displayed* AtUnit(int x, int z, const Displayed* except, int layer) {
    for (int a = (x - 2) >> 2; a <= ((x + 2) >> 2); ++a)
        for (int b = (z - 2) >> 2; b <= ((z + 2) >> 2); ++b)
            for (auto* display = Block(a, b); display; display = display->tileNext)
                if (!display->removed && display != except &&
                    (layer < 0 || display->placed.layer == layer) &&
                    unsigned(x - display->placed.x + 2) <= 4 &&
                    unsigned(z - display->placed.z + 2) <= 4 && Covers(display->placed, x, z))
                    return display;
    return nullptr;
}
bool Occupied(int x, int z, const Displayed* except) {
    return AtUnit(x, z, except) != nullptr;
}
LocalPlayer localPlayer{};
OF_COMPACT bool Solid(const Displayed& display) {
    const auto* meta = At<const u8* (*)(const Item*)>(collisionParam)(&display.placed.item);
    if (meta && (meta[4] & 4))
        return false;
    return true;
}
bool BlocksStep(const Displayed& display) {
    return !Live(display) && Solid(display);
}
OF_COMPACT bool NpcObstacle(int x, int z) {
    auto* display = AtUnit(x, z, nullptr, 0);
    return display && Solid(*display);
}
bool NpcRoute(int x, int z, u32 field) {
    return OF_ORIGINAL(npcRoute, bool, x, z, field) ||
           (managedScene && managedStage == 0 && !displays.empty() && CurrentStage() == 0 &&
            NpcObstacle(x, z) && Offline());
}

// A villager can skip MoveTest outside the camera even with a resident
// model. Players still use the native body for all resident furniture.
void ConstrainStep(Center* to, const Center* from, float radius, bool villager) {
    if (of_std::fabs(to->x - from->x) < 16 && of_std::fabs(to->z - from->z) < 16) {
        for (int axis = 0; axis < 2; ++axis) {
            auto& value = axis ? to->z : to->x;
            const float old = axis ? from->z : from->x;
            if (value == old)
                continue;
            Center edge = *to;
            if (!axis)
                edge.z = from->z;
            const float r = value > old ? radius : -radius;
            (axis ? edge.z : edge.x) += r;
            // The 31-unit villager diameter spans at most two 32-unit
            // rows. Test both, then reject only actual circle overlap.
            float& side = axis ? edge.x : edge.z;
            const float center = side;
            for (int i = 0; i < (villager ? 2 : 1); ++i) {
                if (villager)
                    side = center + (i ? radius : -radius);
                int x, z;
                At<void (*)(int*, int*, const Center*)>(worldToUnit)(&x, &z, &edge);
                auto* display = AtUnit(x, z, nullptr, 0);
                if (!display || !(villager ? Solid(*display) : BlocksStep(*display)))
                    continue;
                Center c;
                At<void (*)(Center*, int, int)>(groundCenter)(&c, x, z);
                const float pivot = axis ? c.z : c.x;
                if ((old - pivot) * r >= 0 || of_std::fabs(old - pivot) < 16.f)
                    continue;
                if (villager) {
                    const float along = of_std::fabs(value - pivot) - 16.f;
                    const float across = of_std::fabs(center - (axis ? c.x : c.z)) - 16.f;
                    if (across > 0 && along > 0 &&
                        along * along + across * across >= radius * radius)
                        continue;
                }
                value = old;
                break;
            }
        }
    }
}
void PlayerStep(void* test, Center* to, const Center* from, u8* player, float radius, u32 group,
                u32 mask, u32 flags) {
    if (managedScene && !displays.empty() && player && player == localPlayer(4, true) && !held &&
        !picking)
        ConstrainStep(to, from, radius, false);
    At<void (*)(void*, Center*, const Center*, u8*, float, u32, u32, u32)>(moveTest)(
        test, to, from, player, radius, group, mask, flags);
}

// Match BsNpcMgr::CreateWalkingVillagers' free-unit search and the
// reposition operation used by AcNpc::OnBuild for an obstructed actor.
OF_COMPACT void RecoverVillager(u8* npc, const Center& pos) {
    int x, z;
    At<void (*)(int*, int*, const Center*)>(worldToUnit)(&x, &z, &pos);
    if (!NpcObstacle(x, z) || At<bool (*)(u32, bool)>(checkOrder)(14, false) ||
        At<bool (*)()>(saving)())
        return;
    Center safe;
    using Predicate = bool (*)(int, int);
    using Search = bool (*)(Center*, const Center*, int, Predicate, int, bool, int);
    if (At<Search>(npcFindFree)(&safe, &pos, 2, At<Predicate>(npcWalkable), 0, true, 0)) {
        auto table = *reinterpret_cast<const u32* const*>(npc);
        reinterpret_cast<bool (*)(u8*, u8, const Center*, u16)>(table[0xb8 / 4])(
            npc, 7, &safe, *reinterpret_cast<const u16*>(npc + 0x2e));
    }
}
void StepVillager(u8* move, bool falling) {
    auto update = At<void (*)(u8*, bool)>(npcStep);
    auto* npc = *reinterpret_cast<u8**>(move + 0x28);
    if (!managedScene || displays.empty() || !npc ||
        (*reinterpret_cast<const u32* const*>(npc))[0x30 / 4] != sites[villagerDraw] || !IsTown() ||
        !Offline()) {
        update(move, falling);
        return;
    }
    auto& pos = *reinterpret_cast<Center*>(npc + 0x14);
    if (managedStage == 0 && CurrentStage() == 0) {
        // AcNpc::Calc applies body pushes before NpcMove::Update.
        const auto& before = *reinterpret_cast<const Center*>(npc + 0x20);
        update(move, falling);
        const Center proposed = pos;
        ConstrainStep(&pos, &before, 15.5f, true);
        auto& velocity = *reinterpret_cast<Center*>(npc + 0x93c);
        if (pos.x != proposed.x)
            velocity.x = 0;
        if (pos.z != proposed.z)
            velocity.z = 0;
        RecoverVillager(npc, pos);
        return;
    }
    const Center before = pos;
    update(move, falling);
    if (before.x == pos.x && before.z == pos.z)
        return;
    auto toUnit = At<void (*)(int*, int*, const Center*)>(worldToUnit);
    int oldX, oldZ, x, z;
    toUnit(&oldX, &oldZ, &before);
    toUnit(&x, &z, &pos);
    auto* display = (x != oldX || z != oldZ) ? AtUnit(x, z, nullptr, 0) : nullptr;
    if (display && (BlocksStep(*display) || At<bool (*)(u32, bool)>(checkOrder)(14, false))) {
        pos.x = before.x;
        pos.z = before.z;
        auto& velocity = *reinterpret_cast<Center*>(npc + 0x93c);
        velocity.x = velocity.z = 0;
    }
}
int AcreId(int x, int z) {
    return (z / 16) * 16 + x / 16;
}
OF_COMPACT Acres CoveredAcres(const Placement& placement) {
    if (Loose(placement))
        return {{AcreId(placement.x, placement.z)}, 1};
    Footprint footprint{};
    At<void (*)(Footprint*, const Item*, u32)>(makeFootprint)(&footprint, &placement.item,
                                                              placement.rotation);
    const auto units = At<u32 (*)(const Footprint*)>(unitCount)(&footprint);
    Acres result{};
    if (units > maxFootprintUnits)
        return result;
    for (unsigned i = 0; i < units; ++i) {
        auto offset = At<const int* (*)(const Footprint*, u32)>(unitOffset)(&footprint, i);
        int id = AcreId(placement.x + offset[0], placement.z + offset[1]);
        if (!result.contains(id))
            result.ids[result.size++] = id;
    }
    return result;
}
OF_COMPACT bool CanEnterAcre(int id, const Displayed* moving) {
    if (moving && CoveredAcres(moving->placed).contains(id))  // Moving within a full acre is fine.
        return true;
    unsigned count = 0;
    for (const auto& display : displays)
        if (!display.removed && &display != moving && CoveredAcres(display.placed).contains(id) &&
            ++count >= acreLimit)
            return false;
    return true;
}
OF_COMPACT bool AcresHaveRoom(const Placement& target, const Displayed* moving) {
    const auto acres = CoveredAcres(target);
    for (unsigned i = 0; i < acres.size; ++i)
        if (!CanEnterAcre(acres.ids[i], moving))
            return false;
    return acres.size != 0;
}

OF_COMPACT bool FlatUnit(int x, int z) {
    auto* field = getField();
    if (!field || unsigned(x) > 255 || unsigned(z) > 255)
        return false;
    auto* block = At<void* (*)(void*, int, int)>(jumpBlock)(field, x / 16, z / 16);
    return block && At<bool (*)(void*, int, int)>(flatUnit)(block, x % 16, z % 16);
}

bool insideDisplay{};

bool ClearMotion(const Center& from, const Center& to) {
    alignas(8) u8 test[0x4c]{};
    At<void (*)(void*)>(moveInit)(test);
    const u32 mask = At<u32 (*)()>(moveMask)();
    At<void (*)(void*, const Center*, const Center*, u32, float, u32, u32, u32)>(moveTest)(
        test, &to, &from, 0, 15.f, 1, mask, 0);
    return !At<bool (*)(const void*, u32)>(moveHit)(test, 15);
}

// Main Street's two pavement attributes have flag 01 and lack PUT flag
// 02. Their foreground is still real and must remain empty. Query the
// current Field instead of substituting the village's persistent Field.
static bool checkingFurniture{};
bool FurnitureEmpty(const Item* item) {
    return At<bool (*)(const Item*)>(emptyFg)(item) ||
           (item->ID == 0x9d && (checkingFurniture || insideDisplay || held) && managedScene &&
            CurrentStage() == managedStage && RenderSession());
}
bool StreetPaving(int x, int z) {
    if (!managedScene || managedStage != Street || CurrentStage() != Street || !FlatUnit(x, z))
        return false;
    const u8 attr = At<u8 (*)(int, int, u8)>(unitAttribute)(x, z, 0);
    if (attr != 0xba && attr != 0xfc)
        return false;
    const auto* fg = At<const Item* (*)(void*, int, int, u8)>(fieldFg)(getField(), x, z, 0);
    return fg && (fg->ID == 0x9d || At<bool (*)(const Item*)>(emptyFg)(fg)) &&
           At<u32 (*)(u8, u8, u8)>(lockedSpot)(x, z, Street) == ~0u;
}

Placement* surfaceRequest{};
bool OutdoorPlaceFloor(int x, int z, u8 field) {
    // CheckPlace asks for PUT terrain on every footprint cell. On Street,
    // island and AutoCamp the surface is the player's table, independent
    // of paving or ground permissions. Keep all other native checks.
    if (!field && managedStage && surfaceRequest && Support(x, z))
        return true;
    if (OF_ORIGINAL(placeFloorCall, bool, x, z, field))
        return true;
    return !field && insideDisplay && managedStage == Street && FurnitureEditAllowed() &&
           StreetPaving(x, z);
}
TileLookup tileLookup{};

OF_COMPACT bool CurrentCell(const Displayed& display, int x, int z) {
    // 0x576354 caches the transformed footprint at AcFtr+0x684.
    if (!display.actor || display.actor[0x5f8] != 2)
        return false;
    const auto* tiles = reinterpret_cast<const int*>(display.actor + 0x684);
    if (unsigned(tiles[0]) > maxFootprintUnits)
        return false;
    for (int i = 0; i < tiles[0]; ++i)
        if (tiles[5 + 2 * i] == x && tiles[6 + 2 * i] == z)
            return true;
    return false;
}

bool ClearFurnitureUnit(int x, int z, const Displayed* moving) {
    const bool pavement = managedStage == Street && StreetPaving(x, z);
    if (pavement || Campground(managedStage)) {
        // A swept rotation may contain the actor's own starting cells.
        if (moving && CurrentCell(*moving, x, z))
            return true;
        if (!pavement) {
            // The native lookup at 4E943C uses the grid literal at 4E9558.
            // Include the campground shop's own actors, even walk-through ones.
            auto* grid = *reinterpret_cast<void* const*>(sites[stateLookup] + 0x11c);
            if (!grid || !FlatUnit(x, z) || tileLookup(grid, x, z, 0))
                return false;
        }
        Center center{};
        At<void (*)(Center*, int, int)>(groundCenter)(&center, x, z);
        Center from = center;
        from.x += moving && CurrentCell(*moving, x - 1, z) ? 1.f : -1.f;
        if (!ClearMotion(from, center))
            return false;
        from = center;
        from.z += moving && CurrentCell(*moving, x, z - 1) ? 1.f : -1.f;
        if (!ClearMotion(from, center))
            return false;
        if (pavement)
            return true;
    }
    // Native DISPLAY (0x5cec3c) explicitly requires the village field.
    // PUT uses the same floor test as CheckPlace. Keep the slope test too.
    const bool town = managedStage == 0;
    checkingFurniture = true;
    // The last argument adds a proximity veto for other players. Existing
    // furniture is already placed, even if a visitor stands next to it.
    const bool allowed = At<bool (*)(int, int, u8, u32, bool)>(canDisplay)(x, z, managedStage,
                                                                           town ? 2 : 0, Offline());
    checkingFurniture = false;
    return allowed && (town || FlatUnit(x, z)) &&
           At<u32 (*)(u8, u8, u8)>(lockedSpot)(x, z, managedStage) == ~0u;
}

bool FitsGround(const Placement& arg, int playerX, int playerZ, const Displayed* except) {
    Footprint footprint{};
    At<void (*)(Footprint*, const Item*, u32)>(makeFootprint)(&footprint, &arg.item, arg.rotation);
    const auto count = At<u32 (*)(const Footprint*)>(unitCount)(&footprint);
    if (!count || count > maxFootprintUnits)
        return false;
    const auto center = At<void (*)(Center*, int, int)>(groundCenter);
    Center player{};
    center(&player, playerX < 0 ? arg.x : playerX, playerZ < 0 ? arg.z : playerZ);
    for (u32 i = 0; i < count; ++i) {
        const auto offset = At<const int* (*)(const Footprint*, u32)>(unitOffset)(&footprint, i);
        int x = arg.x + offset[0], z = arg.z + offset[1];
        if (static_cast<unsigned>(x) > 255 || static_cast<unsigned>(z) > 255 ||
            (x == playerX && z == playerZ) || Occupied(x, z, except) ||
            !ClearFurnitureUnit(x, z, except))
            return false;
        Center tile{};
        center(&tile, x, z);
        if (tile.y != player.y)
            return false;
    }
    return true;
}
} // namespace furniture
