#pragma once
#include "types.hpp"

namespace furniture {

// actors.cpp
extern Destroy destroy;

// animations.cpp
extern void (*releaseSceneAnims)(u8*);
extern ReadStageFile readStageFile;
extern SceneAnims loadSceneAnims;
extern BankLoad loadAnimBank;
extern of_std::atomic<bool> animationReady;

// audio.cpp
extern u8 movementSoundHeap[0x20];
extern ReadAudioFile readAudioFile;
extern ReadWaveInfo readWaveInfo;
extern SoundRequest requests[movementSoundCount + 1];
extern u32 audioManagerSlot;
extern of_std::atomic<void*> individualWaveReader;
extern bool audioAttempted;
extern of_std::atomic<void*> furnitureReader;
extern of_std::atomic<u32> splitWaveMask;
extern u32 soundDataSlot;
extern SetActorState setActorState;
extern const Placement* soundingPickup;

// collision.cpp
extern Displayed* tiles[32];
extern LocalPlayer localPlayer;
extern bool insideDisplay;
extern Placement* surfaceRequest;
extern TileLookup tileLookup;

// outdoor.cpp
extern StereoState fallbackStereo;
extern Hook seatHooks[bedFloorCall - seatFront + 1];
extern Hook groundHooks[visitMessage - pattern0 + 1];

// flowers.cpp
extern FlowerTurn flowerTurn;
extern u16 flowerIndex[256];
extern u32 flowerGrip;
extern bool flowerRefreshPending;
extern FieldMatrix nativeFieldMatrix;
extern const Placement* creatingLoose;

// ground.cpp
extern GroundWatch watches[32];
extern void* groundField;
extern storage::Record* guestDrops;
extern unsigned guestDropCount;
extern bool groundSearch, droppingRock;
extern bool planting;

// hooks.cpp
extern Hook menuReturnHook, placeSearchHook, placeFactoryHook, debitHook, playerActionHook, pushGateHook;
extern Hook furnitureMessageHook, displayStateHook;
extern Hook destroyHook, actionProbeHook, deviceAddressHook, uiHeapHook, actionCommitHook, gripPermissionHook;
extern Hook appearSoundHook, slideSoundHook, pullSoundHook, turnSoundHook, turnGateHook, pickupCreditHook;
extern Hook motionGateHook, grabStageHook, contactStageHook;
extern Hook modelMatrixHook, drawScaleHook;
extern Hook pocketRowsHook, pocketActionHook;
extern Hook sceneAnimHook, sceneReleaseHook, audioFileHook, audioStreamHook, waveInfoHook;
extern Hook commitHook, inputHook, itemTableHook;
extern Hook stageFileHook, moduleHook, buildHook, scanHook, calcHook, loadHook, unloadHook, capacityHook;
extern RunCommands runCommands;
extern GetField getField;
extern StageCapacity stageCapacity;
extern Hook stereoCommandHook, stereoRecordHook, transitionHook, commandHook, noteHook, tvUnloadHook;

// initialization.cpp
extern of_std::atomic<Status> status;
extern bool restored, storageReady;
extern u32 pendingMenu;
extern u8 bankWait;
extern bool designSlot;
extern unsigned managedStage;
extern bool managedScene;
extern bool structuresFirst;

// instruments.cpp
extern u8 extraInstrumentHeap[0x20];
extern u8 instrumentHeap[0x20];
extern void* instrumentBacking;

// interaction.cpp
extern bool (*freeRoamInputCheck)();
extern u32 playerActions;
extern u32 musicHeapSlot, musicInstanceSlot;
extern GyroidTarget gyroidTarget;

// inventory.cpp
extern StageTest stageTest;
extern u32 contactTable;

// memory.cpp
extern bool (*hasTvHeaps)();
extern of_std::atomic<IndoorLoad> indoorLoad;
extern void* visitHeap;
extern void* systemHeap;
extern NativeBuffer displayMemory, stereoMemory;
extern u32 visitExtra;
extern bool newConsole;
extern void* voiceBuffer;
extern void* tvBuffers[2];
extern void* tvParent;
extern TvAllocator tvAllocator;
extern void* modelRoot;
extern u32 modelRootSize;
extern of_std::atomic<u32> linearModelSize;
extern u32 bankNumber, townBanksRemaining, firstRootBank;
extern Hook maxFurnitureHook, floorHook, musicPredicateHook, soundCapacityHook;

// models.cpp
extern ModelView* creatingView;
extern ModelView* generalOwners[previewTags];
extern PreviewSize previewSizes[sizeof(resources) / sizeof(*resources)];

// modules.cpp
extern LoadCro loadCro;
extern UnloadCro unloadCro;
extern ModuleWorkspace workspaces[2];
extern ChestModule chest;
extern Hook blockedEntryHook, motionFloorHook, removalShopHook, shopForegroundHook, speakerRequestHook,
    speakerReleaseHook, fieldGainHook;
extern MusicStage isMusicStage;
extern bool outdoorMusic;
extern GyroidModule gyroidModule;
extern ModulePlan modulePlan;

// movement.cpp
extern u8 gripRecord[64];
extern Displayed* placing;
extern Displayed* held;
extern Center gripOrigin;
extern Displayed* pendingTap;
extern unsigned tapFrames;
extern Displayed* picking;
extern u8* pickupPlayer;
extern bool pickupCredited;
extern Placement pendingLoose;
extern Gate nativeMotionGate;
extern SelectContact selectContact;
extern AppearReady appearReady;
extern SlideSound slideSound;
extern u32 soundMgrSlot;

// networking.cpp
extern bool guestScene;
extern VisitGrip visitGrip;
extern VisitPage received;
extern u32 visitEpoch, visitCursor, visitRetry;
extern bool pageReady, refreshVisit, groundPage, refreshPower, powerPage;
extern VisitPage outgoingPower;

// persistence.cpp
extern int (*nativeCommit)(bool);
extern unsigned recoveryRecord;
extern u32 placementNotices, powerNotices;
extern bool insidePush;

// pickup.cpp
extern StartAction startAction;

// placement.cpp
extern StepAside pendingStep;
extern SearchPlace searchPlace;

// rendering.cpp
extern SetMatrix setMatrix;
extern SetScale setScale;
extern MakeOutdoorMatrix makeOutdoorMatrix;
extern ActionGate originalGate;
extern PocketItem pocketItem;
extern PocketLock pocketLock;
extern MenuReturn menuReturn;
extern DebitSlot debitSlot;
extern PlayerAction playerAction;
extern Gate originalPushGate;
extern u32 selectedSlot;

// seating.cpp
extern bool (*nativeToggle)(u8*);
extern WorldLookup worldLookup;
extern GyroidCommand gyroidCommand;
extern KindTest isStageKind;
extern bool actionProbe;

// stereo.cpp
extern const Center* (*nativeSpeakerPosition)(u8*);
extern bool (*ownRoom)(u32);
extern u64 (*stereoTicks)(void*);
extern int (*nativeStereoPower)(u8*);
extern void* (*nativeStereoResident)(u32);
extern void* (*nativeStereoItems)(u32);
extern StereoState* commandStereo;
extern float stereoMix;
extern bool (*nativeStereoHouse)(u32, u32);
extern void* stereoClock;
extern EjectCleanup nativeEjectCleanup;
extern AudioUpdate updateStereo;

// streaming.cpp
extern u32 managerBanks, actorBlocks;
extern StreamStats streamStats;
extern StreamCache cache;
extern Travel travel;
extern Item selectedItem;
extern SetupActor setupActor;

// tabletop.cpp
extern SurfaceQuery* query;
extern bool probingDrop;
} // namespace furniture
