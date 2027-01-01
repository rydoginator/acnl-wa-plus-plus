#include "outdoor/internal.hpp"

namespace furniture {
Hook menuReturnHook, placeSearchHook, placeFactoryHook, debitHook, playerActionHook, pushGateHook;
Hook furnitureMessageHook, displayStateHook;
Hook destroyHook, actionProbeHook, deviceAddressHook, uiHeapHook, actionCommitHook, gripPermissionHook;
Hook appearSoundHook, slideSoundHook, pullSoundHook, turnSoundHook, turnGateHook, pickupCreditHook;
Hook motionGateHook, grabStageHook, contactStageHook;
Hook modelMatrixHook, drawScaleHook;
Hook pocketRowsHook, pocketActionHook;
Hook sceneAnimHook, sceneReleaseHook, audioFileHook, audioStreamHook, waveInfoHook;
Hook commitHook, inputHook, itemTableHook;
static Hook gardenReloadHook;
Hook stageFileHook, moduleHook, buildHook, scanHook, calcHook, loadHook, unloadHook, capacityHook;
RunCommands runCommands{};
GetField getField{};
StageCapacity stageCapacity{};
// If two functions look right, we don't know which one to hook.
OF_COMPACT u32 Unique(const Signature& pattern, u32 start, u32 end) {
    u32 match = 0;
    while (end - start >= pattern.length) {
        const u32 address = Utils::Search(start, end - start, pattern.bytes, pattern.length);
        if (!address)
            break;
        const u32 entry = address + pattern.displacement;
        if (!(entry & (pattern.thumb ? 1u : 3u))) {
            if (match)
                return 0;
            match = entry | static_cast<u32>(pattern.thumb);
        }
        start = address + 1;
    }
    return match;
}

// Vapecord's ARM BL hook convention. Bind the original before enabling hooks.
OF_COMPACT u32 OriginalCall(Site site) {
    if (const u32 original = of_trampoline::Original(sites[site]))
        return original;
    u32 instruction;
    if (!Process::Read32(sites[site], instruction) || instruction >> 24 != 0xeb)
        return 0;
    u32 offset = (instruction & 0xffffffu) << 2;
    if (offset & 0x2000000u)
        offset |= 0xfc000000u;
    const u32 target = sites[site] + 8 + offset;
    return target >= 0x100000 && target < (0x100000 + OF_textSize) ? target : 0;
}
// The two animation-frame dispatchers look up a floor actor, configure its
// sound object and invoke its sit/stand callback. Field displays live outside
// that tile map and can lack the indoor emitter. Send one positional one-shot
// for the matching chair and finish this sound-only dispatch at its null exit.
template <u32 cue> u8* ChairSoundAt(void* manager, const Center* position, u32 layer) {
    if (managedScene && IsTown() && position && layer == 0 && RenderSession() &&
        !At<Gate>(saving)()) {
        int x, z;
        At<void (*)(int*, int*, const Center*)>(worldToUnit)(&x, &z, position);
        auto* actor = DisplayAt(x, z, layer);
        auto* chair = Owner(actor);
        if (chair && chair->placed.item.ID == froggyChair) {
            auto* data = *reinterpret_cast<void**>(soundDataSlot);
            const bool loaded = data && At<bool (*)(void*, u32, u32)>(soundLoaded)(data, cue, ~0u);
            if (!loaded) {
                chair->soundQueued = false;
                chair->chairSitQueued = false;
            }
            if (*reinterpret_cast<void**>(soundMgrSlot)) {
                At<void (*)(u32, const void*, const void*, bool)>(sharedSound)(cue, actor + 0x14,
                                                                               actor, false);
            }
            return nullptr;
        }
    }
    return worldLookup(manager, position, layer);
}

OF_EXPORT InteractionCall interactions[] = {{previewBind, (u32)BindPreview, {}},
                                  {previewDraw, (u32)DrawPreview, {}},
                                  {previewEnd, (u32)EndPreview, {}},
                                  {playerStep, (u32)PlayerStep, {}},
                                  {roomStateSend, (u32)SendRoomState, {}},
                                  {tvResource, (u32)OutdoorTvResource, {}},
                                  {tableRegister, (u32)TableRegister, {}},
                                  {tableParent, (u32)TableParent, {}},
                                  {lampColor, (u32)LampColor, {}},
                                  {npcRoute, (u32)NpcRoute, {}},
                                  {fieldMatrix, (u32)FlowerMatrix, {}},
                                  {queuedLoose, (u32)QueuedLoose, {}},
                                  {pickupSoundCell, (u32)PickupSoundCell, {}},
                                  {campShift, (u32)CampShift, {}},
                                  {handItemEmpty, (u32)HandItemEmpty, {}},
                                  {dropSurfaceStage, (u32)DropSurfaceStage, {}},
                                  {dropSurfaceUnit, (u32)DropSurfaceUnit, {}},
                                  {surfaceStage, (u32)SurfaceStage, {}},
                                  {surfaceManager, (u32)SurfaceManager, {}},
                                  {surfaceCheck, (u32)SurfaceCheck, {}},
                                  {searchSurface, (u32)SearchSurface, {}},
                                  {actorSurface, (u32)SurfaceHeight, {}},
                                  {looseSurface, (u32)SurfaceHeight, {}},
                                  {playerStickCall, (u32)FlowerStick, {}},
                                  {bankVramFirst, (u32)AllocateVramBank, {}},
                                  {bankVramSecond, (u32)AllocateVramBank, {}},
                                  {npcStepCall, (u32)StepVillager, {}},
                                  {chairSitLookup, (u32)ChairSoundAt<chairSitSound>, {}},
                                  {chairStandLookup, (u32)ChairSoundAt<chairStandSound>, {}},
                                  {tvHeapsGate, (u32)EnsureTvAudio, {}},
                                  {bankHeapCall, (u32)AllocateModelBank, {}},
                                  {tvCommon, (u32)AllocateTvResource, {}},
                                  {tvNext, (u32)AllocateTvResource, {}},
                                  {tvFirstAudio, (u32)AllocateTvResource, {}},
                                  {tvSecondAudio, (u32)AllocateTvResource, {}},
                                  {tvNewProgram, (u32)AllocateTvResource, {}},
                                  {stereoPosition, (u32)SpeakerPosition, {}},
                                  {stereoUpdate, (u32)SpatialStereo, {}},
                                  {stereoAbsent, (u32)SpatialStereo, {}},
                                  {speakerPlayCall, (u32)PlaySpatialMusic, {}},
                                  {forwardFloorToggle, (u32)ToggleFromInput, {}},
                                  {forwardTopToggle, (u32)ToggleFromInput, {}},
                                  {contactFirstToggle, (u32)ToggleFromInput, {}},
                                  {contactTopToggle, (u32)ToggleFromInput, {}},
                                  {contactFloorToggle, (u32)ToggleFromInput, {}},
                                  {setupActorCall, (u32)SetupDisplayActor, {}},
                                  {switchProbe, (u32)SwitchAt, {}},
                                  {switchBottom, (u32)SwitchAt, {}},
                                  {switchTop, (u32)SwitchAt, {}},
                                  {releaseSwitch, (u32)SelectReleaseContact, {}},
                                  {gyroidCall, (u32)RunGyroid, {}},
                                  {commandStage, (u32)GyroidStage, {}},
                                  {gyroidStage, (u32)GyroidStage, {}},
                                  {stateStage, (u32)GyroidStage, {}},
                                  {gyroidLookup, (u32)GyroidAt, {}},
                                  {stateLookup, (u32)GyroidAt, {}},
                                  {stateRepeatLookup, (u32)GyroidAt, {}},
                                  {ejectCleanupCall, (u32)EjectSong, {}},
                                  {playPowerProbe, (u32)SelectableStereoPower, {}},
                                  {stopPowerProbe, (u32)StoppableStereoPower, {}},
                                  {writeStereoItems, (u32)StereoItems, {}},
                                  {menuStereoItems, (u32)StereoItems, {}},
                                  {powerStereoItems, (u32)StereoActorItems, {}},
                                  {playStereoItems, (u32)StereoActorItems, {}},
                                  {queueStereoItems, (u32)StereoActorItems, {}},
                                  {resetStereoItems, (u32)StereoItems, {}},
                                  {stopStereoItems, (u32)StereoActorItems, {}},
                                  {nextStereoItems, (u32)StereoActorItems, {}},
                                  {resumeStereoItems, (u32)StereoActorItems, {}},
                                  {changeStereoItems, (u32)StereoActorItems, {}},
                                  {clearStereoItems, (u32)StereoActorItems, {}},
                                  {menuSongLibrary, (u32)StereoResident, {}},
                                  {powerSongLibrary, (u32)StereoResident, {}},
                                  {playSongLibrary, (u32)StereoResident, {}},
                                  {changeSongLibrary, (u32)StereoResident, {}},
                                  {menuSongStage, (u32)StereoHouse, {}},
                                  {menuWriteStage, (u32)StereoHouse, {}},
                                  {powerSongStage, (u32)StereoHouse, {}},
                                  {stopSongStage, (u32)StereoHouse, {}},
                                  {musicInit, (u32)BeginMusic, {}},
                                  {musicCalc, (u32)MusicAvailable, {}},
                                  {musicExit, (u32)EndMusic, {}},
                                  {audioPowerRoom, (u32)StereoPowerRoom, {}}};
OF_EXPORT Hook stereoCommandHook, stereoRecordHook, transitionHook, commandHook, noteHook, tvUnloadHook;

OF_COMPACT bool InstallFailure(unsigned line) {
    ofBoot[3] = line;
    OSD::Notify(Utils::Format("install refused at source line %u", line));
    return false;
}
OF_EXPORT OF_COMPACT bool PrepareInteractions() {
    if (OriginalCall(npcStepCall) != sites[npcStep] ||
        OriginalCall(bankVramFirst) != sites[vramCreate] ||
        OriginalCall(bankVramSecond) != sites[vramCreate])
        return InstallFailure(__LINE__);
    actionCommitHook.Initialize(sites[actionCommit], (u32)CommitAction).SetFlags(USE_LR_TO_RETURN);
    gripPermissionHook.InitializeForMitm(sites[gripPermission], (u32)GripPermission);
    uiHeapHook.Initialize(sites[uiHeapInit], (u32)InitUiHeap).SetFlags(USE_LR_TO_RETURN);
    deviceAddressHook.Initialize(sites[linearInitCall], (u32)InitLinear).SetFlags(USE_LR_TO_RETURN);
    hasTvHeaps = reinterpret_cast<bool (*)()>(OriginalCall(tvHeapsGate));
    tvAllocator = reinterpret_cast<TvAllocator>(OriginalCall(tvCommon));
    updateStereo = reinterpret_cast<AudioUpdate>(OriginalCall(stereoUpdate));
    nativeSpeakerPosition =
        reinterpret_cast<decltype(nativeSpeakerPosition)>(OriginalCall(stereoPosition));
    if (!hasTvHeaps || !tvAllocator || !updateStereo || !nativeSpeakerPosition ||
        OriginalCall(speakerPlayCall) != sites[speakerPlay] ||
        OriginalCall(stereoAbsent) != (u32)updateStereo ||
        !Process::Read32(sites[tvSoundManager] + 0x48, soundDataSlot) || !soundDataSlot)
        return InstallFailure(__LINE__);
    const Site programSites[] = {bankHeapCall, tvNext, tvFirstAudio, tvSecondAudio, tvNewProgram};
    for (auto site : programSites)
        if (OriginalCall(site) != (u32)tvAllocator)
            return InstallFailure(__LINE__);
    tvUnloadHook.InitializeForMitm(sites[tvUnload], (u32)UnloadTownTv);
    setupActor = reinterpret_cast<SetupActor>(OriginalCall(setupActorCall));
    nativeToggle = reinterpret_cast<decltype(nativeToggle)>(OriginalCall(forwardFloorToggle));
    if (!setupActor || !nativeToggle)
        return InstallFailure(__LINE__);
    const Site toggleSites[] = {forwardTopToggle, contactFirstToggle, contactTopToggle,
                                contactFloorToggle};
    for (auto site : toggleSites)
        if (OriginalCall(site) != (u32)nativeToggle)
            return InstallFailure(__LINE__);
    worldLookup = reinterpret_cast<WorldLookup>(OriginalCall(switchProbe));
    tileLookup = reinterpret_cast<TileLookup>(OriginalCall(gyroidLookup));
    isStageKind = reinterpret_cast<KindTest>(OriginalCall(gyroidStage));
    gyroidCommand = reinterpret_cast<GyroidCommand>(OriginalCall(gyroidCall));
    selectContact = reinterpret_cast<SelectContact>(OriginalCall(releaseSwitch));
    isMusicStage = reinterpret_cast<MusicStage>(OriginalCall(musicInit));
    nativeStereoItems =
        reinterpret_cast<decltype(nativeStereoItems)>(OriginalCall(writeStereoItems));
    nativeStereoResident =
        reinterpret_cast<decltype(nativeStereoResident)>(OriginalCall(menuSongLibrary));
    nativeStereoHouse = reinterpret_cast<decltype(nativeStereoHouse)>(OriginalCall(menuSongStage));
    nativeEjectCleanup = reinterpret_cast<EjectCleanup>(OriginalCall(ejectCleanupCall));
    stereoTicks = reinterpret_cast<decltype(stereoTicks)>(OriginalCall(stereoClockCall));
    u32 clockAddress{};
    if (!nativeEjectCleanup || !stereoTicks ||
        *reinterpret_cast<const u32*>(sites[stereoClockCall] - 4) != 0xe59f004c ||
        !Process::Read32(sites[stereoClockCall] + 0x50, clockAddress) || !clockAddress)
        return InstallFailure(__LINE__);
    stereoClock = reinterpret_cast<void*>(clockAddress);
    nativeStereoPower = reinterpret_cast<decltype(nativeStereoPower)>(OriginalCall(playPowerProbe));
    if (OriginalCall(stopPowerProbe) != (u32)nativeStereoPower || !nativeStereoPower ||
        !nativeStereoItems || !nativeStereoResident || !nativeStereoHouse)
        return InstallFailure(__LINE__);
    for (const auto& entry : interactions) {
        if ((entry.callback == (u32)StereoItems || entry.callback == (u32)StereoActorItems) &&
            OriginalCall(entry.site) != (u32)nativeStereoItems)
            return InstallFailure(__LINE__);
        if (entry.callback == (u32)StereoResident &&
            OriginalCall(entry.site) != (u32)nativeStereoResident)
            return InstallFailure(__LINE__);
        if (entry.callback == (u32)StereoHouse &&
            OriginalCall(entry.site) != (u32)nativeStereoHouse)
            return InstallFailure(__LINE__);
    }
    stereoCommandHook.InitializeForMitm(sites[stereoCommand], (u32)PlayOutdoorSelection);
    stereoRecordHook.InitializeForMitm(sites[stereoRecord], (u32)SelectedSong);
    ownRoom = reinterpret_cast<bool (*)(u32)>(OriginalCall(audioPowerRoom));
    if (!worldLookup || !tileLookup || !isStageKind || !gyroidCommand || !selectContact ||
        !isMusicStage || !ownRoom)
        return InstallFailure(__LINE__);
    const Site switchSites[] = {switchBottom, switchTop, chairSitLookup, chairStandLookup};
    for (auto site : switchSites)
        if (OriginalCall(site) != (u32)worldLookup)
            return InstallFailure(__LINE__);
    const Site lookupSites[] = {stateLookup, stateRepeatLookup};
    for (auto site : lookupSites)
        if (OriginalCall(site) != (u32)tileLookup)
            return InstallFailure(__LINE__);
    const Site musicSites[] = {musicCalc, musicStop, musicLoad, musicExit};
    for (auto site : musicSites)
        if (OriginalCall(site) != (u32)isMusicStage)
            return InstallFailure(__LINE__);
    if (OriginalCall(stateStage) != (u32)isStageKind ||
        *reinterpret_cast<const u32*>(sites[createRoomMusic]) != 0xe59f0018 ||
        *reinterpret_cast<const u32*>(sites[initializeRoomMusic]) != 0xe59f0018 ||
        *reinterpret_cast<const u32*>(sites[musicInit] + 16) != OF_musicBL ||
        *reinterpret_cast<const u32*>(sites[createMusicInstance] + 8) != 0xe59f60cc ||
        !Process::Read32(sites[createRoomMusic] + 0x20, musicHeapSlot) || !musicHeapSlot ||
        !Process::Read32(sites[createMusicInstance] + 0xdc, musicInstanceSlot) ||
        !musicInstanceSlot)
        return InstallFailure(__LINE__);
    nativeFieldMatrix = reinterpret_cast<FieldMatrix>(OriginalCall(fieldMatrix));
    if (!nativeFieldMatrix)
        return InstallFailure(__LINE__);
    for (auto& entry : interactions)
        entry.hook.Initialize(sites[entry.site], entry.callback).SetFlags(USE_LR_TO_RETURN);
    if (OriginalCall(commandStage) != (u32)isStageKind)
        return InstallFailure(__LINE__);
    commandHook.InitializeForMitm(sites[actorCommand], (u32)RunActorCommand);
    noteHook.Initialize(sites[instrumentNote], (u32)PlayInstrument).SetFlags(USE_LR_TO_RETURN);
    transitionHook.InitializeForMitm(sites[actorTransition], (u32)TransitionDisplay);
    return true;
}

OF_COMPACT bool InstallHooks() {
    using namespace of_support;
    for (unsigned i = 0; i < siteCount; ++i) {
        if (!sites[i])
            return InstallFailure(__LINE__);
    }
    furnitureMessageHook
        .Initialize(sites[talkDispatch], reinterpret_cast<u32>(DispatchFurnitureMessage))
        .SetFlags(USE_LR_TO_RETURN);
    displayStateHook.InitializeForMitm(sites[changeFurnitureState],
                                       reinterpret_cast<u32>(ChangeDisplayState));
    if (!PrepareInteractions())
        return InstallFailure(__LINE__);
    if (OriginalCall(moduleRequest) != sites[getInfo])
        return InstallFailure(__LINE__);
    runCommands = reinterpret_cast<RunCommands>(OriginalCall(buildStage));
    getField = reinterpret_cast<GetField>(OriginalCall(fieldScan));
    loadCro = reinterpret_cast<LoadCro>(OriginalCall(loadStageCro));
    unloadCro = reinterpret_cast<UnloadCro>(OriginalCall(unloadStageCro));
    readStageFile = reinterpret_cast<ReadStageFile>(OriginalCall(stageFileRead));
    const u32 ctor = sites[netHeapCtor] & ~1u;
    u32 heapGlobals;
    if (!readStageFile || *reinterpret_cast<const u32*>(ctor + 0x1c) != 0x66604c06 ||
        !Process::Read32(ctor + 0x38, heapGlobals) || !heapGlobals)
        return InstallFailure(__LINE__);
    loadSceneAnims = reinterpret_cast<SceneAnims>(OriginalCall(sceneAnimCall));
    loadAnimBank = reinterpret_cast<BankLoad>(OriginalCall(animBankCall));
    releaseSceneAnims = reinterpret_cast<void (*)(u8*)>(OriginalCall(sceneAnimRelease));
    readAudioFile = reinterpret_cast<ReadAudioFile>(OriginalCall(audioFileLookup));
    readWaveInfo = reinterpret_cast<ReadWaveInfo>(OriginalCall(waveInfoLookup));
    if (!loadSceneAnims || !loadAnimBank || !releaseSceneAnims || !readWaveInfo || !readAudioFile ||
        OriginalCall(audioStreamLookup) != reinterpret_cast<u32>(readAudioFile) ||
        !Process::Read32(sites[stageAudioBusy] + 0x3c, audioManagerSlot) || !audioManagerSlot)
        return InstallFailure(__LINE__);
    sceneAnimHook.Initialize(sites[sceneAnimCall], reinterpret_cast<u32>(LoadTownAnims))
        .SetFlags(USE_LR_TO_RETURN);
    sceneReleaseHook
        .Initialize(sites[sceneAnimRelease], reinterpret_cast<u32>(ReleaseTownResources))
        .SetFlags(USE_LR_TO_RETURN);
    audioFileHook.Initialize(sites[audioFileLookup], reinterpret_cast<u32>(ReadMovementFile))
        .SetFlags(USE_LR_TO_RETURN);
    audioStreamHook.Initialize(sites[audioStreamLookup], reinterpret_cast<u32>(ReadMovementFile))
        .SetFlags(USE_LR_TO_RETURN);
    waveInfoHook.Initialize(sites[waveInfoLookup], reinterpret_cast<u32>(ReadMovementWaves))
        .SetFlags(USE_LR_TO_RETURN);
    netHeapSlot = heapGlobals + 0x64;
    u32 stageParent;
    if (!Process::Read32(sites[managerCapacityCall] + 0x2dc, stageParent) ||
        stageParent != heapGlobals + 4)
        return InstallFailure(__LINE__);
    stageFileHook.Initialize(sites[stageFileRead], reinterpret_cast<u32>(ReadTownModule))
        .SetFlags(USE_LR_TO_RETURN);
    freeRoamInputCheck = reinterpret_cast<bool (*)()>(OriginalCall(freeRoamInput));
    nativeCommit = reinterpret_cast<int (*)(bool)>(OriginalCall(saveCommitCall));
    if (!freeRoamInputCheck || !nativeCommit)
        return InstallFailure(__LINE__);
    inputHook.Initialize(sites[freeRoamInput], reinterpret_cast<u32>(FreeRoamInput))
        .SetFlags(USE_LR_TO_RETURN);
    commitHook.Initialize(sites[saveCommitCall], reinterpret_cast<u32>(SaveFurniture))
        .SetFlags(USE_LR_TO_RETURN);
    // Version-locked extra call site. Do not install on another executable.
    gardenReloadHook.Initialize(OF_gardenReload, reinterpret_cast<u32>(ReloadGarden))
        .SetFlags(USE_LR_TO_RETURN);
    stageCapacity = reinterpret_cast<StageCapacity>(OriginalCall(managerCapacityCall));
    setMatrix = reinterpret_cast<SetMatrix>(OriginalCall(modelMatrixCall));
    makeOutdoorMatrix = reinterpret_cast<MakeOutdoorMatrix>(OriginalCall(outdoorMatrixCall));
    setScale = reinterpret_cast<SetScale>(OriginalCall(drawScaleCall));
    if (!setMatrix || !makeOutdoorMatrix || !setScale)
        return InstallFailure(__LINE__);
    modelMatrixHook.Initialize(sites[modelMatrixCall], reinterpret_cast<u32>(SetFurnitureMatrix))
        .SetFlags(USE_LR_TO_RETURN);
    drawScaleHook.Initialize(sites[drawScaleCall], reinterpret_cast<u32>(DrawFurnitureScale))
        .SetFlags(USE_LR_TO_RETURN);
    menuReturn = reinterpret_cast<MenuReturn>(OriginalCall(menuReturnCall));
    searchPlace = reinterpret_cast<SearchPlace>(OriginalCall(displaySearchCall));
    debitSlot = reinterpret_cast<DebitSlot>(OriginalCall(displayDebitCall));
    playerAction = reinterpret_cast<PlayerAction>(OriginalCall(playerActionCall));
    destroy = reinterpret_cast<Destroy>(OriginalCall(destroyCall));
    if (!destroy || OriginalCall(actionProbeCall) != reinterpret_cast<u32>(playerAction))
        return InstallFailure(__LINE__);
    destroyHook.Initialize(sites[destroyCall], reinterpret_cast<u32>(DestroyDisplay))
        .SetFlags(USE_LR_TO_RETURN);
    actionProbeHook.Initialize(sites[actionProbeCall], reinterpret_cast<u32>(HandlePlayerAction))
        .SetFlags(USE_LR_TO_RETURN);
    originalPushGate = reinterpret_cast<Gate>(OriginalCall(pushGateCall));
    localPlayer = reinterpret_cast<LocalPlayer>(OriginalCall(localPlayerCall));
    if (!menuReturn || !searchPlace || !debitSlot || !playerAction || !originalPushGate ||
        !localPlayer || OriginalCall(displayCreateCall) != Factory())
        return InstallFailure(__LINE__);
    menuReturnHook.Initialize(sites[menuReturnCall], reinterpret_cast<u32>(RunPocketReturn))
        .SetFlags(USE_LR_TO_RETURN);
    placeSearchHook.Initialize(sites[displaySearchCall], reinterpret_cast<u32>(FindPocketPlacement))
        .SetFlags(USE_LR_TO_RETURN);
    placeFactoryHook
        .Initialize(sites[displayCreateCall], reinterpret_cast<u32>(CreatePocketFurniture))
        .SetFlags(USE_LR_TO_RETURN);
    debitHook.Initialize(sites[displayDebitCall], reinterpret_cast<u32>(DebitPocketSlot))
        .SetFlags(USE_LR_TO_RETURN);
    stageTest = reinterpret_cast<StageTest>(OriginalCall(contactStageCall));
    nativeMotionGate = reinterpret_cast<Gate>(OriginalCall(motionGateCall));
    if (!stageTest || OriginalCall(itemTableStage) != reinterpret_cast<u32>(stageTest))
        return InstallFailure(__LINE__);
    itemTableHook.Initialize(sites[itemTableStage], reinterpret_cast<u32>(LoadFurnitureItemTable))
        .SetFlags(USE_LR_TO_RETURN);
    const u32 tableLoad = sites[actionTableLoad];
    if (*reinterpret_cast<const u32*>(tableLoad) != 0xe59f0150 ||
        !Process::Read32(tableLoad + 8 + 0x150, playerActions) || !playerActions)
        return InstallFailure(__LINE__);
    const u32 load = sites[contactTableLoad];
    if (!stageTest || OriginalCall(grabStageCall) != reinterpret_cast<u32>(stageTest) ||
        !nativeMotionGate || *reinterpret_cast<const u32*>(load) != 0xe59f0014 ||
        !Process::Read32(load + 8 + 0x14, contactTable) || !contactTable)
        return InstallFailure(__LINE__);
    appearReady = reinterpret_cast<AppearReady>(OriginalCall(appearReadyCall));
    slideSound = reinterpret_cast<SlideSound>(OriginalCall(slideSoundCall));
    setActorState = reinterpret_cast<SetActorState>(OriginalCall(turnStateCall));
    startAction = reinterpret_cast<StartAction>(OriginalCall(pickupActionCall));
    if (!setActorState || !startAction ||
        OriginalCall(pullSoundCall) != reinterpret_cast<u32>(slideSound) ||
        OriginalCall(turnGateCall) != reinterpret_cast<u32>(nativeMotionGate))
        return InstallFailure(__LINE__);
    pickupCreditHook.InitializeForMitm(sites[pickupCredit], reinterpret_cast<u32>(PickupCredit));
    turnGateHook.Initialize(sites[turnGateCall], reinterpret_cast<u32>(FurnitureTurnGate))
        .SetFlags(USE_LR_TO_RETURN);
    turnSoundHook.Initialize(sites[turnStateCall], reinterpret_cast<u32>(FurnitureTurnSound))
        .SetFlags(USE_LR_TO_RETURN);
    pullSoundHook.Initialize(sites[pullSoundCall], reinterpret_cast<u32>(SurfaceSlideCue))
        .SetFlags(USE_LR_TO_RETURN);
    const u32 sound = sites[sharedSound];
    if (!appearReady || !slideSound || *reinterpret_cast<const u32*>(sound + 0x20) != 0xe59f0024 ||
        !Process::Read32(sound + 0x4c, soundMgrSlot) || !soundMgrSlot)
        return InstallFailure(__LINE__);
    appearSoundHook.Initialize(sites[appearReadyCall], reinterpret_cast<u32>(AppearanceCue))
        .SetFlags(USE_LR_TO_RETURN);
    slideSoundHook.Initialize(sites[slideSoundCall], reinterpret_cast<u32>(SurfaceSlideCue))
        .SetFlags(USE_LR_TO_RETURN);
    grabStageHook.Initialize(sites[grabStageCall], reinterpret_cast<u32>(GrabStage))
        .SetFlags(USE_LR_TO_RETURN);
    contactStageHook
        .Initialize(sites[contactStageCall], reinterpret_cast<u32>(FurnitureContactStage))
        .SetFlags(USE_LR_TO_RETURN);
    motionGateHook.Initialize(sites[motionGateCall], reinterpret_cast<u32>(FurnitureMotionGate))
        .SetFlags(USE_LR_TO_RETURN);
    playerActionHook.Initialize(sites[playerActionCall], reinterpret_cast<u32>(HandlePlayerAction))
        .SetFlags(USE_LR_TO_RETURN);
    pushGateHook.Initialize(sites[pushGateCall], reinterpret_cast<u32>(AllowPush))
        .SetFlags(USE_LR_TO_RETURN);
    originalGate = reinterpret_cast<ActionGate>(OriginalCall(pocketActionGate));
    pocketItem = reinterpret_cast<PocketItem>(OriginalCall(pocketItemCall));
    pocketLock = reinterpret_cast<PocketLock>(OriginalCall(pocketLockCall));
    if (!originalGate || !pocketItem || !pocketLock)
        return InstallFailure(__LINE__);
    pocketActionHook
        .Initialize(sites[pocketActionGate], reinterpret_cast<u32>(FurniturePocketAction))
        .SetFlags(USE_LR_TO_RETURN);
    pocketRowsHook.Initialize(sites[appendPocketRow], reinterpret_cast<u32>(OF_AppendPocketInline))
        .SetFlags(USE_LR_TO_RETURN);
    if (!runCommands || !getField || !loadCro || !unloadCro || !stageCapacity)
        return InstallFailure(__LINE__);
    capacityHook.Initialize(sites[managerCapacityCall], reinterpret_cast<u32>(ManagerCapacity))
        .SetFlags(USE_LR_TO_RETURN);
    loadHook.Initialize(sites[loadStageCro], reinterpret_cast<u32>(LoadStageCro))
        .SetFlags(USE_LR_TO_RETURN);
    unloadHook.Initialize(sites[unloadStageCro], reinterpret_cast<u32>(UnloadStageCro))
        .SetFlags(USE_LR_TO_RETURN);
    calcHook.InitializeForMitm(sites[managerCalc], reinterpret_cast<u32>(ManagerCalc));
    scanHook.Initialize(sites[fieldScan], reinterpret_cast<u32>(FieldForRoomReconstruction))
        .SetFlags(USE_LR_TO_RETURN);
    buildHook.Initialize(sites[buildStage], reinterpret_cast<u32>(BuildStage))
        .SetFlags(USE_LR_TO_RETURN);
    moduleHook.Initialize(sites[moduleRequest], reinterpret_cast<u32>(ModuleRequest))
        .SetFlags(USE_LR_TO_RETURN);
    for (auto& entry : interactions) {
        if (entry.hook.Enable() != HookResult::Success) {
            Remove();
            return InstallFailure(__LINE__);
        }
    }
    Hook* const installedHooks[] = {&actionCommitHook, &gripPermissionHook, &uiHeapHook, &deviceAddressHook, &stereoRecordHook, &stereoCommandHook,
                                    &commandHook,       &noteHook,         &tvUnloadHook,
                                    &transitionHook,    &displayStateHook, &furnitureMessageHook,
                                    &waveInfoHook,      &audioStreamHook,  &audioFileHook,
                                    &sceneReleaseHook,  &sceneAnimHook,    &itemTableHook,
                                    &commitHook,        &inputHook,        &destroyHook,
                                    &actionProbeHook,   &appearSoundHook,  &pullSoundHook,
                                    &turnGateHook,      &turnSoundHook,    &pickupCreditHook,
                                    &slideSoundHook,    &motionGateHook,   &contactStageHook,
                                    &grabStageHook,     &pushGateHook,     &playerActionHook,
                                    &debitHook,         &placeFactoryHook, &placeSearchHook,
                                    &menuReturnHook,    &modelMatrixHook,  &drawScaleHook,
                                    &unloadHook,        &stageFileHook,    &loadHook,
                                    &capacityHook,      &calcHook,         &scanHook,
                                    &buildHook,         &moduleHook,       &pocketActionHook,
                                    &pocketRowsHook};
    for (auto* hook : installedHooks) {
        if (hook->Enable() != HookResult::Success) {
            Remove();
            return InstallFailure(__LINE__);
        }
    }
    if (OriginalCall(soundCapacityCall) != OriginalCall(managerCapacityCall))
        return InstallFailure(__LINE__);
    static const u32 groundCallbacks[] = {(u32)FurnitureEmpty,     (u32)FurnitureEmpty,
                                          (u32)FurnitureEmpty,     (u32)FurnitureEmpty,
                                          (u32)FurnitureEmpty,     (u32)FurnitureEmpty,
                                          (u32)FurnitureEmpty,     (u32)FurnitureDesignRows,
                                          (u32)DesignAccess,       (u32)DesignAccess,
                                          (u32)DesignCheck,        (u32)DesignPlace,
                                          (u32)DesignCreate,       (u32)DesignCreate,
                                          (u32)DesignCreate,       (u32)DesignCreate,
                                          (u32)DesignCreate,       (u32)DesignGround,
                                          (u32)PocketGround,       (u32)GroundUnit,
                                          (u32)GroundLoad,         (u32)GroundOp,
                                          (u32)DropMenu,           (u32)DropArea,
                                          (u32)FurnitureWriteCell, (u32)PickupArea,
                                          (u32)ProcessVisits,      (u32)CampFurniture,
                                          (u32)CampFurniture,      (u32)CampFurniture,
                                          (u32)PickupCell,         (u32)PlantMenu,
                                          (u32)PlantMenu,          (u32)PlantGround,
                                          (u32)InitNoDevice,       (u32)LoadRoImage,
                                          (u32)InitGameHeaps,      (u32)FurnitureVisitMessage};
    static_assert(sizeof(groundCallbacks) / 4 == visitMessage - pattern0 + 1);
    for (unsigned i = 0; i < sizeof(groundCallbacks) / 4; ++i) {
        groundHooks[i]
            .Initialize(sites[pattern0 + i], groundCallbacks[i])
            .SetFlags(USE_LR_TO_RETURN);
        if (groundHooks[i].Enable() != HookResult::Success) {
            Remove();
            return InstallFailure(__LINE__);
        }
    }
    for (unsigned i = 0; i < sizeof(seatHooks) / sizeof(*seatHooks); ++i) {
        const u32 lookup = sites[seatFront + i];
        const u32 callback = seatFront + i == bedEntry        ? (u32)BedEntryCall
                             : seatFront + i == bedFloorCall  ? (u32)BedFloorCall
                             : seatFront + i == actorPoolCall ? (u32)AllocateActors
                             : seatFront + i == fieldAreaCall ? (u32)UpdateFieldArea
                                                              : (u32)SeatAt;
        seatHooks[i].Initialize(lookup, callback).SetFlags(USE_LR_TO_RETURN);
        if (seatHooks[i].Enable() != HookResult::Success) {
            Remove();
            return InstallFailure(__LINE__);
        }
    }
    const u32 moveFloorSite = sites[motionFloorCall], roomSite = sites[blockedEntry];
    const u32 shopSite = sites[removalShop];
    const u32 requestSite = sites[speakerRequest], releaseSite = sites[speakerRelease],
              gainSite = sites[fieldGain];
    speakerRequestHook.Initialize(requestSite, (u32)FurnitureSpeakerRequest)
        .SetFlags(USE_LR_TO_RETURN);
    speakerReleaseHook.Initialize(releaseSite, (u32)FurnitureSpeakerRelease)
        .SetFlags(USE_LR_TO_RETURN);
    fieldGainHook.Initialize(gainSite, (u32)FieldGain).SetFlags(USE_LR_TO_RETURN);
    const u32 fgSite = sites[shopForeground];
    shopForegroundHook.Initialize(fgSite, (u32)FurnitureShopForeground).SetFlags(USE_LR_TO_RETURN);
    removalShopHook.Initialize(shopSite, (u32)FurnitureRemovalShop).SetFlags(USE_LR_TO_RETURN);
    motionFloorHook.Initialize(moveFloorSite, (u32)FurnitureMotionFloor).SetFlags(USE_LR_TO_RETURN);
    blockedEntryHook.InitializeForMitm(roomSite, (u32)BlockedRoomCaller);
    if (speakerRequestHook.Enable() != HookResult::Success ||
        speakerReleaseHook.Enable() != HookResult::Success ||
        fieldGainHook.Enable() != HookResult::Success ||
        shopForegroundHook.Enable() != HookResult::Success ||
        removalShopHook.Enable() != HookResult::Success ||
        motionFloorHook.Enable() != HookResult::Success ||
        blockedEntryHook.Enable() != HookResult::Success) {
        Remove();
        return InstallFailure(__LINE__);
    }
    const u32 soundSite =
        sites[soundCapacityCall]; // Explicit standalone gateway after musicPredicate.
    soundCapacityHook.Initialize(soundSite, (u32)SoundCapacity).SetFlags(USE_LR_TO_RETURN);
    if (soundCapacityHook.Enable() != HookResult::Success) {
        Remove();
        return InstallFailure(__LINE__);
    }
    const u32 floorSite = sites[placeFloorCall], musicSite = sites[musicPredicate];
    floorHook.Initialize(floorSite, (u32)OutdoorPlaceFloor).SetFlags(USE_LR_TO_RETURN);
    musicPredicateHook.InitializeForMitm(musicSite, (u32)GyroidRoomCaller);
    if (floorHook.Enable() != HookResult::Success ||
        musicPredicateHook.Enable() != HookResult::Success) {
        Remove();
        return InstallFailure(__LINE__);
    }
    const u32 limitSite = sites[maxFurniture];
    maxFurnitureHook.InitializeForMitm(limitSite, reinterpret_cast<u32>(MaxFurniture));
    if (maxFurnitureHook.Enable() != HookResult::Success) {
        Remove();
        return InstallFailure(__LINE__);
    }
    if (gardenReloadHook.Enable() != HookResult::Success) {
        Remove();
        return InstallFailure(__LINE__);
    }
    return true;
}

OF_COMPACT void RemoveHooks() {
    for (auto& hook : groundHooks)
        if (hook.IsEnabled())
            hook.Disable();
    for (auto& hook : seatHooks)
        if (hook.IsEnabled())
            hook.Disable();
    if (blockedEntryHook.IsEnabled())
        blockedEntryHook.Disable();
    if (fieldGainHook.IsEnabled())
        fieldGainHook.Disable();
    if (speakerReleaseHook.IsEnabled())
        speakerReleaseHook.Disable();
    if (speakerRequestHook.IsEnabled())
        speakerRequestHook.Disable();
    if (shopForegroundHook.IsEnabled())
        shopForegroundHook.Disable();
    if (removalShopHook.IsEnabled())
        removalShopHook.Disable();
    if (motionFloorHook.IsEnabled())
        motionFloorHook.Disable();
    if (soundCapacityHook.IsEnabled())
        soundCapacityHook.Disable();
    if (musicPredicateHook.IsEnabled())
        musicPredicateHook.Disable();
    if (floorHook.IsEnabled())
        floorHook.Disable();
    if (maxFurnitureHook.IsEnabled())
        maxFurnitureHook.Disable();
    if (gardenReloadHook.IsEnabled())
        gardenReloadHook.Disable();
    UnbindGyroid();
    for (auto& entry : interactions)
        if (entry.hook.IsEnabled())
            entry.hook.Disable();
    Hook* const removableHooks[] = {&pocketRowsHook,   &pocketActionHook,
                                    &moduleHook,       &buildHook,
                                    &scanHook,         &calcHook,
                                    &capacityHook,     &loadHook,
                                    &stageFileHook,    &unloadHook,
                                    &drawScaleHook,    &modelMatrixHook,
                                    &menuReturnHook,   &placeSearchHook,
                                    &placeFactoryHook, &debitHook,
                                    &playerActionHook, &pushGateHook,
                                    &grabStageHook,    &contactStageHook,
                                    &motionGateHook,   &pullSoundHook,
                                    &turnGateHook,     &turnSoundHook,
                                    &pickupCreditHook, &slideSoundHook,
                                    &appearSoundHook,  &actionProbeHook,
                                    &destroyHook,      &inputHook,
                                    &commitHook,       &itemTableHook,
                                    &sceneAnimHook,    &sceneReleaseHook,
                                    &audioFileHook,    &audioStreamHook,
                                    &waveInfoHook,     &furnitureMessageHook,
                                    &displayStateHook, &commandHook,
                                    &noteHook,         &tvUnloadHook,
                                    &transitionHook,   &stereoCommandHook,
                                    &stereoRecordHook, &deviceAddressHook, &uiHeapHook, &gripPermissionHook, &actionCommitHook};
    for (auto* hook : removableHooks)
        if (hook->IsEnabled())
            hook->Disable();
}
} // namespace furniture
