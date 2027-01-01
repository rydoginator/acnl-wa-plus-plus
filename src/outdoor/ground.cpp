#include "outdoor/internal.hpp"

namespace furniture {
GroundWatch watches[32]{};
void* groundField{};
bool ExtraGround() {
    return managedStage == Street || Campground(managedStage);
}
Item* GroundCell(int x, int z) {
    return At<Item* (*)(void*, int, int, u8)>(fieldFg)(groundField, x, z, 0);
}
storage::Record* guestDrops{};
unsigned guestDropCount{};
const storage::Record& GroundRow(unsigned i) {
    return guestScene ? guestDrops[i] : storage::GroundRows()[i];
}
unsigned GroundFree() {
    if (!guestScene)
        return storage::GroundSlot();
    return guestDrops ? guestDropCount : storage::NoSlot;
}
unsigned GroundIndex(int x, int z) {
    const auto count = guestScene ? guestDropCount : storage::Capacity;
    for (unsigned i = 0; i < count; ++i) {
        const auto& row = GroundRow(i);
        if (row.active && row.rotation == managedStage && row.x == x && row.z == z)
            return i;
    }
    return storage::NoSlot;
}
OF_COMPACT bool LoadGround(void* field) {
    if (!field || !ExtraGround() || !managedScene || CurrentStage() != managedStage ||
        field != getField())
        return false;
    if (guestScene)
        return field == groundField && guestDrops && AssignedToVisit();
    if (!Offline() && !VisitingHost())
        return false;
    if (field == groundField)
        return true;
    const auto* garden = At<const u64* (*)()>(gardenSave)();
    if (!garden || At<bool (*)()>(saving)() ||
        !storage::OpenGround(Campground(managedStage), *garden))
        return false;
    groundField = field;
    for (const auto& row : storage::GroundRows().rows) {
        if (!row.active || row.rotation != managedStage)
            continue;
        auto* cell = GroundCell(row.x, row.z);
        if (cell && cell->ID == 0x7ffe && !Occupied(row.x, row.z) &&
            At<u32 (*)(u8, u8, u8)>(lockedSpot)(row.x, row.z, managedStage) == ~0u)
            *cell = Item(row.id, row.flags);
    }
    return true;
}
// Only mirror successful native FG writes. Guests keep a volatile list
// for pickup/shop checks and can never write the host's items to their save.
bool MirrorGround(unsigned i, u8 x, u8 z, const Item& cell) {
    const bool empty = At<bool (*)(const Item*)>(emptyFg)(&cell);
    if (empty && i == storage::NoSlot)
        return true;
    if (i == storage::NoSlot)
        i = GroundFree();
    if (i >= storage::Capacity)
        return false;
    storage::Record row{};
    if (!empty)
        row = {cell.ID, cell.Flags, x, z, u8(managedStage), 1};
    if (!guestScene)
        return storage::SetGround(i, row);
    if (empty)
        guestDrops[i] = guestDrops[--guestDropCount];
    else {
        guestDrops[i] = row;
        if (i == guestDropCount)
            ++guestDropCount;
    }
    return true;
}
OF_COMPACT bool SyncGround() {
    if (!groundField || !LoadGround(groundField))
        return true;
    for (auto& watch : watches) {
        if (!watch.frames)
            continue;
        const auto* cell = GroundCell(watch.x, watch.z);
        --watch.frames;
        if (!cell || cell->ID == 0xffff || *cell == watch.before)
            continue;
        if (!MirrorGround(GroundIndex(watch.x, watch.z), watch.x, watch.z, *cell))
            return false;
        watch.frames = 0;
    }
    return true;
}
u32 UpdateFieldArea(u8* field) {
    return UpdateFieldAreaImpl(field);
}

// Follow the foreground execution list, not the furniture update clock.
OF_COMPACT bool LooseInFlight(const u8* area, const Placement& placement) {
    for (auto* o = *reinterpret_cast<const u8* const*>(area + 0x3598 - 0x354c); o;
         o = *reinterpret_cast<const u8* const*>(o + 8)) {
        const auto* tile = reinterpret_cast<const int*>(o + 0x28);
        if (tile[0] == placement.x && tile[1] == placement.z &&
            *reinterpret_cast<const Item*>(o + 0x64) == placement.item)
            return true;
    }
    return false;
}
OF_COMPACT u8* LooseObject(const Placement& placement) {
    auto* area = ShownArea();
    auto* o = area ? At<u8* (*)(const u8*, int, int)>(fieldObject)(area - 0x354c, placement.x,
                                                                   placement.z)
                   : nullptr;
    return o && *reinterpret_cast<const Item*>(o + 0x64) == placement.item ? o : nullptr;
}
// Rebuild from the source cell each tick. Camera updates must see the
// same world position as the matrix, even after the player releases A.
void PositionLoose(u8* obj, const Displayed& top) {
    auto& pos = *reinterpret_cast<Center*>(obj + 0x40);
    LoosePosition(pos, top.placed);
    // Both modes move the slot around the pivot.
    const s16 delta = FollowTable(pos, top);
    *reinterpret_cast<u16*>(obj + 0x6e) = LooseYaw(top.placed, delta);
    nativeFieldMatrix(obj, false, 0.f);
}
// AcFtr advances +2E at 0x570EFC. Sample it at the table's matrix
// submission, using the old footprint until CommitTops reindexes it.
OF_COMPACT void TurnLoose(const Placement& base) {
    Footprint footprint{};
    At<void (*)(Footprint*, const Item*, u32)>(makeFootprint)(&footprint, &base.item,
                                                              base.rotation);
    const auto n = At<u32 (*)(const Footprint*)>(unitCount)(&footprint);
    for (unsigned i = 0; i < n && i < maxFootprintUnits; ++i) {
        auto off = At<const int* (*)(const Footprint*, u32)>(unitOffset)(&footprint, i);
        auto* display = AtUnit(base.x + off[0], base.z + off[1], nullptr, 1);
        if (display && Loose(display->placed))
            if (auto* obj = LooseObject(display->placed))
                PositionLoose(obj, *display);
    }
}
// Proc has already unlinked the throw before draining this queue.
// Select the upper layer here so the landing and resting frames meet.
bool QueuedLoose(const u8* proc, int x, int z, bool upper) {
    auto create = At<bool (*)(const u8*, int, int, bool)>(createLoose);
    if (managedScene && CurrentStage() == managedStage && proc + 0x354c == ShownArea()) {
        auto* display = AtUnit(x, z, nullptr, 1);
        if (display && Loose(display->placed) && !LooseInFlight(proc + 0x354c, display->placed)) {
            display->coldFrames = 0;
            if (LooseObject(display->placed))
                return true;
            creatingLoose = &display->placed;
            const bool ok = create(proc, x, z, true);
            creatingLoose = nullptr;
            return ok;
        }
    }
    return create(proc, x, z, upper);
}
// The foreground proc owns these models. Reacquire by cell on every
// area change, since native streaming may have destroyed the old object.
OF_COMPACT void SyncLoose(const Placement& placement, bool remove) {
    auto* area = ShownArea();
    if (!area)
        return;
    auto* proc = area - 0x354c;
    auto* obj = At<u8* (*)(const u8*, int, int)>(fieldObject)(proc, placement.x, placement.z);
    if (remove) {
        if (obj && *reinterpret_cast<const Item*>(obj + 0x64) == placement.item)
            At<void (*)(const u8*, u8*, bool, bool)>(removeLoose)(proc, obj, true, true);
    } else if (!obj &&
               At<bool (*)(const u8*, int, int)>(areaContains)(area, placement.x, placement.z)) {
        creatingLoose = &placement;
        At<bool (*)(const u8*, int, int, bool)>(createLoose)(proc, placement.x, placement.z, true);
        creatingLoose = nullptr;
    }
}
// Credit and hand rendering have separate animation markers. Keep only
// the placement value, since the display record can already be recycled.
OF_COMPACT void FinishLoosePickup() {
    if (!pendingLoose.layer)
        return;
    if (managedScene && CurrentStage() == managedStage)
        SyncLoose(pendingLoose, true);
    pendingLoose.layer = 0;
}
bool HandItemEmpty(const Item* item) {
    const bool empty = OF_ORIGINAL(handItemEmpty, bool, item);
    if (!empty && pendingLoose.layer && pickupPlayer &&
        item == reinterpret_cast<const Item*>(pickupPlayer + 0x88c) &&
        pickupPlayer[0x1a9] == 0x43 && *item == pendingLoose.item)
        FinishLoosePickup();
    return empty;
}

extern "C" u32 OutdoorDesignRows(u8* menu, u32 count, PocketRow* rows, void* pattern) {
    if (count >= 2 && count <= 5 && ShowDisplay() && rows[count - 1].action == 7) {
        bool ground = managedStage != 0;
        bool display = !At<bool (*)(void*)>(designRestricted)(pattern);
        for (unsigned i = 0; i < count; ++i) {
            if (rows[i].action == 4)
                ground = false;
            if (rows[i].action == 2)
                display = false;
        }
        if (display)
            designSlot = true;
        auto& mask = *reinterpret_cast<u16*>(menu + 1474);
        const unsigned pocketActions[] = {4u, 2u};
        for (unsigned action : pocketActions) {
            if (count == 6 || !(action == 4 ? ground : display))
                continue;
            unsigned j = count - 2;
            rows[j + 2] = rows[j + 1];
            rows[j + 1] = rows[j];
            rows[j].label = action == 4 ? 0x13e : 0x13f;
            rows[j].action = action;
            rows[j].style = 7;
            const unsigned low = (1u << j) - 1;
            mask = (mask & low) | ((mask & ~low) << 1) | ((action == 2) << j);
            ++count;
        }
    }
    OF_ORIGINAL(designRows, void, menu, count, count - 1);
    return count;
}
OF_EXPORT bool DesignAccess(void* menu, u32 kind, u32 arg) {
    return ShowDisplay() || OF_ORIGINAL(designAccess, bool, menu, kind, arg);
}
int DesignCheck(Placement* out, u32 slot, u32 mode) {
    if (!ShowDisplay())
        return OF_ORIGINAL(designCheck, int, out, slot, mode);
    return storageReady && FreeBanks() && storage::FreeSlot() != storage::NoSlot ? 0 : 4;
}
int DesignPlace(Placement* out, const Item* item, const Center* pos, u32 yaw, u32 mode) {
    if (!managedScene || CurrentStage() != managedStage)
        return OF_ORIGINAL(designPlace, int, out, item, pos, yaw, mode);
    *out = {};
    if (!ShowDisplay() || !IsDesign(*item))
        return 4;
    insideDisplay = true;
    const int result = PrepareFurniture(*out, *item);
    insideDisplay = false;
    if (result)
        *out = {};
    return result;
}
void* DesignCreate(const Placement* arg) {
    if (!managedScene || CurrentStage() != managedStage)
        return OF_ORIGINAL(designCreate0, void*, arg);
    if (!ShowDisplay() || !IsDesign(arg->item) || !storageReady || displays.full())
        return nullptr;
    const auto slot = storage::FreeSlot();
    if (slot == storage::NoSlot || !FreeBanks())
        return nullptr;
    auto& display = displays.emplace_back();
    display.placed = *arg;
    display.recordSlot = slot;
    if (!storage::Set(slot, RowFor(display)) || !Spawn(display)) {
        storage::Set(slot, {});
        displays.pop_back();
        pendingStep = {};
        return nullptr;
    }
    Index(display);
    if (pendingStep.player)
        of_std::memcpy(pendingStep.player + 0x14, &pendingStep.end, sizeof(Center));
    pendingStep = {};
    return display.actor;
}

// The pocket row, drag highlight and release share this predicate.
// Preserve slot locks and native item exclusions on all three paths.
OF_EXPORT bool queryingDrop{};
OF_EXPORT OF_COMPACT bool LooseDrop(const Item* item) {
    if (!ExtraGround() || !item || At<Gate>(saving)())
        return false;
    if (!guestScene)
        return ShowDisplay(true);
    return !(item->ID >= 0x2000 && item->ID <= 0x372a) &&
           (powerPage || visitCursor == storage::Capacity) && LoadGround(getField()) &&
           GroundFree() != storage::NoSlot;
}
OF_EXPORT bool DropMenu(void* pockets, const Item* item, u32 lock) {
    const bool outdoor = LooseDrop(item);
    if (guestScene && ExtraGround() && !outdoor)
        return false;
    // The five native foreground rocks lack ordinary pocket item metadata.
    if (outdoor && !lock && item && item->ID >= 0x98 && item->ID <= 0x9c)
        return true;
    queryingDrop = outdoor;
    const bool result = OF_ORIGINAL(dropMenu, bool, pockets, item, lock);
    queryingDrop = false;
    return result;
}
OF_EXPORT bool DropArea() {
    return queryingDrop || OF_ORIGINAL(dropArea, bool);
}
// The Y handler tests the narrower village/island mask before 661524.
// Its native pickup still handles item class, animation, pockets and FG credit.
OF_EXPORT OF_COMPACT bool OwnedGround(const Item* cell) {
    if (!cell || !groundField || groundField != getField() || !ExtraGround() || !managedScene ||
        managedStage != CurrentStage())
        return false;
    // Match the exact live cell, including flags, on both consoles.
    const unsigned count = guestScene ? guestDropCount : storage::Capacity;
    for (unsigned i = 0; i < count; ++i) {
        const auto& row = GroundRow(i);
        if (row.active && row.rotation == managedStage && Item(row.id, row.flags) == *cell &&
            GroundCell(row.x, row.z) == cell)
            return true;
    }
    // A drop may be rendered synchronously inside the field writer before
    // the sidecar is updated. Only accept a validated empty-to-item change.
    for (const auto& watch : watches)
        if (watch.frames && watch.before.ID == 0x7ffe && cell->ID != 0x7ffe &&
            GroundCell(watch.x, watch.z) == cell)
            return true;
    return false;
}
OF_EXPORT bool CampFurniture(const Item* cell) {
    if (Campground(managedStage)) {
        // CreateFieldObject keeps the exact pointer returned by GroundLoad
        // for both shop probes. Never claim a shop copy of the same item.
        auto* top =
            displays.fromStart(reinterpret_cast<void*>(u32(cell) - offsetof(Displayed, placed)));
        if (top && !top->removed && Loose(top->placed) && CurrentStage() == managedStage)
            return false;
        if (OwnedGround(cell))
            return false;
    }
    return OF_ORIGINAL(campDropShop, bool, cell);
}
OF_EXPORT const Item* PickupCell(void* field, int x, int z, u8 layer) {
    const auto* cell = OF_ORIGINAL(pickupCell, const Item*, field, x, z, layer);
    if (!layer && managedScene && ExtraGround() && CurrentStage() == managedStage &&
        field == getField() && !OwnedGround(cell))
        return nullptr;
    return cell;
}
// The field mask is also called while the player is idle. At that BL,
// r4 is the player, sp[0..1] the tile, and sp+44 the initialized item.
// Result 2 rejoins the native balloon path after the two FG searches.
extern "C" OF_EXPORT __attribute__((naked)) void PickupArea() {
    asm volatile("mov r0,lr\nmov r1,r4\nmov r2,sp\npush {r4,lr}\n"
                 "bl OutdoorItemProbe\npop {r4,lr}\ncmp r0,#2\n"
                 "addeq lr,lr,#0x5c\nbx lr");
}
extern "C" OF_EXPORT OF_COMPACT unsigned OutdoorItemProbe(u32 caller, const u8* player, int* frame) {
    if (caller == OF_itemBalloon + 4) {
        if (!query && !displays.empty() && !held && !picking && ShowDisplay() &&
            player == localPlayer(4, false)) {
            SurfaceQuery q{};
            // Filter after targeting so a displayed object cannot reveal a drop behind it.
            if (FindSurface(q, player) && Loose(q.hit->placed)) {
                const auto& placement = q.hit->placed;
                frame[0] = placement.x;
                frame[1] = placement.z;
                *reinterpret_cast<Item*>(frame + 11) = placement.item;
                return 2;
            }
        }
        return OF_ORIGINAL(pickupArea, bool);
    }
    return OF_ORIGINAL(pickupArea, bool) ||
           (ExtraGround() &&
            (ShowDisplay() || (AssignedToVisit() && managedScene &&
                               CurrentStage() == managedStage && !At<Gate>(saving)())) &&
            groundField && groundField == getField());
}
// 2FCA24 converts world units into acre and cell coordinates. Its BL to
// 57C7C8 returns success only after the foreground item copy at 57C854.
extern "C" OF_COMPACT bool OutdoorWriteCell(void* acre, const Item* value, int ux, int uz,
                                            u32 layer, void* field, int ax, int az) {
    const unsigned x = unsigned(ax) * 16 + ux, z = unsigned(az) * 16 + uz;
    bool track = !layer && field && field == groundField && managedScene && ExtraGround() &&
                 unsigned(x) <= 255 && unsigned(z) <= 255 && CurrentStage() == managedStage &&
                 LoadGround(field) && !At<bool (*)()>(saving)();
    unsigned i = storage::NoSlot;
    if (track) {
        auto* cell = GroundCell(x, z);
        i = GroundIndex(x, z);
        // A shop restock or event spawn is not a player's dropped item.
        bool requested = false;
        for (const auto& watch : watches)
            if (watch.frames && watch.x == x && watch.z == z)
                requested = true;
        track = cell && (i == storage::NoSlot ? cell->ID == 0x7ffe && requested
                                              : Item(GroundRow(i).id, GroundRow(i).flags) == *cell);
    }
    if (!OF_ORIGINAL(writeCell, bool, acre, value, ux, uz, layer))
        return false;
    // Preserve orientation across watering and wilt/revival writes. A
    // successful removal clears it even if the same species is replanted.
    if (!layer && x < 256 && z < 256 && flowerIndex[FlowerBucket(x, z)] && storageReady &&
        managedScene && !guestScene && CurrentStage() == managedStage && field == getField() &&
        Offline()) {
        const auto slot = FlowerSlot(x, z);
        if (slot != storage::NoSlot && !Flower(value))
            storage::Set(slot, {});
    }
    if (track) {
        const auto* cell = GroundCell(x, z);
        if (cell && cell->ID != 0xffff)
            MirrorGround(i, x, z, *cell);
    }
    return true;
}
OF_EXPORT bool groundSearch{}, droppingRock{};
OF_EXPORT int DesignGround(u32 slot, u32 owner) {
    groundSearch = ShowDisplay() && managedStage != 0;
    const int result = OF_ORIGINAL(designGround, int, slot, owner);
    groundSearch = false;
    return result;
}
// Both pocket checks call 0026FE64. Only flower bags and wearable
// flowers get the extra area permission, never saplings or bush starts.
OF_EXPORT bool PlantMenu(void* pockets, const Item* item) {
    if (OF_ORIGINAL(plantMenu, bool, pockets, item))
        return true;
    if (!ExtraGround() || !ShowDisplay() || !item || At<bool (*)(const Item*)>(emptyFg)(item))
        return false;
    const auto kind = At<u32 (*)(const Item*)>(songKind)(item);
    return kind == 54 || kind == 64;
}
OF_EXPORT bool planting{};
OF_EXPORT int PlantGround(const Item* item) {
    planting = groundSearch = ExtraGround() && ShowDisplay();
    const int result = OF_ORIGINAL(plantGround, int, item);
    planting = groundSearch = false;
    return result;
}
extern "C" OF_COMPACT int OutdoorDrop(const Item* item, u32 menu) {
    if (item && ShowDisplay(true) && FurnitureEditAllowed() && storageReady && storage::Ready() &&
        !displays.full()) {
        int x, z;
        u8 layer = 0;
        probingDrop = true;
        bool found = At<bool (*)(int*, int*, u8*, u32, bool)>(findUnit)(&x, &z, &layer, 0, false);
        probingDrop = false;
        if (found && layer == 1) {
            const u32 slot = *reinterpret_cast<const u32*>(menu + 0xcc);
            const u32 save = At<u32 (*)()>(savePlayer)();
            const u32 pockets = save + 0x6bd0;
            const auto record = storage::FreeSlot();
            Placement placement{*item, u8(x), u8(z), 0, 1, 0xff, {}};
            if (!save || slot >= 16 || record == storage::NoSlot || !FurnitureEditAllowed() ||
                pocketLock(menu + 0x1ec0, slot) ||
                reinterpret_cast<Item*>(pockets)[slot] != placement.item ||
                reinterpret_cast<u8*>(pockets)[0x40 + slot] || !AcresHaveRoom(placement))
                return -1;
            auto& display = displays.emplace_back();
            display.placed = placement;
            display.recordSlot = record;
            if (!storage::Set(record, RowFor(display))) {
                displays.pop_back();
                return -1;
            }
            const Item empty(0x7ffe);
            debitSlot(pockets, slot, &empty, 0, 1);
            if (reinterpret_cast<Item*>(pockets)[slot] != empty) {
                storage::Set(record, {});
                displays.pop_back();
                return -1;
            }
            Index(display);
            if (VisitingHost())
                placementNotices = 14;
            // fgobj::PlaceAction::Update, PLACE_TYPE_THROW. The sidecar
            // owns the cell, so only dispatch the presentation phase.
            struct Throw {
                Item replace, fg1, fg2;
                u8 layer, player, x, z, type, state, offset[3], stage;
            };
            static_assert(sizeof(Throw) == 0x16);
            Throw action{empty,
                         placement.item,
                         placement.item,
                         1,
                         u8(At<u32 (*)()>(localNumber)()),
                         placement.x,
                         placement.z,
                         10,
                         1,
                         {},
                         u8(managedStage)};
            creatingLoose = &placement;
            At<void (*)(Throw*)>(throwSurface)(&action);
            creatingLoose = nullptr;
            display.coldFrames = action.state == 2;
            At<void (*)(u32, u32)>(reloadPocketIcon)(menu + 0x1ec0, slot);
            return -2;
        }
    }
    groundSearch = LooseDrop(item);
    if (guestScene && ExtraGround() && !groundSearch)
        return -1;
    droppingRock = groundSearch && item && item->ID >= 0x98 && item->ID <= 0x9c;
    const int result = OF_ORIGINAL(pocketGround, int, item);
    droppingRock = false;
    groundSearch = false;
    return result;
}
OF_EXPORT bool GroundUnit(int x, int z, u8 stage, u32 mode, bool check) {
    return GroundUnitImpl(x, z, stage, mode, check);
}
OF_EXPORT OF_COMPACT bool GroundUnitImpl(int x, int z, u8 stage, u32 mode, bool check) {
    if (probingDrop && Occupied(x, z))
        return false;
    if (!groundSearch || (mode != 0 && mode != 2 && !(planting && mode == 1)))
        return OF_ORIGINAL(groundUnit, bool, x, z, stage, mode, check);
    if (!getField() || unsigned(x) > 255 || unsigned(z) > 255 || Occupied(x, z))
        return false;
    if (droppingRock) {
        int px, pz;
        if (!At<bool (*)(int*, int*, u8, bool)>(playerTile)(&px, &pz, 4, true) ||
            (x == px && z == pz))
            return false;
    }
    if (ExtraGround() && (!LoadGround(getField()) || GroundFree() == storage::NoSlot ||
                          GroundIndex(x, z) != storage::NoSlot))
        return false;
    const auto* cell = At<const Item* (*)(void*, int, int, u8)>(fieldFg)(getField(), x, z, 0);
    return cell && cell->ID == 0x7ffe && ClearFurnitureUnit(x, z);
}
OF_EXPORT Item* GroundLoad(void* field, int x, int z, u8 layer) {
    if (layer == 1 && managedScene && CurrentStage() == managedStage && field == getField()) {
        auto* display = AtUnit(x, z, nullptr, 1);
        if (display && Loose(display->placed))
            return &display->placed.item;
    }
    if (!layer && !groundField && managedScene && ExtraGround())
        LoadGround(field);
    return OF_ORIGINAL(groundLoad, Item*, field, x, z, layer);
}
OF_EXPORT bool GroundOp(const u8* op) {
    if (!OF_ORIGINAL(groundOp, bool, op))
        return false;
    if (!managedScene || !ExtraGround() || (op[14] & 1) ||
        (op[18] != 165 && op[18] != managedStage) || !LoadGround(getField()))
        return true;
    const u8 x = op[19], z = op[20];
    const auto* cell = GroundCell(x, z);
    if (!cell)
        return true;
    const unsigned index = GroundIndex(x, z);
    if (index == storage::NoSlot) {
        if (cell->ID != 0x7ffe)
            return true;
    } else {
        const auto& row = GroundRow(index);
        if (Item(row.id, row.flags) != *cell)
            return true;
    }
    GroundWatch* free = nullptr;
    for (auto& watch : watches) {
        if (watch.frames && watch.x == x && watch.z == z) {
            watch.frames = 180;
            return true;
        }
        if (!watch.frames)
            free = &watch;
    }
    if (!free || (cell->ID == 0x7ffe && GroundFree() == storage::NoSlot))
        return false;
    *free = {x, z, 180, *cell};
    return true;
}
} // namespace furniture
