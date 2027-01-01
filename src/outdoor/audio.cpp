#include "outdoor/internal.hpp"

namespace furniture {
ReadAudioFile readAudioFile{};
ReadWaveInfo readWaveInfo{};
SoundRequest requests[movementSoundCount + 1];
static unsigned soundRequestCount{};
u32 audioManagerSlot{};
static of_std::atomic<void*> movementReader{nullptr};
of_std::atomic<void*> individualWaveReader{nullptr};
alignas(8) u8 movementSoundHeap[0x20];
static void* soundBacking{};
static void* soundParent{};
bool audioAttempted{};

of_std::atomic<void*> furnitureReader{nullptr};
of_std::atomic<u32> splitWaveMask{0};
const EmbeddedSound* Embedded(u32 id) {
    auto found =
        of_std::lower_bound(of_std::begin(embeddedSounds), of_std::end(embeddedSounds), id,
                            [](const EmbeddedSound& file, u32 key) { return file.id < key; });
    return found != of_std::end(embeddedSounds) && found->id == id ? found : nullptr;
}
// Set at packaging time if the optional chair archive is present.
extern "C" {
__attribute__((used)) volatile u32 ofChairAsset = 0x4f464300;
}
bool ReadMovementFile(void* reader, u32 id, AudioFile* out, int index) {
    const bool result = readAudioFile(reader, id, out, index);
    // GardenSound file 0x9d1 is the two-wave chair archive. The stream
    // dispatcher at 0x141180 resolves relative names beside GardenSound.
    if (result && id == 0x9d1 && reader && reader == furnitureReader.load() && index == 0 &&
        !out->external && out->size == 0x1810 && ofChairAsset == 0x4f464301) {
        *out = {0x38a0, ~0u, "FroggyChair.bcwar"};
        return true;
    }
    if (!result || (reader != movementReader.load() && reader != furnitureReader.load()) ||
        out->external || out->offset != ~0u || out->size != ~0u)
        return result;
    const auto* file = Embedded(id);
    AudioFile group{};
    if (file && readAudioFile(reader, file->group, &group, 0) && !group.external &&
        group.offset != ~0u && group.size == file->groupSize) {
        out->offset = group.offset + file->offset;
        out->size = file->size;
    }
    return result;
}

bool ReadMovementWaves(void* reader, u32 id, WaveInfo* info) {
    const bool result = readWaveInfo(reader, id, info);
    if (!result)
        return false;
    const auto* file = Embedded(info->file);
    if (!file || !file->waves)
        return result;
    const bool movement = reader == individualWaveReader.load() && info->file == 0x8c5;
    // Decide once for this scene: the loader itself may install a wave table
    // after the first request, and subsequent readers must see the same mode.
    const u32 bit = info->file == 0x8c5 ? 1 : info->file == 0x8c6 ? 2 : 0;
    if (movement || (reader == furnitureReader.load() && (splitWaveMask.load() & bit))) {
        info->individual = true;
        info->count = file->waves;
    }
    return result;
}

void ReleaseMovementAudio() {
    // Cancel() takes the loader thread lock and waits for any active read.
    while (soundRequestCount)
        At<void (*)(void*)>(soundRequestDtor)(&requests[--soundRequestCount]);
    if (soundBacking) {
        At<void (*)(void*)>(soundHeapDtor)(movementSoundHeap);
        individualWaveReader.store(nullptr);
        movementReader.store(nullptr);
        At<void (*)(void*, void*)>(expFree)(soundParent, soundBacking);
        soundBacking = nullptr;
        soundParent = nullptr;
    }
}

void ReleaseTownResources(u8* table) {
    ReleaseMovementAudio();
    audioAttempted = false;
    animationReady.store(false);
    releaseSceneAnims(table);
}

// FtrTvMgr owns its receptor, program textures and alternating program sounds.
// A town can lack the two stage sound heaps. Publish matching native heaps as
// a pair only after both allocations succeed. The structure heap is a device
// heap that stays alive for the stage.
u32 soundDataSlot{};

OF_COMPACT void LoadMovementAudio() {
    if (audioAttempted || !Offline())
        return;
    auto* manager = *reinterpret_cast<u8**>(audioManagerSlot);
    if (!manager || At<bool (*)()>(stageAudioBusy)())
        return;
    auto* player = *reinterpret_cast<u8**>(manager + 0x10);
    auto* data = player ? *reinterpret_cast<u8**>(player + 0x144) : nullptr;
    if (!data)
        return;
    // SoundArchiveLoader's archive field follows its secondary vptr.
    auto* archive = *reinterpret_cast<u8**>(data + 0x10);
    if (!archive)
        return;
    auto* reader = *reinterpret_cast<void**>(archive + 4);
    if (!reader)
        return;
    audioAttempted = true;
    // Preserve any wave archive that another native group already owns.
    const auto address = At<const void* (*)(void*, u32)>(soundFileAddress);
    const bool needsWaves = !address(data, 0x8c5);
    // Main Street has the bank but lacks the planting sequence. Leave playback
    // to the native foreground action, including its local-player check.
    const bool needsPlant = managedStage == Street && !address(data, 0x25c);
    const u32 plantBytes = needsPlant ? 0x1800u : 0u; // 0x1780-byte CSEQ plus heap overhead
    auto* parent = *reinterpret_cast<void**>(netHeapSlot + 4); // device NetGameHeap
    if (!parent)
        return;
    // Keep the original movement and storage requests under memory pressure.
    // The optional sequence is queued last and can use any spare sound heap.
    const auto allocate = At<void* (*)(void*, u32, int)>(expAllocate);
    u32 budget;
    auto reserveAudio = [&](u32 bytes) {
        budget = bytes + plantBytes;
        soundBacking = allocate(parent, budget, 32);
        if (!soundBacking && plantBytes) {
            budget = bytes;
            soundBacking = allocate(parent, budget, 32);
        }
    };
    unsigned count = movementSoundCount;
    reserveAudio(0x22000);
    if (!soundBacking) {
        count = 2;
        reserveAudio(0x1e000);
        if (!soundBacking)
            return;
    }
    soundParent = parent;
    At<void (*)(void*)>(soundHeapCtor)(movementSoundHeap);
    if (At<bool (*)(void*, void*, u32)>(soundHeapCreate)(movementSoundHeap, soundBacking, budget)) {
        movementReader.store(reader);
        if (needsWaves)
            individualWaveReader.store(reader);
        auto queue = At<void (*)(void*, void*, u32)>(soundRequest);
        for (unsigned i = 0; i < count + unsigned(needsPlant); ++i) {
            At<void (*)(void*)>(soundRequestCtor)(&requests[i]);
            ++soundRequestCount;
            queue(&requests[i], movementSoundHeap, i == count ? plantSound : soundIds[i]);
        }
        return;
    }
    ReleaseMovementAudio();
}

OF_COMPACT void PlayWithoutEmitter(const u8* actor, u32 cue) {
    if (!managedScene || !IsTown() || cue == ~0u || !Owner(actor) ||
        *reinterpret_cast<const u32*>(actor + 0x300) ||
        !*reinterpret_cast<const u32*>(soundMgrSlot))
        return;
    At<void (*)(u32, const void*, const void*, bool)>(sharedSound)(cue, actor + 0x14, actor, false);
}

bool AppearanceCue(const u8* actor) {
    const bool ready = appearReady(actor);
    if (ready)
        PlayWithoutEmitter(actor, 0x01000950);
    return ready;
}

u32 SurfaceSlideCue(const u8* soundPosition) {
    const u32 cue = slideSound(soundPosition);
    PlayWithoutEmitter(soundPosition - 0x2e0, cue);
    return cue;
}
SetActorState setActorState{};
extern "C" bool OutdoorTurnSound(u8* actor, u32 state, u32 silent) {
    auto* display = Owner(actor);
    Displayed::Move move{};
    if (display) {
        if (held != display || display->removed || display->retiring || !FurnitureEditAllowed() ||
            CurrentStage() != managedStage)
            return false;
        if (state == 3) {
            const auto yaw = *reinterpret_cast<const u16*>(actor + 0x608);
            const u16 delta = yaw - *reinterpret_cast<const u16*>(actor + 0x2e);
            if ((delta == 0x4000 || delta == 0xc000) && !(yaw & 0x3fff)) {
                move.turn = 1;
                move.rotation = yaw >> 14;
            }
        } else {
            const auto& pos = *reinterpret_cast<const Center*>(actor + 0x14);
            const auto& dest = *reinterpret_cast<const Center*>(actor + 0x5fc);
            const int dx = of_std::lround((dest.x - pos.x) / 32.f);
            const int dz = of_std::lround((dest.z - pos.z) / 32.f);
            if (of_std::abs(dx) + of_std::abs(dz) != 1 || unsigned(display->placed.x + dx) > 255 ||
                unsigned(display->placed.z + dz) > 255)
                return false;
            move = {dest.x, dest.z, s8(dx), s8(dz), 0, 0};
        }
    }
    const bool result = setActorState(actor, state);
    if (result && display) {
        display->move = move;
        if (visitGrip)
            ofBoot[9] = 0x640 + state;
    }
    if (result && state == 3 && !silent)
        PlayWithoutEmitter(actor, 0x010007da);
    return result;
}
extern "C" u32 OutdoorSpeakerRequest(u8* actor, bool start) {
    if (managedScene && Owner(actor))
        return 0;
    return OriginalCall(start ? speakerRequest : speakerRelease);
}
// 0x27A2BC advances the native faders every frame. Scale only player 0
// after its own gain and envelope are combined, never the saved envelope.
void FieldGain(void* player, float volume) {
    if (stereoMix > 0.f && outdoorMusic && managedScene) {
        auto* mgr = **reinterpret_cast<u8***>(sites[mixLiteral]);
        if (mgr && player == *reinterpret_cast<void**>(mgr + 308 + 500 + 20))
            volume *= 1.f - stereoMix;
    }
    reinterpret_cast<void (*)(void*, float)>(OriginalCall(fieldGain))(player, volume);
}
extern "C" u32 OutdoorShopWriter(u8* actor) {
    // 0x4E5FAC also writes AutoCamp FG, but its matching clear at
    // 0x4E75FC only clears indoor stages. Keep the separate grid registration
    // at 0x5765B4. Player furniture belongs to the area sidecar.
    if (managedScene && Campground(managedStage) && CurrentStage() == managedStage &&
        SetupOwner(actor))
        return 0;
    return OriginalCall(shopForeground);
}
extern "C" bool OutdoorRemovalShop(u32 kind, u32 stage, u8* actor) {
    // A credited player pickup uses the ordinary disappearance effect.
    // Native campground merchandise still goes through the shop writer.
    if (Campground(stage) && stage == managedStage)
        if (auto* display = Owner(actor); display && display->removed)
            return false;
    return isStageKind(kind, stage);
}

// Only the item lookup inside the native pickup cue selector needs the
// sidecar. Never substitute an upper item for a normal ground pickup.
const Placement* soundingPickup{};
} // namespace furniture
