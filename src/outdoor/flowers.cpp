#include "outdoor/internal.hpp"

namespace furniture {
// The top two bits of real flower flags belong to the garden (including
// watering). Keep rotations in inactive, tagged sidecar rows instead.
// This index holds row numbers only. Never retain field object pointers.
u16 flowerIndex[256];
u32 flowerGrip{};
FlowerTurn flowerTurn{};
bool flowerRefreshPending{};
extern "C" void FlowerModeChanged() {
    flowerGrip = 0;
    flowerTurn = {};
    flowerRefreshPending = true;
}

// The first matrix is built before ObjectBase::SetSortKey. Check the bound
// CGFX model instead, including when a missing alias fell back to a native flower.
OF_COMPACT bool UsesFlowerModel(const u8* object) {
    const auto* instance = *reinterpret_cast<const u8* const*>(object + 0x5c);
    if (!instance)
        return false;
    const auto* model = *reinterpret_cast<const u32* const*>(instance + 8);
    if (!model || model[1] != 0x4c444d43) // CMDL
        return false;
    // stage_flowers.py puts each mlw_ name directly after its cloned model.
    constexpr unsigned nameOffset = 0x664;
    return model[3] == nameOffset - 12 && model[nameOffset / 4] == 0x5f776c6d;
}
u8 FlowerBucket(int x, int z) {
    return u8(31 * x + z);
}
bool Flower(const Item* item) {
    return item && !(item->Flags & 0x8000) && At<bool (*)(const Item*)>(flowerKind)(item);
}
unsigned FlowerSlot(int x, int z) {
    // One hit or miss in the common case. Only a colliding bucket
    // needs a scan, starting with its first saved row.
    const u16 hint = flowerIndex[FlowerBucket(x, z)];
    if (!hint)
        return storage::NoSlot;
    const auto& rows = storage::Rows();
    const unsigned first = (hint & 0x7fff) - 1;
    const unsigned end = hint & 0x8000 ? rows.size() : first + 1;
    for (unsigned i = first; i < end; ++i) {
        const auto& record = rows[i];
        if (record.x == x && record.z == z && record.flags == storage::FlowerTag + managedStage &&
            storage::FlowerRow(record))
            return i;
    }
    return storage::NoSlot;
}
void IndexFlower(unsigned i) {
    const auto& record = storage::Rows()[i];
    auto& first = flowerIndex[FlowerBucket(record.x, record.z)];
    if (!first)
        first = i + 1;
    else if (first != i + 1)
        first = 0x8000 | of_std::min<unsigned>(first & 0x7fff, i + 1);
}
FieldMatrix nativeFieldMatrix{};
const Placement* creatingLoose{};
// Native campground stock is displayed half a tile east of its cell.
// Select ordinary outdoor coordinates only for our own foreground items.
extern "C" OF_COMPACT bool OutdoorCampShift(const Item* item, u32 stage, int x, int z) {
    if (managedScene && stage == managedStage && Campground(stage) && unsigned(x) < 256 &&
        unsigned(z) < 256) {
        auto* top = AtUnit(x, z, nullptr, 1);
        if (top && Loose(top->placed) && top->placed.item == *item)
            return false;
        if (groundField && groundField == getField()) {
            const auto i = GroundIndex(x, z);
            if (i != storage::NoSlot) {
                const auto& row = GroundRow(i);
                const Item stored(row.id, row.flags);
                if (stored == *item)
                    return false;
                // Bumping a tree creates a separate stump with its own item ID.
                // Its parent still occupies the saved foreground cell.
                const auto* cell = GroundCell(x, z);
                if (cell && *cell == stored)
                    return false;
            }
            // Throw setup can precede the field write. Pickup may already
            // have cleared the saved record when it samples the position.
            for (const auto& watch : watches)
                if (watch.frames && watch.x == x && watch.z == z &&
                    (watch.before.ID == 0x7ffe || watch.before == *item))
                    return false;
        }
    }
    return OF_ORIGINAL(campShift, bool, 0x10000000u, stage);
}
OF_COMPACT void LoosePosition(Center& out, const Placement& placement) {
    At<void (*)(Center*, const Item*, int, int, bool)>(objectPosition)(
        &out, &placement.item, placement.x, placement.z, true);
}
void FlowerMatrix(u8* obj, bool mode, float height) {
    // Add the saved angle only while the game builds this frame's matrix.
    const auto* tile = reinterpret_cast<const int*>(obj + 0x28);
    if (creatingLoose && tile[0] == creatingLoose->x && tile[1] == creatingLoose->z &&
        *reinterpret_cast<const Item*>(obj + 0x64) == creatingLoose->item) {
        LoosePosition(*reinterpret_cast<Center*>(obj + 0x40), *creatingLoose);
        *reinterpret_cast<u16*>(obj + 0x6e) = LooseYaw(*creatingLoose);
        return nativeFieldMatrix(obj, mode, height);
    }
    const auto& turn = flowerTurn;
    const bool turning = turn.ticks && tile[0] == turn.x && tile[1] == turn.z;
    if (!storageReady || !managedScene || guestScene ||
        (!turning && !flowerIndex[FlowerBucket(tile[0], tile[1])]) ||
        CurrentStage() != managedStage || !FlowerModelsEnabled() ||
        !Flower(reinterpret_cast<const Item*>(obj + 0x64)) || !UsesFlowerModel(obj))
        return nativeFieldMatrix(obj, mode, height);
    const auto i = FlowerSlot(tile[0], tile[1]);
    auto& yaw = *reinterpret_cast<u16*>(obj + 0x6e);
    const u16 saved = yaw;
    if (i != storage::NoSlot)
        yaw += (storage::Rows()[i].rotation & 3) << 14;
    if (turning)
        yaw -= turn.direction * turn.ticks * 1024;
    nativeFieldMatrix(obj, mode, height);
    yaw = saved;
}
u8* FlowerObject(int x, int z) {
    auto* area = ShownArea();
    if (!area)
        return nullptr;
    auto* obj = At<u8* (*)(const u8*, int, int)>(fieldObject)(area - 0x354c, x, z);
    return obj && Flower(reinterpret_cast<const Item*>(obj + 0x64)) ? obj : nullptr;
}
void RefreshFlower(int x, int z) {
    if (auto* obj = FlowerObject(x, z))
        FlowerMatrix(obj, false, 0.f);
}

// Rebuild cached transforms once on the field thread after a Census toggle.
// Keep the saved rows indexed so pickup and trampling can still clear them.
OF_COMPACT void RefreshFlowerAngles() {
    flowerRefreshPending = false;
    if (!storageReady || guestScene)
        return;
    const auto* area = ShownArea();
    if (!area)
        return;
    // fieldObject walks the active list at field + 0x35a4, linked at object + 8.
    for (auto* obj = *reinterpret_cast<u8* const*>(area + (0x35a4 - 0x354c)); obj;
         obj = *reinterpret_cast<u8* const*>(obj + 8)) {
        const auto* tile = reinterpret_cast<const int*>(obj + 0x28);
        if (flowerIndex[FlowerBucket(tile[0], tile[1])] &&
            Flower(reinterpret_cast<const Item*>(obj + 0x64)))
            FlowerMatrix(obj, false, 0.f);
    }
}
void TurnFlower(u8* player, FlowerTarget t, const Item* item, const float* stick) {
    const auto [x, z, face] = t;
    const float side = stick[face & 1] * (face < 2 ? -1.f : 1.f);
    const float along = stick[1 - (face & 1)];
    // Release the stick below 0.25 before another turn can start at 0.5.
    if (of_std::fabs(side) < 0.25f && of_std::fabs(along) < 0.25f)
        flowerGrip &= ~FlowerTurned;
    if (flowerTurn.ticks || (flowerGrip & FlowerTurned))
        return;
    unsigned i = FlowerSlot(x, z);
    if (of_std::fabs(side) < 0.5f || of_std::fabs(side) <= of_std::fabs(along))
        return;
    flowerGrip |= FlowerTurned;
    // Use the same signed quarter-turn as furniture for both the saved
    // orientation and the model's 16-tick movement.
    const s8 direction = side > 0 ? 1 : -1;
    unsigned previous = 0;
    if (i == storage::NoSlot) {
        i = storage::FreeSlot();
        // A pending furniture debit can reserve the first free record.
        if (i == recoveryRecord) {
            const auto& rows = storage::Rows();
            while (i < rows.size() &&
                   (i == recoveryRecord || rows[i].active || storage::FlowerRow(rows[i])))
                ++i;
        }
    } else {
        previous = storage::Rows()[i].rotation;
    }
    const unsigned turns = (previous + direction) & 3u;
    storage::Record row{};
    if (turns)
        row = {item->ID, u16(storage::FlowerTag + managedStage), u8(x), u8(z), u8(turns), 0};
    if (i != storage::NoSlot && i != recoveryRecord && storage::Set(i, row)) {
        if (turns)
            IndexFlower(i);
        flowerTurn = {u8(x), u8(z), 16, direction};
        RefreshFlower(x, z);
        GripMotion(player, side > 0 ? 164 : 165);
        if (*reinterpret_cast<void**>(soundMgrSlot))
            At<void (*)(u32, const void*, const void*, bool)>(sharedSound)(
                0x010007da, player + 0x14, player, false);
    }
}

// ModuleIndoor normally selects these three resident commands. Each
// validates the destination through OutdoorMotionGate, and reports its
// accepted state via the existing state 3/4/5 hooks. No CRO pointer is
// retained and the player never enters an unlinked Indoor action.
__attribute__((section(".text.visit"), noinline)) void MoveVisitGrip(u8* player,
                                                                     const float* stick) {
    auto* actor = held->actor;
    if (!actor || actor[0x5f8] != 2 || actor[0x7a4] || held->placed.layer ||
        *reinterpret_cast<const u16*>(player + 0x5ae) || !VisitingHost())
        return;
    const unsigned face = ((*reinterpret_cast<const u16*>(player + 0x2e) + 0x2000) >> 14) & 3;
    int x, z;
    if (!At<bool (*)(int*, int*, u8, bool)>(playerTile)(&x, &z, 4, true) ||
        DisplayAt(x + (face == 1) - (face == 3), z + (face == 0) - (face == 2), 0) != actor)
        return;
    const float side = stick[face & 1] * (face < 2 ? -1.f : 1.f);
    const float along = stick[1 - (face & 1)] * ((face == 1 || face == 2) ? 1.f : -1.f);
    const auto& body = *reinterpret_cast<const Center*>(player + 0x14);
    const auto& start = *reinterpret_cast<const Center*>(actor + 0x14);
    gripOrigin = {body.x - start.x, 0, body.z - start.z};
    ofBoot[9] = 0x631;
    const bool turn = of_std::fabs(side) > of_std::fabs(along);
    const bool push = along > 0;
    const u32 entry = turn ? OF_visitTurn : push ? OF_visitPush : OF_visitPull;
    const u32 call = entry + (turn ? 0x20 : push ? 0x4c : 0x50);
    const u32 validator = sites[motionGateCall] - 0x6c;
    if (*reinterpret_cast<const u32*>(entry) != (turn ? 0xe92d4070u : 0xe92d4030u) ||
        *reinterpret_cast<const u32*>(call) !=
            (0xeb000000u | (((validator - call - 8) >> 2) & 0xffffff)))
        return;
    if (turn) {
        const s16 angle = side > 0 ? 0x4000 : -0x4000;
        if (reinterpret_cast<bool (*)(u8*, const s16*, bool)>(entry)(actor, &angle, false))
            GripMotion(player, side > 0 ? 164 : 165);
    } else if (reinterpret_cast<bool (*)(u8*, s16)>(entry)(actor, s16(face << 14)))
        GripMotion(player, push ? 163 : 161);
}
extern "C" const float* ReadFlowerStick(u8* player) {
    const auto* stick = OF_ORIGINAL(playerStickCall, const float*);
    if ((!flowerGrip && !visitGrip) || player != localPlayer(4, false))
        return stick;
    const auto motion = *reinterpret_cast<const u16*>(player + 0x224);
    const bool turning = motion == 164 || motion == 165;
    static constexpr float neutral[2] = {};
    if (visitGrip) {
        if (VisitMoving())
            return neutral;
        if (held && held->actor && ActiveDisplay(held->actor) && PocketsClosed() &&
            At<bool (*)(u32)>(holdButton)(1) && (player[0x1a9] == 6 || !player[0x1a9])) {
            const bool tilt = of_std::fabs(stick[0]) >= 0.5f || of_std::fabs(stick[1]) >= 0.5f;
            if (tilt)
                held->releaseArmed = false;
            bool company = false;
            if (!tilt)
                visitGrip = Holding;
            if (tilt && !guestScene && visitGrip == Holding && FurnitureEditAllowed(&company)) {
                ofBoot[9] = 0x630;
                visitGrip = Tilted;
                MoveVisitGrip(player, stick);
            }
            if (!company) {
                if (!VisitMoving() && motion != 159)
                    GripMotion(player, 159);
                return neutral;
            }
            At<void (*)(u8*, u32, u32, const void*)>(visitorRejection)(player, 9, 1,
                                                                       held->actor + 0x14);
        }
        visitGrip = Released;
        if (motion >= 159 && motion <= 165 && (player[0x1a9] == 6 || !player[0x1a9]))
            At<void (*)(u8*, float)>(flowerIdle)(player, 4.f);
        return neutral;
    }
    auto& turn = flowerTurn;
    if (turn.ticks) {
        const bool active =
            managedScene && !guestScene && CurrentStage() == managedStage && Offline();
        if (!active || !InteractionFree(player) || At<Gate>(saving)())
            turn.ticks = 0;
        else
            --turn.ticks;
        if (active)
            RefreshFlower(turn.x, turn.z);
        if (turn.ticks)
            return neutral;
        turn = {};
    }
    const FlowerTarget t{int((flowerGrip >> 8) & 255), int(flowerGrip & 255),
                         (flowerGrip >> 16) & 3};
    int px, pz;
    if (managedScene && !guestScene && CurrentStage() == managedStage &&
        At<bool (*)(u32)>(holdButton)(1) && !At<bool (*)(u32)>(trigButton)(1 | 16) &&
        !At<Gate>(saving)() && At<bool (*)(int*, int*, u8, bool)>(playerTile)(&px, &pz, 4, true) &&
        px + (t.face == 1) - (t.face == 3) == t.x && pz + (t.face == 0) - (t.face == 2) == t.z) {
        if (const auto* item = GripTarget(player, t)) {
            if (turning && At<bool (*)(u8*, unsigned)>(flowerMotionEnd)(player + 0x1b4, 0))
                GripMotion(player, 159);
            TurnFlower(player, t, item, stick);
            return neutral;
        }
    }
    if ((motion == 159 || turning) && (player[0x1a9] == 6 || !player[0x1a9])) {
        // Let a quick release finish the turn while stationary. Never
        // withhold walking input or replace another action's animation.
        if (turning && stick[0] == 0 && stick[1] == 0 && !At<bool (*)(u32)>(trigButton)(1 | 16) &&
            InteractionFree(player) &&
            !At<bool (*)(u8*, unsigned)>(flowerMotionEnd)(player + 0x1b4, 0))
            return stick;
        At<void (*)(u8*, float)>(flowerIdle)(player, 4.f);
    }
    flowerGrip = 0;
    return stick;
}

// Keep VFP contact math and the native hook entry in ARM. The action
// selection fits in Thumb alongside the other streaming callbacks.
__attribute__((noinline)) bool MakeGripContact(u8* actor, u8* player, int x, int z, int dx,
                                               int dz) {
    Center normal{-float(dx), 0, -float(dz)};
    Center tile, pos;
    At<void (*)(Center*, int, int)>(groundCenter)(&tile, x, z);
    of_std::memcpy(&pos, player + 0x14, sizeof(pos));
    const float gap = (tile.x - pos.x) * dx + (tile.z - pos.z) * dz - 16.f;
    if (gap > 16.f || of_std::fabs(tile.y - pos.y) > 1.f)
        return false;
    At<void (*)(u8*, const Center*, u8*, float)>(contactGeometry)(actor, &normal, player,
                                                                  of_std::max(0.f, gap));
    return true;
}
} // namespace furniture
