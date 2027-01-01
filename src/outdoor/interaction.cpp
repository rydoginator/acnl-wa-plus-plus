#include "outdoor/internal.hpp"

namespace furniture {
OF_COMPACT bool ActiveDisplay(u8* actor) {
    auto* display = Owner(actor);
    return display && !display->removed && !display->retiring && managedScene &&
           CurrentStage() == managedStage && RenderSession() && !At<bool (*)()>(saving)();
}

u32 playerActions{};
void DispatchFurnitureMessage(u8* actor, u32 message, u32 player, ActorMessage original) {
    return DispatchFurnitureMessageImpl(actor, message, player, original);
}
OF_COMPACT void DispatchFurnitureMessageImpl(u8* actor, u32 message, u32 player,
                                             ActorMessage original) {
    const bool stereo = reinterpret_cast<u32>(original) == sites[audioMessage];
    if (message != 4 || (player != 4 && (!stereo || Offline())) ||
        (!stereo && (original != chest.message || !Offline())) || !ActiveDisplay(actor)) {
        original(actor, message, player);
        return;
    }
    const auto* table = *reinterpret_cast<const u32* const*>(actor);
    auto handled = reinterpret_cast<bool (*)(u8*, u32, u32)>(table[0xf0 / 4]);
    u32 talkState = 1;
    if (stereo) {
        // The talk dispatcher supplies player 4 on both consoles. Only a
        // local order for this speaker may start a conversation in a visit.
        auto* display = Owner(actor);
        if (!display || (!Offline() && (!display->talkRequested ||
            (player != 4 && player != At<unsigned (*)()>(localNumber)())))) {
            // The caller has already put this order in its waiting state.
            // EndTalk only releases the order whose target matches the actor.
            At<bool (*)(u8*)>(endTalk)(actor);
            return;
        }
        display->talkRequested = false;
        if (guestScene || (!Offline() && !VisitingHost()))
            talkState = 4; // AcFtrAudio listener -> native track/no-record text
        else if (!GrabActionsLinked() || !EnsureOutdoorMusic() || !EnsureSpeakerState(*display)) {
            At<bool (*)(u8*)>(endTalk)(actor);
            return;
        }
        ofBoot[9] = 0x620 + talkState;
        for (auto& other : displays)
            other.stereoMenuTarget = talkState == 1 && other.actor == actor;
    }
    if (handled(actor, message, player))
        return;
    // AcFtrAudio and AcFtrChest have separate owner-talk state tables.
    const bool entered = stereo ? At<bool (*)(u8*, u32)>(audioTalkState)(actor, talkState)
                                : chest.changeTalkState(actor, 1);
    if (!entered) {
        if (stereo) {
            if (auto* display = Owner(actor))
                display->stereoMenuTarget = false;
            OSD::Notify("Stereo menu state refused");
        }
        At<bool (*)(u8*)>(endTalk)(actor);
    }
}

// Both native dispatchers use this local branch for non-room actors.
// The class requests its own next state, which may be an intermediate animation.
void DeliverState(u8* actor, u32 state, u32 arg2, u32 arg3) {
    const auto* table = *reinterpret_cast<const u32* const*>(actor);
    reinterpret_cast<void (*)(u8*, u32, u32, u32)>(table[0x98 / 4])(actor, state, arg2, arg3);
}

bool ChangeDisplayState(u8* actor, u32 state, u32 arg2, u32 arg3, u32 tail) {
    if (ActiveDisplay(actor)) {
        DeliverState(actor, state, arg2, arg3);
        return true;
    }
    return OF_ORIGINAL(changeFurnitureState, bool, actor, state, arg2, arg3, tail);
}

bool TransitionDisplay(u8* actor, u32 state, u32 arg2, u32 arg3, u32 timeLo, u32 timeHi,
                       u32 flags) {
    if (ActiveDisplay(actor)) {
        DeliverState(actor, state, arg2, arg3);
        return true;
    }
    return OF_ORIGINAL(actorTransition, bool, actor, state, arg2, arg3, timeLo, timeHi, flags);
}

u32 musicHeapSlot{}, musicInstanceSlot{};
GyroidTarget gyroidTarget;
OF_COMPACT void StartGyroid(Displayed& display, u32 beat) {
    const auto previous = gyroidTarget;
    const auto& placement = display.placed;
    gyroidTarget = {display.actor, placement.x, placement.z, placement.layer};
    gyroidCommand(managedStage, placement.x, placement.z, placement.layer, beat);
    gyroidTarget = previous;
}
OF_COMPACT void DispatchGyroid(Displayed& display, u32 beat) {
    if (display.switchConsumed || !ActiveDisplay(display.actor))
        return;
    display.switchConsumed = true;
    display.releaseArmed = false;
    // A silent, unregistered actor can still have a saved On value.
    // A tap then requests startup instead of persisting a spurious Off.
    const bool on = display.soundQueued && display.actor[0x7a3] == 1;
    display.power = on ? 1 : 2;
    display.gyroidLoadDelay = 0;
    display.restorePower = display.power == 2;
    if (!display.restorePower) {
        // 0x17D8C0 reads the live switch and routes Off through 0x4E93E4.
        if (display.actor[0x7a3] == 1)
            StartGyroid(display, beat);
        else
            DeliverState(display.actor, 0, ~0u, ~0u);
    } else if (display.soundQueued && !display.actor[0x7a3]) {
        StartGyroid(display, beat);
    }
    CommitSwitch(display);
}

OF_COMPACT bool IsSpeaker(const u8* actor) {
    return (*reinterpret_cast<const u32* const*>(actor))[0x50 / 4] == sites[audioMessage];
}
// The two ModuleFtr methods identify AcFtrRemakeOrgel even at StartInitialize.
// Its sound object is only installed later by EndInitialize.
OF_COMPACT bool IsOrgelClass(const u8* actor) {
    const auto* v = *reinterpret_cast<const u32* const*>(actor);
    return v[38] + OF_orgelTable - OF_orgel0 == (u32)v &&
           v[45] + OF_orgelTable - OF_orgel1 == (u32)v;
}
OF_COMPACT bool IsOrgel(const u8* actor) {
    if (!IsOrgelClass(actor))
        return false;
    auto* sound = *reinterpret_cast<const u32* const* const*>(actor + 0x300);
    return sound && (*sound)[0x8c / 4] == sites[orgelPlay];
}
extern "C" void OutdoorLampColor(void* material, float* rgba, u32 channel, u8* fade) {
    auto* actor = fade - 0x768;
    if (managedScene && Owner(actor) && CurrentStage() == managedStage) {
        const auto* param = *reinterpret_cast<const u8* const*>(actor + 0x5f0);
        unsigned kind = param ? (param[0x1b] >> 4) & 3 : 0;
        if (kind && kind != 3 && actor[0x7a5] && actor[0x7a3] <= 1) {
            At<bool (*)(u8*, u32, bool, bool)>(lampFade)(fade, actor[0x7a3], true, kind == 1);
            // Scale the temporary color only. Keep the actor's actual
            // switch, flash sequence and saved power independent of time.
            auto* mgr = *At<const u8* const*>(structureSlot);
            if (mgr)
                rgba[3] *= 0.2f + *reinterpret_cast<const int*>(mgr + 0x6ac8) * (0.8f / 255.f);
        }
    }
    OF_ORIGINAL(lampColor, void, material, rgba, channel);
}
OF_COMPACT bool GripInteraction(const u8* actor) {
    return IsSpeaker(actor) || IsOrgel(actor) || At<bool (*)(const u8*)>(gyroidKind)(actor);
}

static u8* finishingSwitch{};
bool ToggleFromInput(u8* actor) {
    return ToggleFromInputImpl(actor);
}
OF_COMPACT bool ToggleFromInputImpl(u8* actor) {
    if (finishingSwitch && actor != finishingSwitch)
        return false;
    auto* display = Owner(actor);
    if (!display)
        return nativeToggle(actor);
    if (!ActiveDisplay(actor) || !PocketsClosed() || display->switchConsumed)
        return false;
    // Shared-stage grips resolve tap vs hold on release. Forward
    // switch probes must not consume A before that decision.
    if (!finishingSwitch && (guestScene || (!Offline() && !FurnitureEditAllowed())))
        return false;
    // The native grip belongs to the table even when the release selector
    // chooses its upper contact. Consume the same tap on both records.
    auto* grip = display;
    if (display->placed.layer) {
        grip = Support(display->placed.x, display->placed.z);
        if (!grip || grip->switchConsumed || (held && held != grip))
            return false;
    }
    const bool press = At<bool (*)(u32)>(trigButton)(1);
    // These interactions belong to the native 0x62 alignment/reach action.
    // Do not flip the speaker power byte while waiting for its talk order.
    if (GripInteraction(actor)) {
        if (held != grip || !grip->releaseArmed || actor[0x7a4])
            return false;
        if (!actionProbe && !IsSpeaker(actor) && !IsOrgel(actor) &&
            !At<bool (*)(u32)>(holdButton)(1))
            DispatchGyroid(*display, 0);
        return true;
    }
    // The reach can outlast both A-down and the single A-up frame.
    // Keep the original tap until the matching callback consumes it.
    if (!press && !finishingSwitch && !(held == grip && grip->releaseArmed))
        return false;
    if (actionProbe)
        return actor[0x7a4] == 0;
    if (!nativeToggle(actor))
        return false;
    // Toggle writes the requested switch immediately. The current byte
    // catches up later, after the native transition finishes.
    if (actor[0x7a5] && actor[0x7a3] <= 1) {
        display->restorePower = false;
        if (Offline()) {
            // This local tap supersedes a visitor's transient switch even
            // if closing the gates kept the same actors. Save once settled.
            display->visitorPower = false;
        } else {
            display->power = actor[0x7a3] + 1;
            CommitSwitch(*display);
        }
    }
    ofBoot[9] = 0x610 | (display->placed.layer << 1) | (actor[0x7a3] & 1);
    display->switchConsumed = grip->switchConsumed = true;
    display->releaseArmed = grip->releaseArmed = false;
    return true;
}

// The native gyroid command counts playing actors and applies the sound engine's
// voice limit before it dispatches the chosen actor state at the requested tile.
static OF_COMPACT void RunGyroidImpl(u32 stage, int x, int z, u32 layer, u32 beat) {
    const auto previous = gyroidTarget;
    gyroidTarget = {};
    if (stage == managedStage && managedScene && IsTown() && RenderSession() &&
        !At<bool (*)()>(saving)()) {
        auto* actor = DisplayAt(x, z, layer);
        if (actor && At<bool (*)(u8*)>(gyroidKind)(actor)) {
            auto* owner = Owner(actor);
            if (!owner || actionProbe || !PocketsClosed() || owner->switchConsumed ||
                held != owner || !owner->releaseArmed || At<bool (*)(u32)>(holdButton)(1)) {
                gyroidTarget = previous;
                return;
            }
            gyroidTarget = previous;
            DispatchGyroid(*owner, beat);
            return;
        }
    }
    gyroidCommand(stage, x, z, layer, beat);
    gyroidTarget = previous;
}
// Keep the native BL target in ARM mode, like the other interaction hooks.
void RunGyroid(u32 stage, int x, int z, u32 layer, u32 beat) {
    RunGyroidImpl(stage, x, z, layer, beat);
}
bool SendRoomState() {
    // The two native callers share a gateway. Packet 81 has four-bit room
    // coordinates. Packet 86 writes a room-wide song instead of a placement.
    if (!At<bool (*)()>(multiPlayer)())
        return false;
    if (reinterpret_cast<u32>(__builtin_return_address(0)) == sites[roomStateSend] + 4)
        return !gyroidTarget.actor;
    return !outdoorMusic || !MenuSpeaker();
}
bool GyroidStage(u32 kind, u32 stage) {
    return (gyroidTarget.actor && stage == managedStage && kind == 8) || isStageKind(kind, stage);
}
u8* GyroidAt(void* manager, int x, int z, u32 layer) {
    if (gyroidTarget.actor && gyroidTarget.x == x && gyroidTarget.z == z &&
        gyroidTarget.layer == layer)
        return gyroidTarget.actor;
    return tileLookup(manager, x, z, layer);
}

bool RunActorCommand(u8* actor, u32 state, u32 field, u32 r3, u32 a, u32 b, u32 c, u32 d, u32 e) {

    const auto previous = gyroidTarget;
    if (ActiveDisplay(actor)) {
        const auto& placement = Owner(actor)->placed;
        gyroidTarget = {actor, placement.x, placement.z, placement.layer};
    }
    const bool result = OF_ORIGINAL(actorCommand, bool, actor, state, field, r3, a, b, c, d, e);
    gyroidTarget = previous;
    return result;
}

u8 PlayInstrument(u8* obj) {
    if (OutdoorStereoStage(managedStage)) {
        for (const auto& display : displays) {
            if (!display.actor || *reinterpret_cast<u8**>(display.actor + 0x300) != obj ||
                !ActiveDisplay(display.actor))
                continue;
            if (*reinterpret_cast<void**>(obj + 8 + 0x7c))
                At<void (*)(u8*)>(prepareInstrument)(obj);
            break;
        }
    }
    return At<u8 (*)(u8*)>(instrumentNoteBody)(obj + 8);
}

bool (*freeRoamInputCheck)(){};
bool FreeRoamInput() {
    return freeRoamInputCheck();
}

// BsFtrMgr clears both item slots and copies the floor actor's live item
// before submitting order 2. The talk callbacks read that pair at 0x6935AC.
OF_COMPACT void OrderSpeaker(Displayed& display) {
    // Only a visitor receives the native listener dialogue. Never
    // reinterpret a failed owner-menu load as a playback command.
    if (!guestScene && !GrabActionsLinked())
        return;
    for (auto& other : displays)
        other.talkRequested = &other == &display;
    auto* floor = *reinterpret_cast<Item* const*>(sites[talkItemLiteral]);
    const auto* item = At<const Item* (*)(u8*)>(actorTalkItem)(display.actor);
    At<void (*)()>(clearTalkItems)();
    At<Item* (*)(Item*, const Item*)>(copyTalkItem)(floor, item);
    display.switchConsumed = At<bool (*)(u8*)>(orderActorTalk)(display.actor);
    if (display.switchConsumed && !Offline()) {
        // The queued order tests actor +0x64 bit 2 before starting, dispatching
        // and ending a shared conversation (packet 57). Outdoor speaker IDs
        // are local to each console. Use the native single-listener path.
        display.actor[0x64] &= ~4u;
    }
    if (!display.switchConsumed) {
        display.talkRequested = false;
        At<void (*)()>(clearTalkItems)();
        OSD::Notify("Stereo talk refused");
    }
}

// The reach may end one update before the free-roam locks clear.
OF_COMPACT bool InteractionFree(const u8* player) {
    return player && (player[0x171] & 0x20) && (player[0x1a9] == 6 || !player[0x1a9]) &&
           !(player[0x8c7] & 1) && !(player[0x8c5] & 0x20) &&
           !*reinterpret_cast<const u16*>(player + 0x5ae) && !held && !picking && !actionProbe &&
           PocketsClosed() && !At<bool (*)(u32, bool)>(checkOrder)(14, false) &&
           !At<u8* (*)()>(talkActor)();
}
OF_COMPACT void FinishInteraction(int px, int pz) {
    auto* d = pendingTap;
    if (!d)
        return;
    pendingTap = nullptr;
    auto* actor = d->actor;
    const auto* player = localPlayer(4, true);
    if (!player || d->removed || d->retiring || d->switchConsumed || picking || held ||
        !PocketsClosed() || At<u8* (*)()>(talkActor)() || At<bool (*)(u32)>(trigButton)(16))
        return;
    const unsigned face = ((*reinterpret_cast<const u16*>(player + 0x2e) + 0x2000) >> 14) & 3;
    const int x = px + (face == 1) - (face == 3), z = pz + (face == 0) - (face == 2);
    // A silent model has no contact callback. Keep the request bound to
    // the original placement, even while its native bank is changing hands.
    if (d->wakeTap) {
        if (AtUnit(x, z, nullptr, 0) != d || !InteractionFree(player))
            return;
        if (!Live(*d) || actor[0x5f8] != 2 || (d->power == 1 && d->restorePower)) {
            if (++tapFrames < retention)
                pendingTap = d;
            return;
        }
        // Saved On (or a first display) already starts through UpdatePower.
        // Only an explicitly stopped gyroid needs a switch command here.
        if (d->power == 1 && !actor[0x7a4] && At<bool (*)(u8*)>(gyroidKind)(actor) &&
            freeRoamInputCheck())
            DispatchGyroid(*d, 0);
        return;
    }
    if (!actor || !ActiveDisplay(actor) || DisplayAt(x, z, 0) != actor)
        return;
    if (!InteractionFree(player) || !freeRoamInputCheck()) {
        if (++tapFrames < 12)
            pendingTap = d;
        return;
    }
    // Short taps can miss the native release callback. Reacquire the
    // upper actor on the facing cell only after the grip locks clear.
    if (auto* top = DisplayAt(x, z, 1);
        top && !top[0x7a4] && (top[0x7a5] || GripInteraction(top))) {
        if (Support(x, z) != d)
            return;
        actor = top;
        d = Owner(top);
        if (!d || d->switchConsumed)
            return;
    }
    if (IsSpeaker(actor))
        OrderSpeaker(*d);
    else if (IsOrgel(actor) && EnsureOutdoorMusic()) {
        // 1 -> 2 opens, then the native animation advances to 3 and
        // plays the box's own song at +0x838. State 4 closes it.
        const u8 state = actor[0x834];
        if (state == 1 || state == 3)
            DeliverState(actor, state + 1, 0, 0);
    } else if (!actor[0x7a4] && !IsOrgel(actor)) {
        if (At<bool (*)(u8*)>(gyroidKind)(actor))
            DispatchGyroid(*d, 0);
        else if (actor[0x7a5]) {
            // Some very short grips never receive a contact callback. Reuse
            // the native forward switch checks, including facing and layer.
            ofBoot[9] = 0x604;
            finishingSwitch = actor;
            At<void (*)(const u8*)>(forwardSwitch)(player);
            // A visit hold has no indoor contact-release callback. The
            // forward probe can miss the selected cell on either layer.
            // Keep AcFtr's front-only rule (param +4, bit 3). +784 is
            // a lamp material, not a requirement for switching a TV.
            if (!d->switchConsumed) {
                const auto* param = *reinterpret_cast<const u8* const*>(actor + 0x5f4);
                if (*reinterpret_cast<void**>(actor + 0x784) ||
                    (!Offline() && param && !(param[4] & 4) &&
                     (!(param[4] & 8) ||
                      *reinterpret_cast<const u16*>(actor + 0x2e) == u16((face + 2) << 14))))
                    ToggleFromInput(actor);
            }
            finishingSwitch = nullptr;
        }
    }
}
} // namespace furniture
