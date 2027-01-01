#include "outdoor/internal.hpp"

namespace furniture {
u32 RunPocketReturn(u32 context, u32 low, u32 high) {
    return RunPocketReturnImpl(context, low, high);
}
OF_COMPACT u32 RunPocketReturnImpl(u32 context, u32 low, u32 high) {
    if (!pendingMenu || context != pendingMenu + 0xa4)
        return menuReturn(context, low, high);
    const u32 menu = pendingMenu;
    pendingMenu = 0;
    bool company = false;
    if (!FurnitureEditAllowed(&company)) {
        status.store(Status::Refused);
        if (company) {
            // nativeDisplay +0x118 selects the pocket error state. Its
            // initializer reads SYS_Error[menu+0xdc] after the menu returns.
            const auto* error = *reinterpret_cast<const u32* const*>(sites[nativeDisplay] + 0x1cc);
            // Display uses SYS_Error 012. Moving furniture uses action label 009.
            *reinterpret_cast<u32*>(menu + 0xdc) = 12;
            return menuReturn(context, error[0], error[1]);
        }
        return menuReturn(context, low, high);
    }
    // 0x19EE20 runs each tick. The finished selector (0x71DE5C)
    // continues to expose its selected row until 0x8176E4 changes state.
    // Let the actor destructor finish before starting the native Display.
    // Never cache an actor or pocket pointer during the wait.
    if (bankWait < 20 && !FreeBanks()) {
        ++bankWait;
        pendingMenu = menu;
        return 0;
    }
    insideDisplay = true;
    const u32 result = At<Display>(nativeDisplay)(menu, &selectedItem);
    insideDisplay = false;
    pendingStep = {};
    if (placing && placing->recordSlot == storage::NoSlot) {
        placing->removed = true;
        Retire(*placing);
    }
    placing = nullptr;
    if (status.load() == Status::Busy)
        status.store(Status::Refused);
    return result;
}
// Display shares this call with Drop. Leave ordinary drops up to the game.
int FindPocketPlacement(Placement* out, const Item* item, u32 mode) {
    if (!insideDisplay)
        return searchPlace(out, item, mode);
    if (*item != selectedItem || !Eligible(*item))
        return 4;
    const int result = PrepareFurniture(*out, *item);
    ofBoot[9] = 0x100 | u32(result);
    if (result)
        return result;
    // SYS_Error 014 is a placement limit. PrepareFurniture already
    // counted each record once in each covered acre. Actor capacity
    // controls when CreatePocketFurniture can instantiate the record.
    if (displays.full())
        return 1;
    if (!storageReady || !ReserveRecovery()) {
        OSD::Notify(storageReady && storage::Ready() ? "Outdoor placement storage full"
                                                     : "Native furniture save unavailable");
        return 4;
    }
    return 0;
}
void* CreatePocketFurniture(const Placement* arg) {
    return CreatePocketFurnitureImpl(arg);
}
OF_COMPACT void* CreatePocketFurnitureImpl(const Placement* arg) {
    const auto create = reinterpret_cast<CreateActor>(Factory());
    if (!insideDisplay)
        return create(arg);
    if (displays.full())
        return nullptr;
    auto& display = displays.emplace_back();
    display.placed = *arg;
    placing = &display;
    ofBoot[9] = 0x300;
    // Native Display goes directly from its factory call to the
    // pocket debit without using the return. Queue only bank pressure.
    // A real factory failure still cancels the transaction.
    const bool defer = !FreeBanks();
    if (!defer && !Spawn(display)) {
        OSD::Notify(Utils::Format("Actor creation refused at %u,%u with %u banks free",
                                  unsigned(arg->x), unsigned(arg->z), FreeBanks()));
        placing = nullptr;
        displays.pop_back();
        status.store(Status::Refused);
        return nullptr;
    }
    ofBoot[9] = defer ? 0x401 : 0x400;
    Index(display);
    status.store(Status::Created);
    return display.actor;
}
u32 DebitPocketSlot(u32 inventory, u32 slot, const Item* value, u32 lock, u32 update) {
    return DebitPocketSlotImpl(inventory, slot, value, lock, update);
}
OF_COMPACT u32 DebitPocketSlotImpl(u32 inventory, u32 slot, const Item* value, u32 lock,
                                   u32 update) {
    if (!insideDisplay)
        return debitSlot(inventory, slot, value, lock, update);
    const unsigned dest = recoveryRecord;  // Use the slot reserved when we picked Display.
    recoveryRecord = storage::NoSlot;
    const u32 player = At<u32 (*)()>(savePlayer)();
    if (!FurnitureEditAllowed() || CurrentStage() != managedStage || At<Gate>(saving)())
        return 0;
    if (pendingStep.player &&
        (pendingStep.player != localPlayer(4, true) ||
         of_std::memcmp(pendingStep.player + 0x14, &pendingStep.start, sizeof(Center))))
        return 0;
    if (!placing || placing->removed || (!placing->actor && !placing->firstAppearance) ||
        !storageReady || !storage::Ready() || dest >= storage::Capacity ||
        storage::Rows()[dest].active || storage::FlowerRow(storage::Rows()[dest]) || !player ||
        slot != selectedSlot || slot >= 16 || inventory != player + 0x6bd0 ||
        *value != Item(0x7ffe) || reinterpret_cast<Item*>(inventory)[slot] != selectedItem ||
        reinterpret_cast<u8*>(inventory)[0x40 + slot])
        return 0;
    // Stage the record before the synchronous native pocket debit. There is
    // no dresser access. Roll it back if the pocket was not actually cleared.
    if (!storage::Set(dest, RowFor(*placing)))
        return 0;
    debitSlot(inventory, slot, value, lock, update);
    if (reinterpret_cast<Item*>(inventory)[slot] != Item(0x7ffe)) {
        storage::Set(dest, {});
        OSD::Notify("Native pocket debit refused");
        return 0;
    }
    placing->recordSlot = dest;
    ofBoot[9] = placing->actor ? 0x500 : 0x501;
    if (VisitingHost())
        placementNotices = 14;
    if (pendingStep.player) {
        of_std::memcpy(pendingStep.player + 0x14, &pendingStep.end, sizeof(Center));
        pendingStep = {};
    }
    return 1;
}
StageTest stageTest{};
// ScStage::UpdateInitialize uses this result solely to decide whether
// its own LoadSplit reads Item/Param/ItemIndoor.bin into the stage heap.
bool LoadFurnitureItemTable(u32 mask, u32 stage) {
    return stageTest(mask, stage) || (OutdoorStage(stage) && RenderSession());
}
u32 contactTable{};

// Only the host can display furniture. Visitor drops use LooseDrop.
OF_COMPACT bool ShowDisplay(bool pocketFurniture) {
    const auto state = status.load();
    return (state == Status::Ready || state == Status::Refused || state == Status::Created ||
            state == Status::Busy) &&
           !guestScene && managedScene && CurrentStage() == managedStage &&
           (Offline() || (pocketFurniture && VisitingHost())) && !At<bool (*)()>(saving)();
}

extern "C" u32 OutdoorAppendRow(PocketRow* rows, u32 count, const Item* item, u32 lock) {
    ofBoot[4] = CurrentStage();
    ofBoot[5] = managedStage;
    ofBoot[6] = static_cast<u32>(status.load());
    ofBoot[7] = item ? item->ID : 0;
    ofBoot[8] = (count << 16) | (lock & 0xffff);
    ofBoot[9] = 0;
    if (!item || !Eligible(*item) || lock || count > 5 || rows[count].label != 0xb ||
        rows[count].action != 0x29 || !ShowDisplay(true))
        return 0;
    ofBoot[9] = 1;
    for (unsigned i = 0; i < count; ++i) {
        if (rows[i].label == 0x16) {
            rows[i].action = displayAction;
            return 0;
        }
    }
    if (count == 5)
        return 0;
    rows[count + 1] = rows[count];
    rows[count].label = 0x16; // SYS_2D_UI: Display
    rows[count].action = displayAction;
    rows[count].style = 7;
    return 1;
}

extern "C" bool OutdoorPocketAction(u32 gateArgument, u32 menu, u32 action) {
    const bool allowed = originalGate(gateArgument);
    const bool retry = pendingMenu && pendingMenu == menu;
    if (pendingMenu) {
        pendingMenu = 0;
        status.store(Status::Refused);
    }
    if (action != displayAction)
        return allowed;
    const u32 slot = *reinterpret_cast<const u32*>(menu + 0xcc);
    bool company = false;
    if (VisitingHost())
        FurnitureEditAllowed(&company);
    if ((allowed || company) && slot < 16 && ShowDisplay(true) &&
        !pocketLock(menu + 0x1ec0, slot)) {
        const Item* item = pocketItem(menu + 0x1ec0, slot);
        if (item && Eligible(*item)) {
            if (retry && (selectedSlot != slot || selectedItem != *item))
                return false;
            if (!retry)
                bankWait = 0;
            const auto state = status.load();
            if (state == Status::Ready || state == Status::Refused || state == Status::Created) {
                selectedItem = *item;
                selectedSlot = slot;
                pendingMenu = menu;
                status.store(Status::Busy);

            } else {
                OSD::Notify("Placement pending");
            }
        }
    }
    return false; // Native return to pockets, outside the built-in action table.
}
} // namespace furniture
