#include "outdoor/internal.hpp"

namespace furniture {
OF_COMPACT unsigned FreeBanks() {
    Scene scene{};
    if (!ReadScene(scene) || !scene.manager || !scene.linked || scene.stage != managedStage)
        return 0;
    // Native town actors share the manager, just as the shop actors do.
    // A just-created process may not yet have registered in the slot array.
    const auto capacity = of_std::min(actorBlocks ? actorBlocks : managerBanks, scene.capacity);
    unsigned used = scene.occupied;
    unsigned leases = scene.leased;
    for (const auto& display : displays) {
        if (!display.actor)
            continue;
        if (!InFurnitureSlots(scene, display.actor))
            ++used;
        if (!*reinterpret_cast<void* const*>(display.actor + 0x318))
            ++leases;
    }
    return used < capacity && leases < managerBanks
               ? of_std::min(capacity - used, managerBanks - leases)
               : 0;
}
// ProcessManager::Create sets Process +8 and runs Initialize before returning.
// Only setup callbacks may use this argument while Spawn still lacks an actor.
// A deferred initialization takes the normal, already-published Owner path.
static Displayed* creating{};
OF_COMPACT Displayed* SetupOwner(const u8* actor) {
    if (creating && managedScene && actor &&
        *reinterpret_cast<const Placement* const*>(actor + 8) == &creating->argument)
        return creating;
    return Owner(actor);
}

OF_COMPACT bool Spawn(Displayed& display) {
    display.soundQueued = display.chairSitQueued = false;
    display.gyroidLoadDelay = 0;
    display.switchConsumed = display.releaseArmed = false;
    display.move = {};
    display.argument = display.placed;
    display.argument.type = display.firstAppearance ? 1 : 0;
    display.restorePower = display.power != 0;
    auto* previous = creating;
    creating = &display;
    display.actor = static_cast<u8*>(reinterpret_cast<CreateActor>(Factory())(&display.argument));
    creating = previous;
    if (display.actor) {
        ++streamStats.created;
        display.anchored = false;
        display.handoff = 0;
        display.coldFrames = 0;
        display.firstAppearance = false;
    }
    return display.actor != nullptr;
}
void Retire(Displayed& display) {
    if (!display.actor || display.retiring)
        return;
    display.move = {};
    display.retiring = true;  // The actor still owns its slot until teardown.
    At<void (*)(u8*)>(stopProcess)(display.actor);
}
extern "C" u8* OutdoorTableParent(void* grid, int x, int z, u8* child) {
    if (auto* top = SetupOwner(child); top && CurrentStage() == managedStage) {  // Look under it.
        auto* base = DisplayAt(top->placed.x, top->placed.z, 0);
        return base != child ? base : nullptr;
    }
    return OF_ORIGINAL(tableParent, u8*, grid, x, z, 0u);
}
Destroy destroy{};
void DestroyDisplay(u32 kind, u8* actor) {
    return DestroyDisplayImpl(kind, actor);
}
OF_COMPACT void DestroyDisplayImpl(u32 kind, u8* actor) {
    auto* resource = kind == 0x205 ? ResourceFor(actor) : nullptr;
    auto* display = kind == 0x205 ? nullptr : Owner(actor);
    if (display) {
        display->anchored = false;
        display->move = {};
    }
    // A streamed-out base can lose its slot while its top stays live.
    // Drop the link before another actor can claim the same slot.
    if (display && !display->placed.layer)
        for (auto& top : displays) {
            if (!top.placed.layer || !top.actor || top.actor[14] != 1)
                continue;
            auto& slot = *reinterpret_cast<s16*>(top.actor + 0x60c);
            if (slot >= 0 && Covers(display->placed, top.placed.x, top.placed.z))
                slot = -1;
        }
    destroy(kind, actor);
    if (kind == 0x205) {
        if (resource)
            ReleaseView(*resource);
        return;
    }
    if (display) {
        ++streamStats.destroyed;
        cache = {};
        display->actor = nullptr;
        display->coldFrames = 0;
        display->talkRequested = display->stereoMenuTarget = false;
        display->retiring = false;
        if (held == display)
            held = nullptr;
        if (pendingTap == display)
            pendingTap = nullptr;
        if (picking == display)
            picking = nullptr;
    }
}
static OF_COMPACT void SeedPower(u8* actor) {
    // Seed current AND requested power before AcFtr::EndInitialize selects
    // its initial state. Setting just the request later plays a switch cue.
    auto* display = SetupOwner(actor);
    if (display && display->power >= 1 && display->power <= 2 && !IsSpeaker(actor) &&
        !IsOrgelClass(actor) && !At<bool (*)(u8*)>(gyroidKind)(actor)) {
        const auto* param = *reinterpret_cast<const u8* const*>(actor + 0x5f0);
        const u8 kind = param ? param[0x11] : 0; // item::ParamItemEntry::ftr
        // AcFtrTrigger and AcFtrLoopTrigger return to idle on creation.
        // Replaying their last request later would fire a new action.
        if ((kind >= 3 && kind <= 5) || kind == 85)
            display->restorePower = false;
        else
            At<void (*)(u8*, u32, bool)>(requestPower)(actor, display->power - 1, false);
    }
}
void SetupDisplayActor(u8* actor, u32 mode, u32 offset, u32 angle, u32 flags) {
    SeedPower(actor);
    setupActor(actor, mode, offset, angle, flags);
}

OF_COMPACT void UpdatePower(Displayed& display) {
    auto* actor = display.actor;
    const bool stereo =
        (*reinterpret_cast<const u32* const*>(actor))[0x50 / 4] == sites[audioMessage];
    const bool gyroid = At<bool (*)(u8*)>(gyroidKind)(actor);
    // Closed and playing boxes can both have 1 in the two switch bytes.
    // Only the native one-shot state machine owns their playback.
    if (IsOrgelClass(actor)) {
        display.restorePower = false;
        display.power = 0;
        return;
    }
    if (gyroid && (!display.power || display.restorePower)) {
        if (display.power == 1) {
            DeliverState(actor, 0, ~0u, ~0u);
            display.restorePower = false;
            return;
        }
        if (!gyroidModule.handle || !outdoorMusic || !display.soundQueued)
            return;
        if (display.gyroidLoadDelay) {
            --display.gyroidLoadDelay;
            return;
        }
        auto* sound = *reinterpret_cast<u8**>(actor + 0x300);
        if (!sound || actor[0x7a2] != actor[0x7a3])
            return;
        if (!actor[0x7a3]) {
            // Native arbitration must admit a new voice before state 1.
            StartGyroid(display, 0);
        } else if (!*reinterpret_cast<const u32*>(sound + 0x88)) {
            // Early state 1 can advance to a dance state before its bank loads.
            // +88 is the playback state set by 278038 only after
            // soundLoaded and the native start method have succeeded.
            DeliverState(actor, 1, ~0u, ~0u);
        }
        if (actor[0x7a3] != 1 || !*reinterpret_cast<const u32*>(sound + 0x88)) {
            display.gyroidLoadDelay = 15;
            return;
        }
        display.restorePower = false;
        display.power = 2;
        RecordPlacement(display);
        return;
    }
    if (!stereo && !actor[0x7a5] && !gyroid)
        return;
    if (display.restorePower) {
        if (stereo && ((display.song && display.power == 2) ||
                       (guestScene && display.power == 1 && (display.stereo || actor[0x8dc])))) {
            if (!EnsureOutdoorMusic())
                return;
            Item saved(0x7ffe);
            if (display.song)
                At<void (*)(Item*, u32, u32)>(makeSongItem)(&saved, 47, display.song - 1);
            auto* data = SpeakerState(display);
            if (!data)
                return;
            Item queued = guestScene ? Item(0x7ffe) : data->items.next;
            if (!ApplyTrack(actor, display.power == 2 ? 3 : 0, display.songStart,
                            display.songStart >> 32, &saved, &queued))
                return;
        } else if (stereo || actor[0x7a3] != display.power - 1) {
            // Keep live visit changes and classes that override their initial
            // state (including campground TVs) on the native transition path.
            At<void (*)(u8*, u32, bool)>(requestPower)(actor, display.power - 1, true);
        }
        display.restorePower = false;
        return;
    }
    if (stereo && display.song)
        return; // The room voice can change independently of this switch.
    const u8 state = actor[0x7a3];
    if (state <= 1 && state == actor[0x7a2] && display.power != state + 1) {
        display.power = state + 1;
        RecordPlacement(display);
    }
}
} // namespace furniture
