#include "outdoor/internal.hpp"

namespace furniture {
OF_COMPACT bool IsDesign(const Item& item) {
    return item.ID == 0x33a8 || (item.ID >= 0x33aa && item.ID <= 0x33b4);
}
OF_COMPACT bool Eligible(const Item& item) {
    if (IsDesign(item))
        return false;
    if (item.ID < 0x2000 || item.ID > 0x372a)
        return false;
    const auto* entry = At<const u8* (*)(const Item*)>(itemParam)(&item);
    return entry && At<bool (*)(const u8*)>(factoryAccepts)(entry) &&
           !At<bool (*)(const u8*)>(wallItem)(entry);
}

// BsFtrMgr::IsUnitReachable skips adjacent units. Run its MoveTest
// directly for a one-unit retreat, including the native MoveBg bodies.
bool WalkStep(int x, int z, int tx, int tz, Center& to) {
    if (unsigned(tx) > 255 || unsigned(tz) > 255 || !getField() ||
        !At<const Item* (*)(void*, int, int, u8)>(fieldFg)(getField(), tx, tz, 0) ||
        At<u32 (*)(u8, u8, u8)>(lockedSpot)(tx, tz, managedStage) != ~0u || !FlatUnit(tx, tz))
        return false;
    if (auto* display = AtUnit(tx, tz, nullptr, 0); display && BlocksStep(*display))
        return false;
    Center from{};
    auto center = At<void (*)(Center*, int, int)>(groundCenter);
    center(&from, x, z);
    center(&to, tx, tz);
    const auto* player = localPlayer(4, true);
    if (!player || from.y != to.y)
        return false;
    of_std::memcpy(&from, player + 0x14, sizeof(from));
    if (of_std::fabs(from.y - to.y) > 1.f)
        return false;
    return ClearMotion(from, to);
}
StepAside pendingStep{};
SearchPlace searchPlace{};

// Keep VFP in ARM code while the placement search runs in Thumb.
bool LevelMotion(const Center& from, const Center& to) {
    return from.y == to.y && ClearMotion(from, to);
}
OF_COMPACT int PrepareFurniture(Placement& arg, const Item& item) {
    pendingStep = {};
    Scene scene{};
    if (!managedScene || !ReadScene(scene) || scene.stage != managedStage || !scene.manager ||
        !scene.linked || !getField() || !FurnitureEditAllowed() || At<bool (*)()>(saving)())
        return 4;

    int playerX = 0, playerZ = 0;
    using PlayerTile = bool (*)(int*, int*, u8, bool);
    if (!At<PlayerTile>(playerTile)(&playerX, &playerZ, 4, true))
        return 4;
    auto player = localPlayer(4, true);
    if (!player)
        return 4;
    const auto* entry = At<const u8* (*)(const Item*)>(itemParam)(&item);
    if (!entry || !At<bool (*)(const u8*)>(factoryAccepts)(entry) ||
        At<bool (*)(const u8*)>(wallItem)(entry))
        return 4;
    // FurnitureEditAllowed above also covers a host alone in this area.
    if (insideDisplay && SurfaceKind(item) - 2 <= 1) {
        surfaceRequest = &arg;
        int result = searchPlace(&arg, &item, 0);
        surfaceRequest = nullptr;
        if (!result && arg.layer == 1 && arg.item == item)
            return 0;
    }
    const unsigned yaw = *reinterpret_cast<const u16*>(player + 0x2e);
    const int facing = ((yaw + 0x2000) >> 14) & 3;
    constexpr int dx[] = {0, 1, 0, -1}, dz[] = {1, 0, -1, 0};
    // Literal pool of fgobj::FindPlaceableUnitAroundPlayer. Follow the
    // game's eight-direction order even when an added actor blocks its pick.
    const auto* order = *reinterpret_cast<const int* const*>(sites[findUnit] + 0x2f0);
    const auto* offsets = *reinterpret_cast<const signed char* const*>(sites[findUnit] + 0x2f4);
    order += 9 * (((yaw + 0x1000) >> 13) & 7);
    using Check = int (*)(Placement*, int, int, u8, const Item*, u8, int, int, u32, u32);
    bool full = false;
    auto tryTile = [&](int x, int z, int standX, int standZ, unsigned direction) {
        if (unsigned(x) > 255 || unsigned(z) > 255)
            return false;
        const unsigned placementTurns[] = {0u, 2u, 1u, 3u};
        for (unsigned turn : placementTurns) {
            const u8 rotation = (direction + 2 + turn) & 3;
            Footprint footprint{};
            At<void (*)(Footprint*, const Item*, u32)>(makeFootprint)(&footprint, &item, rotation);
            const u32 units = At<u32 (*)(const Footprint*)>(unitCount)(&footprint);
            for (u32 i = 0; i < units && units <= maxFootprintUnits; ++i) {
                const auto offset =
                    At<const int* (*)(const Footprint*, u32)>(unitOffset)(&footprint, i);
                const int ax = x - offset[0], az = z - offset[1];
                if (unsigned(ax) > 255 || unsigned(az) > 255)
                    continue;
                if (At<Check>(checkPlace)(&arg, ax, az, rotation, &item, 0, standX, standZ,
                                          direction, 0) ||
                    arg.item != item || arg.layer || arg.x != ax || arg.z != az || arg.type != 1 ||
                    !FitsGround(arg, standX, standZ))
                    continue;
                if (AcresHaveRoom(arg))
                    return true;
                full = true;
            }
        }
        return false;
    };
    for (unsigned i = 1; i < 9; ++i) {
        const int slot = order[i];
        if (unsigned(slot) >= 9)
            return 4;
        const int ox = offsets[slot], oz = offsets[9 + slot];
        const int tx = playerX + ox, tz = playerZ + oz;
        const int dir = ox && oz ? facing : oz > 0 ? 0 : ox > 0 ? 1 : oz < 0 ? 2 : 3;
        if (unsigned(tx) <= 255 && unsigned(tz) <= 255 &&
            At<bool (*)(int, int, const Center*)>(outdoorReach)(
                tx, tz, reinterpret_cast<const Center*>(player + 0x14)) &&
            At<bool (*)(int, int, int, int)>(unitReach)(playerX, playerZ, tx, tz) &&
            tryTile(tx, tz, playerX, playerZ, dir))
            return 0;
    }
    // Extend the search in the native directional order on Main Street.
    // Check every intervening step, so a farther anchor cannot jump a wall.
    if (managedStage == Street) {
        bool blocked[9]{};
        for (int radius = 1; radius <= 4; ++radius)
            for (unsigned i = 1; i < 9; ++i) {
                if (blocked[i])
                    continue;
                const int slot = order[i], ox = offsets[slot], oz = offsets[9 + slot];
                const int tx = playerX + radius * ox, tz = playerZ + radius * oz;
                if (unsigned(tx) > 255 || unsigned(tz) > 255 || !FlatUnit(tx, tz)) {
                    blocked[i] = true;
                    continue;
                }
                Center from{}, to{};
                auto center = At<void (*)(Center*, int, int)>(groundCenter);
                center(&from, tx - ox, tz - oz);
                center(&to, tx, tz);
                if (!LevelMotion(from, to)) {
                    blocked[i] = true;
                    continue;
                }
                if (radius == 1 || Occupied(tx, tz) || !ClearFurnitureUnit(tx, tz))
                    continue;
                const int dir = ox && oz ? facing : oz > 0 ? 0 : ox > 0 ? 1 : oz < 0 ? 2 : 3;
                if (tryTile(tx, tz, playerX, playerZ, dir))
                    return 0;
            }
    }
    // The current square is last. Reserve a reachable exit outside the
    // complete footprint before asking CheckPlace about the vacated unit.
    const int alternativeTurns[] = {2, 1, 3, 0};
    for (int turn : alternativeTurns) {
        int dir = (facing + turn) & 3;
        int tx = playerX + dx[dir], tz = playerZ + dz[dir];
        Center exit{};
        if (!WalkStep(playerX, playerZ, tx, tz, exit) ||
            !tryTile(playerX, playerZ, tx, tz, (dir + 2) & 3))
            continue;
        Center start{};
        of_std::memcpy(&start, player + 0x14, sizeof(start));
        pendingStep = {player, start, exit};
        return 0;
    }
    if (!full)
        OSD::Notify(Utils::Format("No clear footprint around tile %d, %d", playerX, playerZ));
    return full ? 1 : 4;
}
// The base reached its native destination. Select by the old footprint
// so a permutation of occupied cells moves every placement exactly once.
OF_COMPACT void CommitTops(const Placement& old, int dx, int dz, int turn) {
    if (old.layer || SurfaceKind(old.item) != 1)
        return;
    struct Transfer {
        Displayed* top;
        u8* obj;
    } loose[maxFootprintUnits];
    unsigned count = 0;
    for (auto& top : displays) {
        auto& p = top.placed;
        if (!p.layer || top.removed || !Covers(old, p.x, p.z))
            continue;
        if (Loose(p) && count < maxFootprintUnits) {
            auto* obj = LooseObject(p);
            loose[count++] = {&top, obj};
            if (obj)
                At<void (*)(int, int)>(clearLoose)(p.x, p.z);
        }
        Unindex(top);
        CarryPose(p, old, dx, dz, turn);
        Index(top);
        top.ranked = false;
        if (top.visual)
            top.visual->placed = false;
        if (auto* actor = top.actor) {
            // AcFtr copies the argument to +5E4. Its native origin helper
            // applies item-specific offsets. Refresh the same 216-byte
            // footprint layout consumed by the movement validator.
            top.argument.x = actor[0x5e8] = p.x;
            top.argument.z = actor[0x5e9] = p.z;
            if (turn) {
                top.argument.rotation = actor[0x5ea] = p.rotation;
                *reinterpret_cast<u16*>(actor + 0x2e) = u16(p.rotation << 14);
            }
            Center origin;
            At<void (*)(u8*, Center*)>(furnitureOrigin)(actor, &origin);
            of_std::memcpy(actor + 0x14, &origin, sizeof(origin));
            const s16 zero = 0;
            At<void (*)(u8*, u8*, const Center*, const s16*, void*)>(actorTiles)(
                actor, actor + 0x684, nullptr, &zero, nullptr);
        }
        RecordPlacement(top);
    }
    // Clear all old cells before a turn can exchange two occupants.
    // Keep the native model and shadow alive across the handoff.
    for (unsigned i = 0; i < count; ++i) {
        auto* obj = loose[i].obj;
        if (!obj)
            continue;
        auto& top = *loose[i].top;
        const auto& p = top.placed;
        auto* tile = reinterpret_cast<int*>(obj + 0x28);
        tile[0] = p.x;
        tile[1] = p.z;
        obj[0x74] = p.z; // low byte of ObjectBase::SetSortKey
        At<void (*)(Center*, int, int)>(groundCenter)(reinterpret_cast<Center*>(obj + 0x34), p.x,
                                                      p.z);
        At<void (*)(int, int)>(markLoose)(p.x, p.z);
        PositionLoose(obj, top);
    }
}
bool ReachedSlide(const Center& pos, const Displayed::Move& move) {
    return of_std::fabs(pos.x - move.x) < 0.1f && of_std::fabs(pos.z - move.z) < 0.1f;
}
// Keep the hand offset through the final frame even after an early A-up.
// Floating point instructions need the ARM entry on the 3DS.
__attribute__((section(".text.visit"), noinline)) void FollowVisitSlide(const Displayed& display) {
    auto* player = localPlayer(4, false);
    if (!player || (player[0x1a9] != 6 && player[0x1a9]))
        return;
    const auto& now = *reinterpret_cast<const Center*>(display.actor + 0x14);
    auto& body = *reinterpret_cast<Center*>(player + 0x14);
    if (display.move.dx)
        body.x = now.x + gripOrigin.x;
    if (display.move.dz)
        body.z = now.z + gripOrigin.z;
}
} // namespace furniture
