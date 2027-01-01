#pragma once
#include "state.hpp"

namespace furniture {
#ifdef OF_TRACE_TREE
OF_COMPACT void FlushTreeReport();
#endif
#ifdef OF_TREE_HEAP
OF_COMPACT void StopTreeTrace();
#endif
struct PreviewQueue;
OF_COMPACT bool InstallHooks();
OF_COMPACT void RemoveHooks();

// actors.cpp
OF_COMPACT unsigned FreeBanks();
OF_COMPACT Displayed* SetupOwner(const u8* actor);
OF_COMPACT bool Spawn(Displayed& display);
void Retire(Displayed& display);
extern "C" u8* OutdoorTableParent(void* grid, int x, int z, u8* child);
void DestroyDisplay(u32 kind, u8* actor);
OF_COMPACT __attribute__((noinline)) void DestroyDisplayImpl(u32 kind, u8* actor);
void SetupDisplayActor(u8* actor, u32 mode, u32 offset, u32 angle, u32 flags);
OF_COMPACT void UpdatePower(Displayed& display);

// animations.cpp
OF_COMPACT void* VisitAnimationHeap();
bool LoadTownAnims(u8* table, void* stageHeap);
OF_COMPACT __attribute__((noinline)) bool LoadTownAnimsImpl(u8* table, void* stageHeap);

// audio.cpp
const EmbeddedSound* Embedded(u32 id);
bool ReadMovementFile(void* reader, u32 id, AudioFile* out, int index);
bool ReadMovementWaves(void* reader, u32 id, WaveInfo* info);
void ReleaseMovementAudio();
void ReleaseTownResources(u8* table);
OF_COMPACT void LoadMovementAudio();
OF_COMPACT void PlayWithoutEmitter(const u8* actor, u32 cue);
bool AppearanceCue(const u8* actor);
u32 SurfaceSlideCue(const u8* soundPosition);
extern "C" bool OutdoorTurnSound(u8* actor, u32 state, u32 silent);
extern "C" u32 OutdoorSpeakerRequest(u8* actor, bool start);
void FieldGain(void* player, float volume);
extern "C" u32 OutdoorShopWriter(u8* actor);
extern "C" bool OutdoorRemovalShop(u32 kind, u32 stage, u8* actor);

// collision.cpp
bool Loose(const Placement& placement);
void ModelCenter(Center& pos, const Placement& placement);
OF_COMPACT bool Covers(const Placement& arg, int x, int z);
Displayed*& Block(int x, int z);
OF_COMPACT void Index(Displayed& display);
OF_COMPACT void Unindex(Displayed& display);
OF_COMPACT Displayed* AtUnit(int x, int z, const Displayed* except = nullptr, int layer = -1);
bool Occupied(int x, int z, const Displayed* except = nullptr);
OF_COMPACT bool Solid(const Displayed& display);
bool BlocksStep(const Displayed& display);
OF_COMPACT bool NpcObstacle(int x, int z);
bool NpcRoute(int x, int z, u32 field);
void ConstrainStep(Center* to, const Center* from, float radius, bool villager);
void PlayerStep(void* test, Center* to, const Center* from, u8* player, float radius, u32 group,
                u32 mask, u32 flags);
OF_COMPACT void RecoverVillager(u8* npc, const Center& pos);
void StepVillager(u8* move, bool falling);
int AcreId(int x, int z);
OF_COMPACT Acres CoveredAcres(const Placement& placement);
OF_COMPACT bool CanEnterAcre(int id, const Displayed* moving);
OF_COMPACT bool AcresHaveRoom(const Placement& target, const Displayed* moving = nullptr);
OF_COMPACT bool FlatUnit(int x, int z);
bool ClearMotion(const Center& from, const Center& to);
bool FurnitureEmpty(const Item* item);
bool StreetPaving(int x, int z);
bool OutdoorPlaceFloor(int x, int z, u8 field);
OF_COMPACT bool CurrentCell(const Displayed& display, int x, int z);
bool ClearFurnitureUnit(int x, int z, const Displayed* moving = nullptr);
bool FitsGround(const Placement& arg, int playerX, int playerZ, const Displayed* except = nullptr);

// flowers.cpp
extern "C" void FlowerModeChanged();
OF_COMPACT bool UsesFlowerModel(const u8* object);
u8 FlowerBucket(int x, int z);
bool Flower(const Item* item);
unsigned FlowerSlot(int x, int z);
void IndexFlower(unsigned i);
extern "C" OF_COMPACT bool OutdoorCampShift(const Item* item, u32 stage, int x, int z);
OF_COMPACT void LoosePosition(Center& out, const Placement& placement);
void FlowerMatrix(u8* obj, bool mode, float height);
u8* FlowerObject(int x, int z);
void RefreshFlower(int x, int z);
OF_COMPACT void RefreshFlowerAngles();
void TurnFlower(u8* player, FlowerTarget t, const Item* item, const float* stick);
__attribute__((section(".text.visit"), noinline)) void MoveVisitGrip(u8* player,
                                                                     const float* stick);
extern "C" const float* ReadFlowerStick(u8* player);
__attribute__((noinline)) bool MakeGripContact(u8* actor, u8* player, int x, int z, int dx,
                                               int dz);

// ground.cpp
bool ExtraGround();
Item* GroundCell(int x, int z);
const storage::Record& GroundRow(unsigned i);
unsigned GroundFree();
unsigned GroundIndex(int x, int z);
OF_COMPACT bool LoadGround(void* field);
bool MirrorGround(unsigned i, u8 x, u8 z, const Item& cell);
OF_COMPACT bool SyncGround();
u32 UpdateFieldArea(u8* field);
OF_COMPACT bool LooseInFlight(const u8* area, const Placement& placement);
OF_COMPACT u8* LooseObject(const Placement& placement);
void PositionLoose(u8* obj, const Displayed& top);
OF_COMPACT void TurnLoose(const Placement& base);
bool QueuedLoose(const u8* proc, int x, int z, bool upper);
OF_COMPACT void SyncLoose(const Placement& placement, bool remove);
OF_COMPACT void FinishLoosePickup();
bool HandItemEmpty(const Item* item);
extern "C" u32 OutdoorDesignRows(u8* menu, u32 count, PocketRow* rows, void* pattern);
bool DesignAccess(void* menu, u32 kind, u32 arg);
int DesignCheck(Placement* out, u32 slot, u32 mode);
int DesignPlace(Placement* out, const Item* item, const Center* pos, u32 yaw, u32 mode);
void* DesignCreate(const Placement* arg);
OF_COMPACT bool LooseDrop(const Item* item);
bool DropMenu(void* pockets, const Item* item, u32 lock);
bool DropArea();
OF_COMPACT bool OwnedGround(const Item* cell);
bool CampFurniture(const Item* cell);
const Item* PickupCell(void* field, int x, int z, u8 layer);
extern "C" __attribute__((naked)) void PickupArea();
extern "C" OF_COMPACT unsigned OutdoorItemProbe(u32 caller, const u8* player, int* frame);
extern "C" OF_COMPACT bool OutdoorWriteCell(void* acre, const Item* value, int ux, int uz,
                                            u32 layer, void* field, int ax, int az);
int DesignGround(u32 slot, u32 owner);
bool PlantMenu(void* pockets, const Item* item);
int PlantGround(const Item* item);
extern "C" OF_COMPACT int OutdoorDrop(const Item* item, u32 menu);
bool GroundUnit(int x, int z, u8 stage, u32 mode, bool check);
OF_COMPACT __attribute__((noinline)) bool GroundUnitImpl(int x, int z, u8 stage, u32 mode,
                                                         bool check);
Item* GroundLoad(void* field, int x, int z, u8 layer);
bool GroundOp(const u8* op);

// hooks.cpp
OF_COMPACT u32 Unique(const Signature& pattern, u32 start = 0x100000, u32 end = (0x100000 + OF_textSize));
OF_COMPACT u32 OriginalCall(Site site);
OF_COMPACT bool InstallFailure(unsigned line);
OF_COMPACT bool PrepareInteractions();

// initialization.cpp
bool BuildStage(const StageInfo* info, const void* functions, bool* ran);
OF_COMPACT __attribute__((noinline)) bool BuildStageImpl(const StageInfo* info,
                                                         const void* functions, bool* ran);
void* FieldForRoomReconstruction();
OF_COMPACT void ForgetOutdoorScene();
OF_COMPACT __attribute__((noinline)) u32 UpdateFieldAreaImpl(u8* field);

// instruments.cpp
OF_COMPACT void* TownFallbackHeap(u32 bytes, bool sound, u32* measured = nullptr);
OF_COMPACT void* InitInstrumentHeap(void* heap, void* parent, u32 size, void* backing = nullptr);
OF_COMPACT bool QueueActorSound(u32 sound, bool gyroid = false);
OF_COMPACT void PrepareActorSound(Displayed& display);
void UnloadTownTv(void* tv);

// interaction.cpp
OF_COMPACT bool ActiveDisplay(u8* actor);
void DispatchFurnitureMessage(u8* actor, u32 message, u32 player, ActorMessage original);
OF_COMPACT __attribute__((noinline)) void
DispatchFurnitureMessageImpl(u8* actor, u32 message, u32 player, ActorMessage original);
void DeliverState(u8* actor, u32 state, u32 arg2, u32 arg3);
bool ChangeDisplayState(u8* actor, u32 state, u32 arg2, u32 arg3, u32 tail);
bool TransitionDisplay(u8* actor, u32 state, u32 arg2, u32 arg3, u32 timeLo, u32 timeHi,
                       u32 flags);
OF_COMPACT void StartGyroid(Displayed& display, u32 beat);
OF_COMPACT void DispatchGyroid(Displayed& display, u32 beat);
OF_COMPACT bool IsSpeaker(const u8* actor);
OF_COMPACT bool IsOrgelClass(const u8* actor);
OF_COMPACT bool IsOrgel(const u8* actor);
extern "C" void OutdoorLampColor(void* material, float* rgba, u32 channel, u8* fade);
OF_COMPACT bool GripInteraction(const u8* actor);
bool ToggleFromInput(u8* actor);
OF_COMPACT __attribute__((noinline)) bool ToggleFromInputImpl(u8* actor);
void RunGyroid(u32 stage, int x, int z, u32 layer, u32 beat);
bool SendRoomState();
bool GyroidStage(u32 kind, u32 stage);
u8* GyroidAt(void* manager, int x, int z, u32 layer);
bool RunActorCommand(u8* actor, u32 state, u32 field, u32 r3, u32 a, u32 b, u32 c, u32 d, u32 e);
u8 PlayInstrument(u8* obj);
bool FreeRoamInput();
OF_COMPACT void OrderSpeaker(Displayed& display);
OF_COMPACT bool InteractionFree(const u8* player);
OF_COMPACT void FinishInteraction(int px, int pz);

// inventory.cpp
u32 RunPocketReturn(u32 context, u32 low, u32 high);
OF_COMPACT __attribute__((noinline)) u32 RunPocketReturnImpl(u32 context, u32 low, u32 high);
int FindPocketPlacement(Placement* out, const Item* item, u32 mode);
void* CreatePocketFurniture(const Placement* arg);
OF_COMPACT __attribute__((noinline)) void* CreatePocketFurnitureImpl(const Placement* arg);
u32 DebitPocketSlot(u32 inventory, u32 slot, const Item* value, u32 lock, u32 update);
OF_COMPACT __attribute__((noinline)) u32 DebitPocketSlotImpl(u32 inventory, u32 slot,
                                                             const Item* value, u32 lock,
                                                             u32 update);
bool LoadFurnitureItemTable(u32 mask, u32 stage);
OF_COMPACT bool ShowDisplay(bool pocketFurniture = false);
extern "C" u32 OutdoorAppendRow(PocketRow* rows, u32 count, const Item* item, u32 lock);
extern "C" bool OutdoorPocketAction(u32 gateArgument, u32 menu, u32 action);

// memory.cpp
extern "C" OF_COMPACT void OutdoorReservePools();
OF_COMPACT bool AllocateScenePools(bool visiting, unsigned stage = titleTown);
OF_COMPACT void ReleaseScenePools();
void* StructureHeap();
void* StageHeap();
void* FurnitureAudioParent();
void InitUiHeap(u32 bytes, void* parent);
u32 InitLinear(u32 bytes);
OF_COMPACT u32 SpareBanks(void* heap, u32 reserve, u32 bytes);
OF_COMPACT void EnsureModelRoot(u32 wanted);
OF_COMPACT u32 VramBankCapacity(u32 limit);
u32 SoundCapacity(u32 stage);
u32 MaxFurniture(u32 stage);
bool AllocateActors(void* pool, u32 count);
u32 ManagerCapacity(u32 stage);
OF_COMPACT __attribute__((noinline)) u32 ManagerCapacityImpl(u32 stage);
bool AllocateModelBank(void* allocator, u32 size, void* parent, const void* name, u32 direction,
                       bool lock);
void* AllocateVramBank(u32 size, const void* name, void* vram, u32 controlSize, void* parent);
u32 InitNoDevice(void* block, u32 size);
u32 InitGameHeaps(u32 arg);

// models.cpp
ModelView*& ResourceBucket(Item item);
unsigned ResourceIndex(Item item);
OF_COMPACT ModelView* ResourceFor(u8* proc);
OF_COMPACT void Detach(Displayed& display);
OF_COMPACT void ReleaseView(ModelView& modelView);
OF_COMPACT void HideView(ModelView& modelView);
OF_COMPACT const char* PreviewName(const Item& item);

// modules.cpp
OF_COMPACT void BindChest(u32 handle, u32 codeOffset, u32 codeSize);
OF_COMPACT bool IndoorMatches(const u32* image, u32 end);
extern "C" bool OutdoorGyroidRoom(u32 caller, u8* actor);
OF_COMPACT void BindGyroid(u32 handle, u32 offset, u32 size, u32 liveSetter = 0);
OF_COMPACT void UnbindGyroid();
u32 LoadStageCro(const u32* image, u32 imageSize, void* workspace, u32 size, u32 autoLink,
                 u32 fixLevel, u32 option);
s32 UnloadStageCro(u32 handle);
u32 LoadRoImage(u32 out, u32 session, u32 image, u32 target, u32 bytes, u32 data, u32 zero,
                u32 dataSize, u32 bss, u32 bssSize, u32 link, u32 fix, u32 option);
bool ReadTownModule(void* resource, const StagePath* path, void* heap, int alignment);
OF_COMPACT __attribute__((noinline)) bool ReadTownModuleImpl(void* resource, const StagePath* path,
                                                             void* heap, int alignment);
const StageInfo* ModuleRequest(u8 stage);

// movement.cpp
OF_COMPACT bool GrabActionsLinked();
u8* SelectReleaseContact(u32 table);
bool OwnContact(u32 table, u32 layer);
extern "C" bool OutdoorContactStage(u32 mask, u32 stage, u32 table, u32 layer);
bool GrabStage(u32 mask, u32 stage);
u32 GripPermission();
void CommitAction(u8* player, unsigned previous, unsigned next);
extern "C" bool OutdoorBlockedRoom(u32 caller, u32 globals);
extern "C" bool OutdoorMotionFloor(int x, int z, const u8* actor);
bool AllowPush();
bool MotionFootprint(const Displayed& display, MotionTiles& tiles, const Center* shift, s16 angle);
bool MotionFits(const Displayed& display, const MotionTiles& tiles, int px, int pz);
OF_COMPACT bool TurnFits(const Displayed& display, s16 angle);
OF_COMPACT bool MotionContact(const Displayed* display);
extern "C" bool OutdoorTurnGate(const u8* actor, const s16* angle);
extern "C" bool OutdoorMotionGate(const u8* actor, const Center* offset, const s16* angle);
const Item* GripTarget(u8* player, FlowerTarget t);
void GripMotion(u8* player, unsigned id);
OF_COMPACT __attribute__((noinline)) bool HandlePlayerActionImpl(u8* player, bool probe);
bool HandlePlayerAction(u8* player, bool probe);

// networking.cpp
bool Offline();
OF_COMPACT bool FriendVisit();
bool RenderSession();
OF_COMPACT bool VisitMoving();
OF_COMPACT bool AssignedToVisit();
OF_COMPACT bool VisitingHost();
OF_COMPACT bool FurnitureEditAllowed(bool* company = nullptr);
OF_COMPACT void PublishPower(const storage::Record& row);
OF_COMPACT void CommitSwitch(Displayed& display);
extern "C" void OutdoorVisitMessage(u32 sender, const void* data, u32 bytes, u32 target,
                                    u32 stage);
OF_COMPACT __attribute__((noinline)) void ReceiveVisit(u32 sender, const void* data, u32 bytes,
                                                       u32 target, u32 stage);
OF_COMPACT bool QueueVisit(const u8* queue, u32 target, const VisitHeader* h);
OF_COMPACT storage::Area VisitArea(u8 stage);
OF_COMPACT void ApplyVisitPower(const storage::Record& row);
void ProcessVisits(u8* queue);
OF_COMPACT __attribute__((noinline)) void ProcessVisitsImpl(u8* queue);
OF_COMPACT void ResetVisit();
OF_COMPACT void UpdateVisitScene();

// persistence.cpp
bool ReserveRecovery();
OF_COMPACT storage::Record RowFor(const Displayed& display);
OF_COMPACT void RecordPlacement(const Displayed& display);
OF_COMPACT __attribute__((noinline)) void RestoreRow(const storage::Record& row, unsigned slot);
OF_COMPACT __attribute__((noinline)) bool ArrivalReady();
OF_COMPACT void RestorePlacements();
int SaveFurniture(bool updateSecureValue);
int ReloadGarden();

// pickup.cpp
const Item* PickupSoundCell(int x, int z, int layer);
OF_COMPACT bool CreditPickup(Displayed& display);
bool PickupCredit(u8* player, const Item* item);
OF_COMPACT void PickUp(Displayed& display, u8* player, u8 hand = 0);

// placement.cpp
OF_COMPACT bool IsDesign(const Item& item);
OF_COMPACT bool Eligible(const Item& item);
bool WalkStep(int x, int z, int tx, int tz, Center& to);
bool LevelMotion(const Center& from, const Center& to);
OF_COMPACT int PrepareFurniture(Placement& arg, const Item& item);
OF_COMPACT void CommitTops(const Placement& old, int dx, int dz, int turn);
bool ReachedSlide(const Center& pos, const Displayed::Move& move);
__attribute__((section(".text.visit"), noinline)) void FollowVisitSlide(const Displayed& display);

// rendering.cpp
int ManagerCalc(void* manager);
const u8* OwnedActor(void* model);
void SetFurnitureMatrix(void* model, const Matrix34* flat);
void DrawFurnitureScale(void* model, const Center* scale);
OF_COMPACT bool LightingReady(const ModelView& view);

// seating.cpp
OF_COMPACT bool PocketsClosed();
OF_COMPACT u8* DisplayAt(int x, int z, u32 layer);
extern "C" __attribute__((naked)) void BedEntryCall();
extern "C" OF_COMPACT bool OutdoorSeatEntry(u8* actor, u8* contact, u8* chair, u8* chairContact);
extern "C" __attribute__((naked)) void BedFloorCall();
extern "C" bool OutdoorBedFloor(int x, int z, u8* actor);
u8* SeatAt(void* grid, int x, int z, u32 layer);
u8* SwitchAt(void* manager, const Center* point, u32 layer);

// stereo.cpp
u32 StreetAudioReserve();
bool BeginMusic();
OF_COMPACT bool EnsureOutdoorMusic();
OF_COMPACT bool OutdoorStereoStage(u32 stage);
bool MusicAvailable();
bool EndMusic();
void ResetOutdoorStereo();
OF_COMPACT Displayed* MenuSpeaker();
OF_COMPACT StereoState* SpeakerState(Displayed& display);
OF_COMPACT bool EnsureSpeakerState(Displayed& display);
OF_COMPACT StereoState& CurrentStereo();
void* StereoItems(u32 stage);
extern "C" void* OutdoorStereoActorItems(u32 stage, u8* actor);
void* StereoResident(u32 stage);
bool StereoHouse(u32 kind, u32 stage);
SongRecord* SelectedSong(u32 stage);
int SelectableStereoPower(u8* actor);
int StoppableStereoPower(u8* actor);
OF_COMPACT bool ApplyTrack(u8* actor, u32 state, u32 lo, u32 hi, const Item* song,
                           const Item* next);
bool PlayOutdoorSelection(u8* actor, u32 state, u32 lo, u32 hi, const Item* song, const Item* next,
                          u32 flags);
OF_COMPACT __attribute__((noinline)) bool PlayOutdoorSelectionImpl(u8* actor, u32 state, u32 lo,
                                                                   u32 hi, const Item* song,
                                                                   const Item* next, u32 flags);
void EjectSong(u32 resident, u32 stage, const Item* item);
OF_COMPACT __attribute__((noinline)) void EjectSongImpl(u32 resident, u32 stage, const Item* item);
extern "C" bool OutdoorStereoRoom(u32 stage, u8* actor);
void SetSpeakerGain(void* obj, float gain);
const Center* SpeakerPosition(u8* actor);
void SpatialStereo(void* obj, const Center* world, float frame);
void PlaySpatialMusic(void* obj, u32 fromStart, u32 elapsed);

// stream_cache.cpp
OF_COMPACT bool Distant(const Displayed& display);
OF_COMPACT bool PreviewLow(const Displayed& display);
OF_COMPACT ModelView* LookupView(const Displayed& display, bool returnLod = false);
OF_COMPACT bool ReadyView(const Displayed& display);
OF_COMPACT void* ModelMemory(u32 bytes);
OF_COMPACT void PinView(Displayed& display);
OF_COMPACT bool EvictUnused(const u8* area, u32 bytes = 0, void* parent = nullptr);
OF_COMPACT u32 InitialModelBytes(const char* name);
OF_COMPACT bool NeedsPreview(const Displayed& display);
OF_COMPACT bool StartResource(Displayed& display, bool demand, bool urgent = false);
OF_COMPACT u32 TrimPreview(u8* heap, u32 bytes, void* parent);
OF_COMPACT Visual* CopyPreview(ModelView& modelView, const Displayed& display);
OF_COMPACT bool AttachView(ModelView& modelView, Displayed& d);
OF_COMPACT void StreamViews(const PreviewQueue& queue, Displayed* preload = nullptr);

// stream_models.cpp
u8* Relative(u8* field);
u8* ModelData(u8* raw);
bool SnapCorner(LodCorner& out, const u8* src);
OF_COMPACT bool Collapsed(const LodCorner& a, const LodCorner& b, const LodCorner& c);
void ExpandCorner(u8* out, const LodCorner& c);
OF_COMPACT u32 ReadIndex(u8* p, unsigned width);
OF_COMPACT u8* PackRun(u8* out, u8* src, u32 size);
OF_COMPACT u32 ReduceShape(u32* idx, u32* vb, void* heap, u32 bones, const LodChannels& channels,
                           u16& packedVertices);
OF_COMPACT void Simplify(u8* loader, ModelView& view);
void BindPreview(u8* loader, void* alloc, void* lighting, bool shaders);
OF_COMPACT void FreeCopyHeap(u8* heap);
OF_COMPACT __attribute__((noinline)) void EndPreviewImpl(u8* model);
void EndPreview(u8* model);
OF_COMPACT bool Live(const Displayed& display);
u8* Node(Visual& visual);
OF_COMPACT bool Snapshot(Visual& target, u8* source);
OF_COMPACT bool Submitted(const u8* model);
OF_COMPACT __attribute__((noinline)) void DrawPreviewImpl(u8* model, int scene);
void DrawPreview(u8* model, int scene);

// streaming.cpp
OF_COMPACT Displayed* Owner(const u8* actor);
const u8* ShownArea();
bool UpdateTravel(const u8* player);
OF_COMPACT u16 ViewRank(Displayed& display, int px, int pz, int fx, int fz, const u8* area);
OF_COMPACT void StreamDisplays();

// table_motion.cpp
s16 FollowTable(Center& pos, const Displayed& top, bool live = false);
OF_COMPACT int CornerPivot(const Placement& placement);
OF_COMPACT void CarryPose(Placement& placement, const Placement& base, int dx, int dz, int turn);
OF_COMPACT bool CarriedBy(const Displayed& top, const Displayed& base);
OF_COMPACT bool CanCarry(const Displayed& base, int dx, int dz, int turn = 0);

// tabletop.cpp
OF_COMPACT unsigned SurfaceKind(const Item& item);
OF_COMPACT Displayed* Support(int x, int z);
float SurfaceHeight(int x, int z);
OF_COMPACT bool FitsSurface(const Placement& placement);
OF_COMPACT bool LoadedTable(const Displayed& base);
bool SurfaceManager(void* mgr);
bool SurfaceStage();
OF_COMPACT bool ReachAcross(int x, int z, int px, int pz);
int SurfaceCheck(Placement* out, int x, int z, u8 yaw, const Item* item, u8 layer, int px, int pz,
                 u32 dir, u32 step);
int SearchSurface(void* out, int x, int z, u8 layer, const Center* pos, u16 yaw, u32 step,
                  u8 mode);
OF_COMPACT __attribute__((noinline)) bool FindSurface(SurfaceQuery& q, const u8* player);
bool DropSurfaceStage(u32 kind, u32 stage);
bool DropSurfaceUnit(int x, int z);

// television.cpp
void DeleteTvBuffer(void* buffer);
u8* OutdoorTvResource(u8* manager);
bool EnsureTvAudio();
bool AllocateTvResource(void* allocator, u32 size, void* parent, const void* name, u32 direction,
                        bool lock);
// A completed resource and a new async read can progress together.
// Keep only the best candidate for each in the existing placement pass.
struct PreviewQueue {
    Displayed *ready{}, *load{}, *urgent{};
    OF_COMPACT void Consider(Displayed& display) {
        if (display.rank == outside || display.previewRetry || display.previewRejected)
            return;
        if (ready && load && display.priority >= ready->priority &&
            display.priority >= load->priority)
            return;
        if (ReadyView(display) && display.visual->resource->low == PreviewLow(display))
            return;
        auto* modelView = LookupView(display);
        auto*& best = modelView ? ready : load;
        if (best && best->priority <= display.priority)
            return;
        if (modelView ? (modelView->proc[14] == 1 && !modelView->proc[15])
                      : PreviewName(display.placed.item) != nullptr)
            best = &display;
    }
};
} // namespace furniture
