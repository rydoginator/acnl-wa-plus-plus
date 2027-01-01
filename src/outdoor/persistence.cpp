#include "outdoor/internal.hpp"

namespace furniture {
unsigned recoveryRecord = storage::NoSlot;
bool ReserveRecovery() {
    recoveryRecord = storage::FreeSlot();
    return recoveryRecord != storage::NoSlot;
}
OF_COMPACT storage::Record RowFor(const Displayed& display) {
    const auto& placement = display.placed;
    return {placement.item.ID,
            placement.item.Flags,
            placement.x,
            placement.z,
            (Loose(placement) ? storage::LoosePose(placement.rotation)
                              : storage::Pose(placement.rotation, display.power, placement.layer)),
            static_cast<u8>(1 + display.song)};
}
u32 placementNotices{}, powerNotices{};
OF_COMPACT void RecordPlacement(const Displayed& display) {
    if (guestScene || display.recordSlot == storage::NoSlot)
        return;
    if (display.visitorPower) {
        if (!storage::Ready() || display.recordSlot >= storage::Capacity)
            return;
        // A guest switch is session state. Preserve the saved power even
        // when the owner later moves the same piece.
        auto row = RowFor(display);
        const auto& saved = storage::Rows()[display.recordSlot];
        row.rotation = (row.rotation & ~12u) | (saved.rotation & 12u);
        if (of_std::memcmp(&saved, &row, sizeof(row)) && FurnitureEditAllowed() &&
            storage::Set(display.recordSlot, row) && !Offline())
            placementNotices = 14;
        return;
    }
    if (Offline())
        storage::Set(display.recordSlot, RowFor(display));
    else if (VisitingHost() && storage::Ready() && display.recordSlot < storage::Capacity) {
        // A streamed-in gyroid also reports its existing power. Do not
        // invalidate every guest's snapshot on each identical restore.
        const auto row = RowFor(display);
        const auto old = storage::Rows()[display.recordSlot];
        if (of_std::memcmp(&old, &row, sizeof(row)) && storage::Set(display.recordSlot, row)) {
            const bool same = old.active && old.id == row.id && old.flags == row.flags &&
                              old.x == row.x && old.z == row.z &&
                              !((old.rotation ^ row.rotation) & ~12u);
            if (same)
                PublishPower(row);
            else
                placementNotices = 14;
        }
    }
}
// Only a local restore supplies a writable slot. A visitor still uses
// the same footprint, support, pose and native foreground rules.
OF_COMPACT __attribute__((noinline)) void RestoreRow(const storage::Record& row, unsigned slot) {
    const Item item(row.id, row.flags);
    const bool loose = storage::LooseRow(row);
    if (!loose && !IsDesign(item) && !Eligible(item))
        return;
    const bool layer = row.rotation & storage::Tabletop;
    Placement placement{item, row.x, row.z, u8(row.rotation & 3), u8(layer), u8(loose ? 0xff : 0),
                        {}};
    if (layer ? !FitsSurface(placement) : !FitsGround(placement, -1, -1))
        return;
    auto& display = displays.emplace_back();
    display.placed = placement;
    Index(display);
    display.power = storage::Power(row);
    display.song = row.active - 1;
    display.recordSlot = slot;
    display.firstAppearance = false;
}
// A field manager can tick during arrival, before the player's tile is
// visible. Both local and visiting tables must wait for that same field.
OF_COMPACT __attribute__((noinline)) bool ArrivalReady() {
    int x, z;
    auto* area = ShownArea();
    return area && At<bool (*)(int*, int*, u8, bool)>(playerTile)(&x, &z, 4, true) &&
           At<bool (*)(const u8*, int, int)>(areaContains)(area, x, z);
}
OF_COMPACT void RestorePlacements() {
    const u32 player = At<u32 (*)()>(savePlayer)();
    if (!player || !getField() || !localPlayer(4, false))
        return;
    const auto* id = reinterpret_cast<const u16*>(player + 0x5646);
    const auto* garden = At<const u64* (*)()>(gardenSave)();
    if (!id[0] || !id[11] || !garden)
        return;
    if (!ArrivalReady())  // Wait for the field to finish loading.
        return;
    restored = true;
    // Full save reload while live actors still own their creation arguments:
    // never append a second copy or free native-owned nodes prematurely.
    if (!displays.empty()) {
        storageReady = false;
        return;
    }
    if (ExtraGround())
        LoadGround(getField());
    storageReady = storage::Open(*garden) && storage::Ready() && storage::CheckLegacy(id);
    if (!storageReady) {
        OSD::Notify(Utils::Format("Native furniture save unavailable (0x%08X). See OF SAVE log.",
                                  storage::LastError()));
        return;
    }
    OSD::Notify("Native furniture storage ready");
    const auto& saved = storage::Rows();
    for (auto& hint : flowerIndex)
        hint = 0;
    for (unsigned layer = 0; layer < 2; ++layer)
        for (unsigned i = 0; i < saved.size(); ++i) {
            const auto& row = saved[i];
            if (bool(row.rotation & storage::Tabletop) != layer)
                continue;
            if (storage::FlowerRow(row) && row.flags == storage::FlowerTag + managedStage) {
                auto* cell =
                    At<const Item* (*)(void*, int, int, u8)>(fieldFg)(getField(), row.x, row.z, 0);
                if (Flower(cell)) {
                    IndexFlower(i);
                    if (FlowerModelsEnabled())
                        RefreshFlower(row.x, row.z);
                } else if (cell && Offline())
                    storage::Set(i, {});
            }
            // Later metadata rows still apply when every display slot is used.
            if (displays.full())
                continue;
            if (row.active)
                RestoreRow(row, i);
        }
}
int (*nativeCommit)(bool){};
int SaveFurniture(bool updateSecureValue) {
    const auto* garden = At<const u64* (*)()>(gardenSave)();
    if (!garden)
        return nativeCommit(updateSecureValue);
    const u64 previous = *garden;
    // Verified native 005CB118 increments the 64-bit secure generation and
    // skips zero; 001B99BC invokes it only when updateSecureValue is true.
    u64 next = previous;
    if (updateSecureValue) {
        ++next;
        if (!next)
            ++next;
    }
    if (!SyncGround())  // Include drops in this save too.
        return 8;
    if (!storage::PrepareCommit(previous, next)) {
        OSD::Notify("Native furniture save refused. No furniture commit made.");
        return 8; // Same failure result as the native archive commit routine.
    }
    const int result = nativeCommit(updateSecureValue);
    storage::FinishCommit(result == 1, *garden);
    return result;
}
int ReloadGarden() {
    // 001D4318 is the full garden read call (not a room load). Drop the old
    // RAM/temp session even when reloading the same resident and generation.
    storage::Reset();
    groundField = nullptr;
    for (auto& watch : watches)
        watch = {};
    restored = storageReady = false;
    return reinterpret_cast<int (*)()>(OF_reloadFn)();
}

bool insidePush{};
} // namespace furniture
