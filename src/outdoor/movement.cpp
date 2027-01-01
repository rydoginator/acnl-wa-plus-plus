#include "outdoor/internal.hpp"

namespace furniture {
Displayed* placing{};
Displayed* held{};
Center gripOrigin{};
Displayed* pendingTap{};
unsigned tapFrames{};
Displayed* picking{};
u8* pickupPlayer{};
bool pickupCredited{};
Placement pendingLoose{};
// static.crs links these member functions from ModuleIndoor. Check the
// live table before exposing a contact. On unload the SDK reinstates stubs.
OF_COMPACT bool GrabActionsLinked() {
    const auto* row = reinterpret_cast<const volatile u32*>(playerActions) + 7 * 0x62;
    const u32 base = row[0] - callbacks[0][0];
    if (!base || (base & 0xfff))
        return false;
    for (const auto& action : callbacks) {
        for (unsigned i = 0; i < 3; ++i)
            if (row[2 * i] != base + action[i] || row[2 * i + 1] != 0)
                return false;
        row += 7;
    }
    return true;
}
Gate nativeMotionGate{};
alignas(4) u8 gripRecord[64]{};
SelectContact selectContact{};
static bool releasingContact{};
u8* SelectReleaseContact(u32 table) {
    if (!held || table != contactTable || !held->actor || held->removed || held->retiring ||
        !RenderSession() || CurrentStage() != managedStage || At<Gate>(saving)() ||
        !PocketsClosed() || At<bool (*)(u32, bool)>(checkOrder)(14, false))
        return selectContact(table);
    auto* record = reinterpret_cast<u32*>(table);
    const bool empty = *record == ~0u;
    releasingContact = true;
    auto* actor = selectContact(table);
    releasingContact = false;
    if (empty)
        *record = ~0u;
    return actor;
}

bool OwnContact(u32 table, u32 layer) {
    if (!managedScene || CurrentStage() != managedStage || table != contactTable || layer > 1 ||
        !GrabActionsLinked())
        return false;
    auto* record = reinterpret_cast<u32*>(table + 64 * layer);
    if (!layer && *record == ~0u && held && held->actor && !held->retiring &&
        OwnsTownSlot(*reinterpret_cast<const u32*>(gripRecord), &held->argument) &&
        (releasingContact || At<bool (*)(u32)>(holdButton)(1)) && RenderSession() &&
        !At<Gate>(saving)() && PocketsClosed()) {
        of_std::memcpy(record, gripRecord, sizeof(gripRecord));
        Center now;
        of_std::memcpy(&now, held->actor + 0x14, sizeof(now));
        const unsigned contactOffsets[] = {8u, 20u, 32u, 44u};
        for (unsigned offset : contactOffsets) {
            auto* point = reinterpret_cast<float*>(reinterpret_cast<u8*>(record) + offset);
            point[0] += now.x - gripOrigin.x;
            point[2] += now.z - gripOrigin.z;
        }
    }
    const auto index = *record;
    // AutoCamp rebuilds the contact every frame with both alignment heights
    // set to the indoor zero plane, even while action 0x63 owns the grip.
    if (!layer && held && held->actor && !held->removed && !held->retiring &&
        OwnsTownSlot(index, &held->argument) && RenderSession() && !At<Gate>(saving)() &&
        PocketsClosed()) {
        auto* points = reinterpret_cast<float*>(record);
        points[9] = points[12] = *reinterpret_cast<const float*>(held->actor + 0x18);
        return true;
    }
    for (const auto& display : displays)
        if (display.actor && !display.retiring && OwnsTownSlot(index, &display.argument))
            return RenderSession() && !At<Gate>(saving)() && PocketsClosed();
    return false;
}

extern "C" bool OutdoorContactStage(u32 mask, u32 stage, u32 table, u32 layer) {
    return (stage == managedStage && OwnContact(table, layer)) || stageTest(mask, stage);
}

bool GrabStage(u32 mask, u32 stage) {
    return OutdoorContactStage(mask, stage, contactTable, 0);
}

// The indoor grip update calls the room permission routine via a tail
// thunk. Result 1 (non-owner) plays the effort without the room error.
// Result 2 is the shared-house rejection, mapped to SYS_Error 9 by Indoor.
u32 GripPermission() {
    if (held && held->actor && !Offline() && ActiveDisplay(held->actor) && GrabActionsLinked()) {
        const u32 base = reinterpret_cast<const volatile u32*>(playerActions)[7 * 0x62] - OF_grab0;
        const u32 caller = reinterpret_cast<u32>(__builtin_return_address(0));
        if (caller == base + OF_grab4 + 0xec &&
            *reinterpret_cast<const u32*>(caller) == 0xe3500002)
            return guestScene ? 1 : FurnitureEditAllowed() ? 0 : 2;
    }
    return OF_ORIGINAL(gripPermission, u32);
}

// AcPlayer normally publishes immediately only for actions whose table
// flag 0x08 is set. Grip actions lack it. Send the native record once on
// each transition, including a return to locomotion or cancellation.
// The local action initializer already wrote X/Z, yaw and grip arguments.
void CommitAction(u8* player, unsigned previous, unsigned next) {
    reinterpret_cast<void (*)(u8*, unsigned, unsigned)>(OF_commitAction)(player, previous, next);
    if ((next - 0x62 > 7 && previous - 0x62 > 7) || !managedScene ||
        !(player[0x171] & 0x20) || !AssignedToVisit() || CurrentStage() != managedStage ||
        player != localPlayer(4, false) || player[0x8bd] != next || next >= 235 ||
        (reinterpret_cast<const u8*>(OF_actionTableFlags)[10 * next + 7] & 8))
        return;
    const unsigned me = At<unsigned (*)()>(localNumber)();
    if (held && next >= 0x64 && next <= 0x68)
        held->releaseArmed = false;
    if (me < 4 && player[0x1ac] == me)
        reinterpret_cast<void (*)(unsigned, const void*)>(OF_sendAction)(me, player + 0x8bc);
}

// Read only the current action table. No writable CRO alias is required.
extern "C" bool OutdoorBlockedRoom(u32 caller, u32 globals) {
    if (held && held->actor && !held->retiring && !held->removed && managedScene &&
        CurrentStage() == managedStage && FurnitureEditAllowed() && GrabActionsLinked()) {
        const u32 base = reinterpret_cast<const volatile u32*>(playerActions)[7 * 0x62] - OF_grab0;
        for (u32 call : blockedCalls) {
            if (caller != base + call + 4)
                continue;
            const auto* op = reinterpret_cast<const u32*>(caller - 4);
            if (op[0] >> 24 != 0xeb)
                continue;
            const u32 roomThunk = call + 8 + (static_cast<s32>(op[0] << 8) >> 6);
            if (roomThunk < 0x180 || roomThunk > workspaces[1].nameOffset - 8)
                continue;
            const auto* thunk = reinterpret_cast<const u32*>(base + roomThunk);
            if (op[0] == (0xeb000000u | (((roomThunk - call - 8) / 4) & 0xffffff)) &&
                op[1] == 0xe3500000 && op[2] == 0xe320f000 && thunk[0] == 0xe51ff004 &&
                thunk[1] == sites[blockedRoom])
                return true;
        }
    }
    return OF_ORIGINAL(blockedEntry, bool, globals);
}
extern "C" bool OutdoorMotionFloor(int x, int z, const u8* actor) {
    if (OF_ORIGINAL(motionFloorCall, bool, x, z))
        return true;
    return managedStage == Street && held && held->actor == actor && Owner(actor) == held &&
           !held->removed && !held->retiring && FurnitureEditAllowed() && StreetPaving(x, z) &&
           !AtUnit(x, z, held, 0) && MotionContact(held);
}
bool AllowPush() {
    return insidePush || originalPushGate();
}
bool MotionFootprint(const Displayed& display, MotionTiles& tiles, const Center* shift, s16 angle) {
    At<void (*)(const u8*, MotionTiles*, const Center*, const s16*, void*)>(actorTiles)(
        display.actor, &tiles, shift, &angle, nullptr);
    return tiles.count && tiles.count <= maxFootprintUnits;
}
bool MotionFits(const Displayed& display, const MotionTiles& tiles, int px, int pz) {
    if (display.placed.layer)
        return false;
    for (unsigned i = 0; i < tiles.count; ++i) {
        const auto cell = tiles.cells[i];
        if (unsigned(cell.x) > 255 || unsigned(cell.z) > 255 || (cell.x == px && cell.z == pz) ||
            AtUnit(cell.x, cell.z, &display, 0))
            return false;
        // No new space is needed for a cell already under the moving actor.
        // Native validation still checks the field and actor state afterwards.
        if (CurrentCell(display, cell.x, cell.z))
            continue;
        if (!CanEnterAcre(AcreId(cell.x, cell.z), &display) ||
            !ClearFurnitureUnit(cell.x, cell.z, &display))
            return false;
        Center ground;
        At<void (*)(Center*, int, int)>(groundCenter)(&ground, cell.x, cell.z);
        if (ground.y != *reinterpret_cast<const float*>(display.actor + 0x18))  // No steps.
            return false;
    }
    return true;
}
OF_COMPACT bool TurnFits(const Displayed& display, s16 angle) {
    if (angle != 0x4000 && angle != -0x4000)
        return false;
    if (!CanCarry(display, 0, 0, angle > 0 ? 1 : -1))
        return false;
    int px, pz;
    if (!At<bool (*)(int*, int*, u8, bool)>(playerTile)(&px, &pz, 4, true))
        return false;
    const s16 rotationSteps[] = {static_cast<s16>(angle / 2), angle};
    for (s16 step : rotationSteps) {
        MotionTiles tiles{};
        if (!MotionFootprint(display, tiles, nullptr, step) || !MotionFits(display, tiles, px, pz))
            return false;
    }
    return true;
}

OF_COMPACT bool MotionContact(const Displayed* display) {
    // Only a local host grip may issue an AcFtr command
    // without an Indoor contact. Verify the actual manager registration.
    if (visitGrip == Tilted && held == display && !guestScene && VisitingHost()) {
        ofBoot[9] = 0x632;
        Scene scene{};
        return ReadScene(scene) && scene.stage == managedStage && scene.manager &&
               InFurnitureSlots(scene, display->actor);
    }
    return OwnContact(contactTable, 0) &&
           OwnsTownSlot(*reinterpret_cast<const u32*>(contactTable), &display->argument);
}

extern "C" bool OutdoorTurnGate(const u8* actor, const s16* angle) {
    auto* display = Owner(actor);
    if (!display || !IsTown())
        return nativeMotionGate();
    if (held == display)
        display->releaseArmed = false;
    if (!FurnitureEditAllowed() || !angle || !MotionContact(display) || !TurnFits(*display, *angle))
        return false;
    insidePush = true;
    const bool allowed = nativeMotionGate();
    insidePush = false;
    if (allowed) {
        display->releaseArmed = false;
    }
    return allowed;
}

extern "C" bool OutdoorMotionGate(const u8* actor, const Center* offset, const s16* angle) {
    Displayed* display = Owner(actor);
    if (!display || !IsTown())
        return nativeMotionGate();
    if (held == display)
        display->releaseArmed = false;
    if (!FurnitureEditAllowed() || CurrentStage() != managedStage)
        return false;
    if (!offset)
        return OutdoorTurnGate(actor, angle);
    if (!MotionContact(display))
        return false;
    const int dx = of_std::lround(offset->x / 32.f), dz = of_std::lround(offset->z / 32.f);
    if (of_std::abs(dx) + of_std::abs(dz) != 1 || of_std::fabs(offset->x - 32.f * dx) > 0.1f ||
        of_std::fabs(offset->z - 32.f * dz) > 0.1f)
        return false;
    int px, pz;
    if (!At<bool (*)(int*, int*, u8, bool)>(playerTile)(&px, &pz, 4, true))
        return false;
    MotionTiles target{};
    if (!MotionFootprint(*display, target, offset, 0))
        return false;
    // During a pull the object occupies the tile the player is vacating.
    if (target.contains(px, pz)) {
        const int rx = px + dx, rz = pz + dz;
        Center after{};
        if (!WalkStep(px, pz, rx, rz, after))
            return false;
        px = rx;
        pz = rz;
    }
    if (!MotionFits(*display, target, px, pz))
        return false;
    if (!CanCarry(*display, dx, dz))
        return false;
    insidePush = true;
    const bool result = nativeMotionGate();
    insidePush = false;
    if (result) {
        display->releaseArmed = false;
    }
    return result;
}
AppearReady appearReady{};
SlideSound slideSound{};
u32 soundMgrSlot{};
const Item* GripTarget(u8* player, FlowerTarget t) {
    if (!FlowerModelsEnabled() || unsigned(t.x) > 255 || unsigned(t.z) > 255 || !storageReady ||
        !Offline() || !InteractionFree(player) || !getField())
        return nullptr;
    auto* item = At<const Item* (*)(void*, int, int, u8)>(fieldFg)(getField(), t.x, t.z, 0);
    if (!Flower(item) || DisplayAt(t.x, t.z, 0))
        return nullptr;
    const auto* object = FlowerObject(t.x, t.z);
    return object && UsesFlowerModel(object) ? item : nullptr;
}
// Use the same bank, motion IDs and blend arguments as ModuleIndoor's
// 0x62 and 0x68 entries. Do not enter their AcFtr contact callbacks.
void GripMotion(u8* player, unsigned id) {
    if (!animationReady.load())
        return;
    using Motion = bool (*)(u8*, u32, u32, u32, float, float, float, float, float, u32);
    At<Motion>(playerMotion)(player, id, 0, 0, 0.f, 1.f, id == 159 ? 4.f : 8.f, 6.f, 6.f, 15);
}
OF_COMPACT __attribute__((noinline)) bool HandlePlayerActionImpl(u8* player, bool probe) {
    struct RestoreProbe {
        bool previous;
        ~RestoreProbe() {
            actionProbe = previous;
        }
    } scope{actionProbe};
    actionProbe |= probe;
    if (VisitMoving() && player == localPlayer(4, false))
        return true;
    if (managedScene && !guestScene && Offline() && !storage::Ready())
        return playerAction(player, probe);
    if (!managedScene || CurrentStage() != managedStage || player != localPlayer(4, false) ||
        (player[0x8c7] & 1) || (player[0x8c5] & 0x20) ||
        At<bool (*)(u32, bool)>(checkOrder)(14, false))
        return playerAction(player, probe);
    const auto trigger = At<bool (*)(u32)>(trigButton);
    const bool pickup = trigger(16);
    int x, z;
    const bool press = trigger(1);
    if ((pickup || press || At<bool (*)(u32)>(holdButton)(1)) && PocketsClosed() &&
        !At<Gate>(saving)() && At<bool (*)(int*, int*, u8, bool)>(playerTile)(&x, &z, 4, true)) {
        const unsigned face = ((*reinterpret_cast<const u16*>(player + 0x2e) + 0x2000) >> 14) & 3;
        constexpr int dx[] = {0, 1, 0, -1}, dz[] = {1, 0, -1, 0};
        x += dx[face];
        z += dz[face];
        if (!probe && flowerTurn.ticks)
            return true;
        if (!probe && !pickup && !guestScene) {
            if (press) {
                flowerGrip = 0;
                const FlowerTarget target{x, z, face};
                if (const auto* item = GripTarget(player, target)) {
                    flowerGrip = (1u << 18) | (face << 16) | (x << 8) | z;
                    GripMotion(player, 159);
                    TurnFlower(player, target, item,
                               reinterpret_cast<const float*>(player + 0x90c));
                }
            }
            if (flowerGrip)
                return true;
        }
        if (pickup && !guestScene && FurnitureEditAllowed()) {
            SurfaceQuery q{};
            if (FindSurface(q, player)) {
                if (!probe && (!q.hit->actor || Live(*q.hit)))
                    PickUp(*q.hit, player, q.hand);
                return true;
            }
        }
        if (auto* found = AtUnit(x, z, nullptr, 0); found && !found->retiring) {
            auto& display = *found;
            if (!pickup && press && !Live(display) && ReadyView(display) &&
                !of_std::memcmp(display.visual->resource->path + 11, "int_hnw_", 8)) {
                if (probe)
                    return true;
                if (InteractionFree(player) && RenderSession()) {
                    display.wakeTap = true;
                    pendingTap = &display;
                    tapFrames = 0;
                    return true;
                }
            }
            if (display.actor &&
                (display.actor[0xe] != 1 || display.actor[0xf] || display.actor[0x5f8] != 2))
                return playerAction(player, probe);
            const bool online = !Offline() || guestScene;
            if (online) {
                // Visitor Y belongs to the native loose-item path. Never
                // turn it into an A grip or a furniture inventory credit.
                if (guestScene && pickup)
                    return playerAction(player, probe);
                if (!display.actor || !FriendVisit())
                    return true;
                // The grip belongs to the table. FinishInteraction resolves
                // its live upper target again on release.
                const bool usable =
                    !pickup &&
                    (display.actor[0x7a5] || GripInteraction(display.actor) || DisplayAt(x, z, 1));
                const bool lockedHost = !guestScene && !FurnitureEditAllowed();
                if (!guestScene && pickup && !lockedHost) {
                    if (!probe)
                        PickUp(display, player);
                    return true;
                }
                if (pickup) {
                    // ModuleIndoor+524F8 maps the shared-house result to SYS_Error 9.
                    if (!probe && !held)
                        At<void (*)(u8*, u32, u32, const void*)>(visitorRejection)(
                            player, 9, 1, display.actor + 0x14);
                    return true;
                }
                // A visitor goes through the same alignment, effort and release
                // actions as in a villager's house. Motion gates stay host-only.
                if (!GrabActionsLinked() || !animationReady.load()) {
                    if (press && !actionProbe && !display.switchConsumed &&
                        InteractionFree(player)) {
                        held = &display;
                        display.releaseArmed = usable;
                        tapFrames = 0;
                        ofBoot[9] = 0x600 | (guestScene ? 1u : lockedHost ? 2u : 3u);
                        visitGrip = Holding;
                        GripMotion(player, 159);
                    }
                    return true;
                }
            } else if (pickup) {
                if (!probe)
                    PickUp(display, player);
                return true;
            }
            if (!display.actor)
                return playerAction(player, probe);
            // A can be pressed just before the collision callback reports
            // contact. Retry alignment while held only for this owned actor.
            if (!press && !pickup && held != &display &&
                (display.switchConsumed ||
                 !OwnsTownSlot(*reinterpret_cast<const u32*>(contactTable), &display.argument) ||
                 *reinterpret_cast<const u16*>(player + 0x5ae) || !(player[0x171] & 0x20) ||
                 (player[0x1a9] != 6 && player[0x1a9] != 0)))
                return playerAction(player, probe);
            if (!GrabActionsLinked()) {
                if (!probe && trigger(1)) {
                    const char* reason = "Movement: Indoor load not observed";
                    switch (indoorLoad.load()) {
                    case IndoorLoad::FileRead:
                        reason = "Movement: Indoor image did not reach linker";
                        break;
                    case IndoorLoad::NoImageSpace:
                        reason = "Movement: insufficient Indoor image space";
                        break;
                    case IndoorLoad::SizeMismatch:
                        reason = "Movement: Indoor workspace size mismatch";
                        break;
                    case IndoorLoad::Busy:
                        reason = "Movement: Indoor workspace in use";
                        break;
                    case IndoorLoad::Rejected:
                        reason = "Movement: game loader refused Indoor";
                        break;
                    case IndoorLoad::Loaded:
                        reason = "Movement: Indoor callbacks unbound";
                        break;
                    case IndoorLoad::Requested:
                        break;
                    }
                    OSD::Notify(reason);
                }
                return playerAction(player, probe);
            }
            auto* record = reinterpret_cast<u32*>(contactTable);
            const bool newContact = *record == ~0u;
            if (newContact && !MakeGripContact(display.actor, player, x, z, dx[face], dz[face]))
                return playerAction(player, probe);
            if (!OwnsTownSlot(*record, &display.argument))
                return playerAction(player, probe);
            // The indoor contact geometry uses zero for its floor plane.
            // The player copies all three alignment coordinates at 0x6546AC.
            auto* points = reinterpret_cast<float*>(record);
            const float floor = *reinterpret_cast<const float*>(display.actor + 0x18);
            points[0x24 / 4] = floor;
            points[0x30 / 4] = floor;
            if (!probe) {
                held = &display;
                if (!pickup && press && !actionProbe && !display.switchConsumed) {
                    display.releaseArmed = true;
                    tapFrames = 0;
                }
                of_std::memcpy(gripRecord, record, sizeof(gripRecord));
                of_std::memcpy(&gripOrigin, display.actor + 0x14, sizeof(gripOrigin));
            }
            // Keep native A priorities (including ordinary interactions), then
            // ask the native grab predicate before supplying outdoor contact.
            const bool reach =
                GripInteraction(display.actor) && !*reinterpret_cast<const u16*>(player + 0x5ae) &&
                (player[0x171] & 0x20) && player[0x1a9] == 6 && !At<u8* (*)()>(talkActor)();
            bool accepted =
                !online && !reach &&
                (playerAction(player, probe) || At<PlayerAction>(playerGrab)(player, probe));
            // Outdoor free roam lacks the indoor input bit at player + 0x174.
            // Use native grip alignment only for an empty-handed contact.
            if (!accepted && !*reinterpret_cast<const u16*>(player + 0x5ae) &&
                (player[0x171] & 0x20) && (player[0x1a9] == 6 || player[0x1a9] == 0)) {
                accepted =
                    probe || At<bool (*)(u8*, const float*, const u16*)>(startGrip)(
                                 player, points + 8, reinterpret_cast<const u16*>(record + 14));
            }
            if (probe && newContact)
                *record = ~0u;
            if (!probe && !accepted) {
                held = nullptr;
                display.releaseArmed = false;
            }
            return accepted || online;
        }
    }
    return playerAction(player, probe);
}
bool HandlePlayerAction(u8* player, bool probe) {
    return HandlePlayerActionImpl(player, probe);
}
} // namespace furniture
