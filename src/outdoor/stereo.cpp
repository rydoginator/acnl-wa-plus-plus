#include "outdoor/internal.hpp"

namespace furniture {
// Keep the same allowance for shops as Street grows past ten banks.
// Only charge extra banks that the stage actually allocated.
u32 StreetAudioReserve() {
    const u32 extra = managerBanks > 10 ? of_std::min(managerBanks - 10, 6u) : 0;
    return 0x180000u - extra * 0x19000u;
}
bool BeginMusic() {
    if (isMusicStage())
        return true;
    if (!managedScene || CurrentStage() != managedStage || !IsTown() || !RenderSession())
        return false;
    if (outdoorMusic)
        return true;
    auto* heap = *reinterpret_cast<void**>(musicHeapSlot);
    if (!heap || *reinterpret_cast<void**>(musicInstanceSlot))
        return false;
    // Keep space for the other scene allocations on smaller outdoor stages.
    if (managedStage && At<u32 (*)(void*, int)>(maxHeapAllocation)(heap, 32) <
                            (managedStage == Street ? StreetAudioReserve() : 0x30000u) + 0x4000u)
        return false;
    // SCreateRoomMusic sets its created flag even if allocation fails. Reserve
    // the singleton through its own factory before entering that native path.
    ResetOutdoorStereo();
    outdoorMusic = At<void* (*)(void*)>(createMusicInstance)(heap) != nullptr;
    return outdoorMusic;
}
// The normal music initialization can run before the outdoor scene command.
OF_COMPACT bool EnsureOutdoorMusic() {
    if (outdoorMusic)
        return true;
    if (!BeginMusic() || !outdoorMusic)
        return false;
    At<void (*)()>(createRoomMusic)();
    At<void (*)()>(initializeRoomMusic)();
    return true;
}
OF_COMPACT bool OutdoorStereoStage(u32 stage) {
    return outdoorMusic && managedScene && stage == managedStage && CurrentStage() == stage &&
           RenderSession();
}
bool MusicAvailable() {
    return isMusicStage() || OutdoorStereoStage(managedStage);
}
bool EndMusic() {
    const bool release = outdoorMusic;
    outdoorMusic = false;
    return release || isMusicStage();
}

// Native stereo commands share one music record per room. The two eight-byte
// lists following the track indexes are read by the native selection menu.
StereoState* commandStereo{};
float stereoMix{};
static bool streamStarted{};
static u8 streamSong{};
static u64 streamStart{};
void ResetOutdoorStereo() {
    fallbackStereo = {};
    stereoMix = 0.f;
    streamStarted = false;
    streamSong = 0;
    streamStart = 0;
}
OF_COMPACT Displayed* MenuSpeaker() {
    for (auto& display : displays)
        if (display.stereoMenuTarget && display.actor && !display.removed && !display.retiring)
            return &display;
    return nullptr;
}
OF_COMPACT StereoState* SpeakerState(Displayed& display) {
    if (!display.stereo) {
        if (!display.stereo.create())
            return nullptr;
        if (display.song) {
            display.stereo->track.song = display.song - 1;  // Zero means no song.
            At<void (*)(Item*, u32, u32)>(makeSongItem)(&display.stereo->items.current, 47,
                                                        display.song - 1);
        }
    }
    return &*display.stereo;
}
OF_COMPACT bool EnsureSpeakerState(Displayed& display) {
    return SpeakerState(display) != nullptr;
}
OF_COMPACT StereoState& CurrentStereo() {
    if (commandStereo)
        return *commandStereo;
    auto* target = MenuSpeaker();
    if (target)
        if (auto* state = SpeakerState(*target))
            return *state;
    return fallbackStereo;
}
void* (*nativeStereoItems)(u32){};
void* (*nativeStereoResident)(u32){};
bool (*nativeStereoHouse)(u32, u32){};
void* StereoItems(u32 stage) {
    return OutdoorStereoStage(stage) ? &CurrentStereo().items : nativeStereoItems(stage);
}
extern "C" void* OutdoorStereoActorItems(u32 stage, u8* actor) {
    if (OutdoorStereoStage(stage)) {
        if (auto* display = Owner(actor))
            if (auto* state = SpeakerState(*display))
                return &state->items;
    }
    return nativeStereoItems(stage);
}
void* StereoResident(u32 stage) {
    return OutdoorStereoStage(stage) ? At<void* (*)()>(savePlayer)() : nativeStereoResident(stage);
}
bool StereoHouse(u32 kind, u32 stage) {
    return (kind == 128 && OutdoorStereoStage(stage)) || nativeStereoHouse(kind, stage);
}
SongRecord* SelectedSong(u32 stage) {
    if (OutdoorStereoStage(stage))
        return &CurrentStereo().track;
    return OF_ORIGINAL(stereoRecord, SongRecord*, stage);
}

int (*nativeStereoPower)(u8*){};
int SelectableStereoPower(u8* actor) {
    // The menu scans every actor, skipping nonzero results for Play.
    if (OutdoorStereoStage(managedStage)) {
        if (auto* target = MenuSpeaker())
            return actor == target->actor ? 0 : 1;
    }
    return nativeStereoPower(actor);
}
int StoppableStereoPower(u8* actor) {
    // Stop uses the same native getter with the opposite branch.
    if (OutdoorStereoStage(managedStage)) {
        if (auto* target = MenuSpeaker())
            return actor == target->actor ? 1 : 0;
    }
    return nativeStereoPower(actor);
}
OF_COMPACT bool ApplyTrack(u8* actor, u32 state, u32 lo, u32 hi, const Item* song,
                           const Item* next) {
    // Use the same offline record writer and state table as the house command.
    using WriteSong = bool (*)(u32, u32, u32, u32, const Item*, const Item*);
    auto* owner = Owner(actor);
    if (!owner)
        return false;
    auto* dataPtr = SpeakerState(*owner);
    if (!dataPtr)
        return false;
    auto& data = *dataPtr;
    struct RestoreContext {
        StereoState* previous;
        ~RestoreContext() {
            commandStereo = previous;
        }
    } context{commandStereo};
    commandStereo = &data;
    auto& track = data.track;
    auto& items = data.items;
    const auto previous = track;
    const Item current = items.current, queued = items.next;
    // 0x174CAC passes r0 to both the song record and item lookups.
    if (!At<WriteSong>(storeStereoSelection)(managedStage, 0, lo, hi, song, next)) {
        track = previous;
        items.current = current;
        items.next = queued;
        return false;
    }
    using StopVoice = void (*)(u8*, u32, u32, u32);
    if ((state == 3 || state == 1) && actor[0x8dc] && actor[0x8dd] != track.song)
        At<StopVoice>(stopStereoVoice)(actor, actor[0x8dd], 0, 0);
    auto table = *reinterpret_cast<const u32* const*>(actor);
    const bool accepted =
        reinterpret_cast<bool (*)(u8*, u32, u32, u32)>(table[0x98 / 4])(actor, state, 0, 0);
    if (accepted && state == 0 && actor[0x8dc])
        At<StopVoice>(stopStereoVoice)(actor, actor[0x8dd], 1, 1);
    if (!accepted) {
        track = previous;
        items.current = current;
        items.next = queued;
    }
    return accepted;
}
u64 (*stereoTicks)(void*){};
void* stereoClock{};
bool PlayOutdoorSelection(u8* actor, u32 state, u32 lo, u32 hi, const Item* song, const Item* next,
                          u32 flags) {
    return PlayOutdoorSelectionImpl(actor, state, lo, hi, song, next, flags);
}
OF_COMPACT bool PlayOutdoorSelectionImpl(u8* actor, u32 state, u32 lo, u32 hi, const Item* song,
                                         const Item* next, u32 flags) {
    if (!ActiveDisplay(actor) ||
        (*reinterpret_cast<const u32* const*>(actor))[0x50 / 4] != sites[audioMessage])
        return OF_ORIGINAL(stereoCommand, bool, actor, state, lo, hi, song, next, flags);
    if (!outdoorMusic || guestScene || (!Offline() && !VisitingHost()))
        return false;
    if (!song || !next || (state != 0 && state != 1 && state != 3 && state != 10))
        return false;
    auto* display = Owner(actor);
    if (!ApplyTrack(display->actor, state, lo, hi, song, next))
        return false;
    const auto& track = SpeakerState(*display)->track;
    if (track.song < 91)
        display->song = track.song + 1;
    if (state != 10)
        display->power = state == 0 ? 1 : 2;
    if ((state == 1 || state == 3) && display->power == 2 && display->song) {
        display->songStart = (u64(hi) << 32) | lo;
        if (!display->songStart)
            display->songStart = stereoTicks(stereoClock);
        for (auto& peer : displays) {
            if (!display->stereoMenuTarget || &peer == display || peer.removed || !peer.song ||
                peer.power != 2)
                continue;
            const int dx = int(peer.placed.x) - display->placed.x,
                      dz = int(peer.placed.z) - display->placed.z;
            if (dx * dx + dz * dz > 36)
                continue;
            auto* peerState = SpeakerState(peer);
            if (!peerState)
                continue;
            peer.song = display->song;
            peer.songStart = display->songStart;
            *peerState = *SpeakerState(*display);
            peer.restorePower = true;
            RecordPlacement(peer);
        }
    }
    RecordPlacement(*display);
    if (VisitingHost())
        PublishPower(RowFor(*display));
    return true;
}
EjectCleanup nativeEjectCleanup{};
void EjectSong(u32 resident, u32 stage, const Item* item) {
    return EjectSongImpl(resident, stage, item);
}
OF_COMPACT void EjectSongImpl(u32 resident, u32 stage, const Item* item) {
    nativeEjectCleanup(resident, stage, item);
    if (guestScene || !OutdoorStereoStage(stage) || !item ||
        At<u32 (*)(const Item*)>(songKind)(item) != 47)
        return;
    const u32 removed = At<u32 (*)(const Item*)>(songIndex)(item);
    if (removed >= 91)
        return;
    const Item empty(0x7ffe);
    const u64 now = stereoTicks(stereoClock);
    for (auto& display : displays) {
        if (display.removed || (!display.song && !display.stereo))
            continue;
        auto* dataPtr = SpeakerState(display);
        if (!dataPtr)
            continue;
        auto& data = *dataPtr;
        auto& track = data.track;
        auto& items = data.items;
        auto* actor = display.actor;
        if (actor && !display.retiring && ActiveDisplay(actor) &&
            (*reinterpret_cast<const u32* const*>(actor))[0x50 / 4] == sites[audioMessage] &&
            (actor[0x7a3] == 1 || actor[0x8dc])) {
            if (actor[0x8dd] == removed) {
                // Some playback states have consumed the actor queue entry
                // while the native menu still has the next disc selected.
                const u8 next =
                    actor[0x8de] < 91 ? actor[0x8de] : (track.song == removed ? track.next : 0xff);
                const bool advance = next < 91 && next != removed;
                Item replacement = empty;
                if (advance)
                    At<void (*)(Item*, u32, u32)>(makeSongItem)(&replacement, 47, next);
                if (!ApplyTrack(actor, advance ? 3 : 0, now, now >> 32, &replacement, &empty))
                    continue;
                display.song = advance ? next + 1 : 0;
                display.power = advance ? 2 : 1;
                display.songStart = now;
                RecordPlacement(display);
                continue;
            }
            if (actor[0x8de] == removed)
                actor[0x8de] = 0xff;
        }
        // A streamed-out or switched-off stereo can still remember this disc.
        if (display.song == removed + 1) {
            display.song = 0;
            display.power = 1;
            RecordPlacement(display);
        }
        if (track.next == removed) {
            track.next = 0xff;
            items.next = empty;
        }
        if (track.song == removed) {
            track.song = 0xff;
            items.current = empty;
        }
        for (auto& index : track.lists)
            if (index == removed)
                index = 0xff;
    }
}
bool (*ownRoom)(u32){};
extern "C" bool OutdoorStereoRoom(u32 stage, u8* actor) {
    return ownRoom(stage) || (stage == managedStage && outdoorMusic && ActiveDisplay(actor));
}

void SetSpeakerGain(void* obj, float gain) {
    const auto table = *reinterpret_cast<const u32* const*>(obj);
    reinterpret_cast<void (*)(void*, float)>(table[0x24 / 4])(obj, gain);
}
AudioUpdate updateStereo{};
const Center* (*nativeSpeakerPosition)(u8*){};
const Center* SpeakerPosition(u8* actor) {
    return outdoorMusic && Owner(actor) ? reinterpret_cast<const Center*>(actor + 0x14)
                                        : nativeSpeakerPosition(actor);
}
void SpatialStereo(void* obj, const Center* world, float frame) {
    if (!OutdoorStereoStage(managedStage)) {
        stereoMix = 0.f;
        updateStereo(obj, world, frame);
        return;
    }
    const auto* listener = At<const Center* (*)(u32, bool)>(listenerPosition)(4, true);
    float bestDistance = 192.f * 192.f;
    Displayed* best = nullptr;
    Center position{};
    // Range controls gain, not ownership. A placed stereo can outlive its
    // model bank and the listener can briefly disappear during transitions.
    bool stillPlaying = false;
    for (auto& display : displays) {
        if (display.removed || display.power != 2 || !display.song)
            continue;
        const bool same = display.song == streamSong && display.songStart == streamStart;
        stillPlaying |= same;
        if (!listener)
            continue;
        Center source{};
        if (display.actor && display.anchored && !display.retiring)
            of_std::memcpy(&source, display.actor + 0x14, sizeof(source));
        else
            ModelCenter(source, display.placed);
        const float dx = source.x - listener->x, dz = source.z - listener->z,
                    dist = dx * dx + dz * dz;
        if (dist >= 192.f * 192.f)
            continue;
        const bool keep = best && best->song == streamSong && best->songStart == streamStart;
        if (best && (same == keep ? dist >= bestDistance : keep))
            continue;
        best = &display;
        position = source;
        bestDistance = dist;
    }
    // Keep the native sequence cursor advancing at zero volume. Only a
    // different in-range session or loss of the last owner replaces it.
    const u8 song = best ? best->song : (stillPlaying ? streamSong : 0);
    if (best && !best->songStart) {
        best->songStart = stereoTicks(stereoClock);
        for (auto& peer : displays) {
            const int dx = int(peer.placed.x) - best->placed.x,
                      dz = int(peer.placed.z) - best->placed.z;
            if (!peer.removed && peer.power == 2 && peer.song == song && !peer.songStart &&
                dx * dx + dz * dz <= 36)
                peer.songStart = best->songStart;
        }
    }
    if (song != streamSong || (best && best->songStart != streamStart)) {
        streamStarted = false;
        if (streamSong)
            At<void (*)(void*, int)>(speakerStop)(obj, 0);
        if (song)
            At<void (*)(void*, u32)>(speakerLoad)(obj, song - 1);
        streamSong = song;
        streamStart = best ? best->songStart : 0;
    }
    const float t = of_std::min(1.f, (36864.f - bestDistance) / 32768.f);
    // Do not duck the field until the native stream reaches its play callback.
    const float target = streamStarted ? t * t * (3.f - 2.f * t) : 0.f;
    stereoMix = of_std::max(stereoMix - 0.08f, of_std::min(stereoMix + 0.08f, target));
    SetSpeakerGain(obj, stereoMix);
    updateStereo(obj, best ? &position : world, frame);
}
void PlaySpatialMusic(void* obj, u32 fromStart, u32 elapsed) {
    if (OutdoorStereoStage(managedStage)) {
        if (!streamSong)
            return;
        streamStarted = true;
        fromStart = 1;
        elapsed = static_cast<u32>(stereoTicks(stereoClock) - streamStart);
    }
    At<void (*)(void*, u32, u32)>(speakerPlay)(obj, fromStart, elapsed);
}
} // namespace furniture
