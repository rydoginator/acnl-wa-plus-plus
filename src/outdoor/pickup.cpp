#include "outdoor/internal.hpp"

namespace furniture {
const Item* PickupSoundCell(int x, int z, int layer) {
    const auto* placement = soundingPickup;
    if (placement && layer == 1 && x == placement->x && z == placement->z)
        return &placement->item;
    return OF_ORIGINAL(pickupSoundCell, const Item*, x, z, layer);
}
OF_COMPACT bool CreditPickup(Displayed& display) {
    if (LoadedTable(display))
        return false;
    if (!FurnitureEditAllowed() || CurrentStage() != managedStage || At<Gate>(saving)())
        return false;
    const unsigned record = display.recordSlot;
    const u32 player = At<u32 (*)()>(savePlayer)();
    if (!storageReady || !storage::Ready() || !player || record >= storage::Capacity ||
        !storage::Rows()[record].active)
        return false;
    const auto prior = storage::Rows()[record];
    if (Item(prior.id, prior.flags) != display.placed.item || prior.x != display.placed.x ||
        prior.z != display.placed.z || prior.rotation != RowFor(display).rotation)
        return false;
    const u32 pockets = player + 0x6bd0;
    const Item empty(0x7ffe);
    unsigned i = 0;
    while (i < 16 && (reinterpret_cast<Item*>(pockets)[i] != empty ||
                      reinterpret_cast<u8*>(pockets)[0x40 + i]))
        ++i;
    if (i == 16 && !IsDesign(display.placed.item)) {
        OSD::Notify("Your pockets are full");
        return false;
    }
    if (!storage::Set(record, {}))
        return false;
    if (!IsDesign(display.placed.item)) {
        debitSlot(pockets, i, &display.placed.item, 0, 1);
        if (reinterpret_cast<Item*>(pockets)[i] != display.placed.item) {
            storage::Set(record, prior);
            OSD::Notify("Native pocket credit refused");
            return false;
        }
    }
    display.recordSlot = storage::NoSlot;
    if (VisitingHost())
        placementNotices = 14;
    display.removed = true;
    if (Loose(display.placed)) {
        // ModuleIndoor supplies PUT_IN later at its own animation marker.
        // The common pickup cue belongs to the successful handoff only.
        if (auto* player = localPlayer(4, true)) {
            soundingPickup = &display.placed;
            At<void (*)(u8*, int, int, int, bool)>(pickupSound)(player, display.placed.x,
                                                                display.placed.z, 1, false);
            soundingPickup = nullptr;
        }
        if (picking == &display && pickupPlayer)
            pendingLoose = display.placed;
        else
            SyncLoose(display.placed, true);
    }
    if (held == &display)
        held = nullptr;
    if (pendingTap == &display)
        pendingTap = nullptr;
    if (display.actor) {
        for (unsigned slot = 0; slot < 48; ++slot) {
            if (!OwnsTownSlot(slot, &display.argument))
                continue;
            if (At<bool (*)(int, u32, u32)>(removeActor)(slot, 0, 0)) {
                PlayWithoutEmitter(display.actor, 0x01000951);
                display.retiring = true; // state 6 scales away and stops its own process
                return true;
            }
            break;
        }
        Retire(display);
    }
    return true;
}

bool PickupCredit(u8* player, const Item* item) {
    if (!pickupPlayer || player != pickupPlayer || player[0x1a9] != 0x43 || !IsTown())
        return OF_ORIGINAL(pickupCredit, bool, player, item);
    if (picking && !pickupCredited && !At<Gate>(saving)())
        pickupCredited = CreditPickup(*picking);
    picking = nullptr;
    return pickupCredited;
}
StartAction startAction{};
OF_COMPACT void PickUp(Displayed& display, u8* player, u8 hand) {
    if (LoadedTable(display) || display.removed || display.retiring ||
        (Loose(display.placed) && display.coldFrames))
        return;
    const auto* row = reinterpret_cast<const volatile u32*>(playerActions) + 7 * 0x43;
    const u32 base = row[0] - OF_pickup0;
    if (!base || (base & 0xfff) || row[1] || row[3] || row[5] || row[2] != base + OF_pickup1 ||
        row[4] != base + OF_pickup2) {
        CreditPickup(display);
        return;
    }
    const u32 save = At<u32 (*)()>(savePlayer)();
    if (!save || !storageReady || !storage::Ready() || display.recordSlot == storage::NoSlot)
        return;
    unsigned i = 0;
    const u32 pockets = save + 0x6bd0;
    while (i < 16 && (reinterpret_cast<const Item*>(pockets)[i] != Item(0x7ffe) ||
                      reinterpret_cast<const u8*>(pockets)[0x40 + i]))
        ++i;
    if (i == 16 && !IsDesign(display.placed.item)) {
        OSD::Notify("Your pockets are full");
        return;
    }
    // Native BsFtrMgr pickup descriptor. Defer actor
    // removal to the same animation event that credits the recovered item.
    struct Pickup {
        s32 slot;
        Center center;
        Item model, item;
        float height;
        u8 layer, hand, pad[2];
    };
    static_assert(sizeof(Pickup) == 32);
    Pickup context{-1, {}, display.placed.item, display.placed.item, 20.f, 0, 0, {}};
    // ModuleIndoor animates +0xbb0 but only dispatches the credit event
    // for a pocketable item or the empty sentinel at +0xbb4. Designs have
    // no pocket item. Keep their model and let CreditPickup clear the row.
    if (IsDesign(display.placed.item))
        context.item = Item(0x7ffe);
    if (display.actor)
        At<void (*)(const u8*, Center*, int)>(pickupActorCenter)(display.actor, &context.center, 0);
    else if (Loose(display.placed)) {
        context.slot = -2;
        if (auto* obj = LooseObject(display.placed))
            context.center = *reinterpret_cast<const Center*>(obj + 0x40);
        else
            LoosePosition(context.center, display.placed);
    } else
        ModelCenter(context.center, display.placed);
    if (display.placed.layer) {
        context.height = 0;
        context.layer = 1;
        context.hand = hand ? hand : 1;
    }
    Pickup previous;
    of_std::memcpy(&previous, player + 0xba0, sizeof(previous));
    of_std::memcpy(player + 0xba0, &context, sizeof(context));
    pickupPlayer = player;
    picking = &display;
    pickupCredited = false;
    if (!startAction(player, 0x43, nullptr, 0)) {
        of_std::memcpy(player + 0xba0, &previous, sizeof(previous));
        picking = nullptr;
        pickupPlayer = nullptr;
        OSD::Notify("Game refused pickup");
    }
}
} // namespace furniture
