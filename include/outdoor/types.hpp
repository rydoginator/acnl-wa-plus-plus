#pragma once
// Keep internal helpers compact in the fixed stock RX window.
// Branch gateways and all native hook targets retain their ARM ABI.
// Keep the original externally visible callbacks and data through LTO.
#define OF_EXPORT __attribute__((used))
#define OF_COMPACT __attribute__((target("thumb")))
#include "native.hpp"
#include "outdoor.hpp"
#include "native_placements.hpp"
#include "trampoline_table.hpp"

namespace furniture {
using namespace of_support;
struct Signature {
    int displacement;
    bool thumb;
    u8 bytes[32]{};
    unsigned length;
    template <unsigned N>
    constexpr Signature(int d, bool t, const u8 (&b)[N]) : displacement(d), thumb(t), length(N) {
        static_assert(N <= 32);
        for (unsigned i = 0; i < N; ++i)
            bytes[i] = b[i];
    }
};
#include "static_profile.inc"
// Already materialized by the stock linker. Do not reserve a second table.
inline constexpr auto& sites = staticSites;

struct Command {
    u16 kind, count;
    const void* data;
};
struct StageInfo {
    u16 count;
    const Command* commands;
    const void* field;
    const void* entrances;
    struct Modules {
        const char* const* names;
        u16 count;
    };
    const Modules* modules;
};
struct Entry {
    u16 process;
    u32 arg;
};
struct alignas(4) Placement {
    Item item;
    u8 x, z, rotation, layer, type, pad[3];
};
static_assert(sizeof(Command) == 8 && sizeof(StageInfo) == 20 && sizeof(Entry) == 8);
static_assert(sizeof(Placement) == 12 && offsetof(Placement, type) == 8);

enum class Status { Idle, Loading, Unavailable, Ready, Busy, Refused, Created };
// StartInitialize reads the creation argument through Process + 8. Keep it
// alive across asynchronous process initialization and stage disposal.
struct Center {
    float x, y, z;
};
constexpr unsigned titleTown = 0x5e;
struct alignas(8) SongRecord {
    u32 startLow{}, startHigh{};
    u8 song{0xff}, next{0xff}, lists[16];
};

struct StereoItemFields {
    u8 prefix[0x2fa];
    Item current, next;
};
static_assert(offsetof(StereoItemFields, current) == 0x2fa &&
              offsetof(StereoItemFields, next) == 0x2fe);
struct StereoState {
    SongRecord track{};
    StereoItemFields items{};
    StereoState() {
        of_std::memset(track.lists, 0xff, sizeof(track.lists));
        items.current = items.next = Item(0x7ffe);
    }
};
struct Visual;
struct Displayed {
    of_support::PoolPtr<StereoState, 256> stereo;
    u64 songStart{};
    Placement argument{}, placed{};
    unsigned recordSlot{storage::NoSlot};
    u8* actor{};
    bool retiring{}, removed{}, anchored{}, firstAppearance{true}, soundQueued{};
    u8 gyroidLoadDelay{};
    u8 power{}, song{}; // Unknown/off/on and one-based track index.
    bool restorePower{}, chairSitQueued{}, stereoMenuTarget{}, switchConsumed{}, releaseArmed{};
    u8 coldFrames{};
    u16 rank{}; // distance to the closest covered tile, with a facing bonus
    // Only an accepted local state 3/4/5 can arm a placement change.
    struct Move {
        float x, z;
        s8 dx, dz;
        u8 turn, rotation;
    } move{};
    // Value-initialized with the placement. Keep the physical rank
    // separate from the scheduling order so LOD and reach never shift.
    bool previewRejected : 1, ranked : 1, handoff : 1;
    bool talkRequested : 1, visitorPower : 1, pressureLod : 1, retryWide : 1, wakeTap : 1;
    u8 previewRetry{};
    u16 priority{};
    Visual* visual{};
    Displayed* tileNext{};
};
extern of_support::StableList<Displayed, storage::Capacity + 48> displays;
static_assert(decltype(displays)::nodeBytes == 96 && offsetof(Displayed, actor) == 44 &&
              offsetof(Displayed, power) == 54 && offsetof(Displayed, placed) == 28);
constexpr unsigned acreLimit = 64;  // Count pieces, even if they're off screen.
// Leave 96 KiB free from the measured contiguous space after the first bank.
constexpr unsigned modelBudget = 1 + (345600 - 98304) / (96000 + 2944);
// Per-scene counters. Sample contiguous heap headroom on the game thread.
struct StreamStats {
    u32 ticks, live, warm, pending, created, destroyed, hits, misses, reused, requests, stageFree,
        structureFree;
    u32 evictions;
};
struct StreamCache {
    Displayed* actors[16];

    u32 lastView;
};
// Actor destruction invalidates pointer lookups, not player motion.
struct Travel {
    float x, z;
    int dx, dz;
};
constexpr u8 retention = 60, retryTicks = 16;

using GetInfo = const StageInfo* (*)(u8);
using RunCommands = bool (*)(const StageInfo*, const void*, bool*);
using GetField = void* (*)();
using StageCapacity = u32 (*)(u32);

template <class Function> Function At(Site site) {
    return reinterpret_cast<Function>(sites[site]);
}

// Dispatch via the original entry for the selected executable profile.
template <Site site, class Result, class... Args> Result OriginalEntry(Args... args) {
    using Function = Result (*)(Args...);
    return reinterpret_cast<Function>(of_trampoline::Original(sites[site]))(args...);
}
#define OF_ORIGINAL(site, result, ...) OriginalEntry<site, result>(__VA_ARGS__)

// The USA loader takes the CRO image and its size, writable workspace and
// size, then three loader options. Keep stack arguments in their original order.
using LoadCro = u32 (*)(const u32*, u32, void*, u32, u32, u32, u32);
using UnloadCro = s32 (*)(u32);

// DLLHeap can run out of writable space on town entry. Each module has a
// separate buffer for its data and BSS for the lifetime of its SDK handle.
// USA 0x34CC8C rounds .data to eight bytes before appending .bss.
constexpr u32 WorkspaceSize(u32 data, u32 bss) {
    return ((data + 7u) & ~7u) + bss;
}
// The RO service cannot relocate writable data in the stock IPS alias.
constexpr u8* ftrWorkspace = nullptr;
constexpr u8* indoorWorkspace = nullptr;
enum class IndoorLoad { Requested, FileRead, NoImageSpace, SizeMismatch, Busy, Rejected, Loaded };
// Ftr (48000), Indoor (8F000), action bank (42400), alignment and workspaces.
constexpr u32 visitHeapBytes = 0x130000;
constexpr u32 smallVisitBytes = 0x98000;
extern u32 netHeapSlot;
struct NativeBuffer {
    u8* buffer{};
    void* parent{};
    OF_COMPACT bool allocate(u32 size) {
        // Use the same NoDevice arena as the Indoor image. Check the native
        // heap type and both methods before taking ownership of a buffer.
        auto* heap = *reinterpret_cast<void**>(netHeapSlot);
        if (!heap)
            return false;
        const auto* vt = *reinterpret_cast<const u32* const*>(heap);
        if (!vt || vt[6] != sites[expAllocate] || vt[7] != sites[expFree] ||
            At<u32 (*)(void*, int)>(maxHeapAllocation)(heap, 8) < size)
            return false;
        auto* mem = At<u8* (*)(void*, u32, int)>(expAllocate)(heap, size, 8);
        if (!mem)
            return false;
        const u32 addr = reinterpret_cast<u32>(mem);
        if ((addr & 7) || addr < 0x08000000 || addr > 0x0e000000 - size) {
            At<void (*)(void*, void*)>(expFree)(heap, mem);
            return false;
        }
        parent = heap;
        buffer = mem;
        return true;
    }
    OF_COMPACT void release() {
        if (buffer)
            At<void (*)(void*, void*)>(expFree)(parent, buffer);
        parent = nullptr;
        buffer = nullptr;
    }
};
using StereoPool = decltype(Displayed::stereo);
extern "C" bool ofNew3DS();
extern "C" u8 __payload_bss_end[];
// GardenSound 0x897 contains the 0xC1240-byte gyroid wave archive.
// Allow room for the complete archive and the other active sequences.
constexpr u32 voiceBytes = 0x140000;
constexpr u32 standardExtension = voiceBytes + 0x1c0000;
// One larger tier for extended-memory sessions. Keep the same sound
// prefix and native tag/bank counts. The rest is the shared model heap.
constexpr u32 expandedExtension = 0x800000;
struct ModuleWorkspace {
    const char* name;
    u32 nameOffset, fileSize, dataSize, bssSize;
    u8* buffer;
    of_std::atomic<u32> owner;
    NativeBuffer memory{};
    OF_COMPACT bool allocate(u32 size) {
        if (!memory.allocate(size))
            return false;
        buffer = memory.buffer;
        return true;
    }
    OF_COMPACT void release() {
        memory.release();
        buffer = nullptr;
    }
};

using ActorMessage = void (*)(u8*, u32, u32);
struct ChestModule {
    u32 handle{};
    ActorMessage message{};
    bool (*changeTalkState)(u8*, u32){};
};

inline constexpr u32 blockedCalls[]{OF_blocked0, OF_blocked1, OF_blocked2, OF_blocked3};
inline constexpr u32 callbacks[][3] = {
    {OF_grab0, OF_grab1, OF_grab2},    {OF_grab3, OF_grab4, OF_grab5},
    {OF_grab6, OF_grab7, OF_grab8},    {OF_grab9, OF_grab10, OF_grab11},
    {OF_grab12, OF_grab13, OF_grab14}, {OF_grab15, OF_grab16, OF_grab17},
    {OF_grab18, OF_grab19, OF_grab20}, {OF_grab21, OF_grab22, OF_grab23}};
extern "C" void BlockedRoomCaller();
extern "C" void FurnitureMotionFloor();
using MusicStage = bool (*)();
extern "C" void GyroidRoomCaller();

struct GyroidModule {
    u32 handle{}, thunk{}, update{}, start{}, prepare{};
};

// The file reader runs asynchronously during stage preparation. Input
// and title callbacks also write status, so it cannot own module routing.
enum class ModulePlan : u8 { Native, Injected, Spare };

// The local hold clip can run without ModuleIndoor on small systems.
enum VisitGrip : u8 { Released, Holding, Tilted };
extern "C" void StereoActorItems();
using EjectCleanup = void (*)(u32, u32, const Item*);

extern "C" void StereoPowerRoom();

// Stage resource requests retain their heap at +0xCC. The destructor at
// 0x139714 frees the image (+0xD0) through that same heap after CRO unload.
struct StagePath {
    const void* vtable;
    const char* name;
};
using ReadStageFile = bool (*)(void*, const StagePath*, void*, int);

using SceneAnims = bool (*)(u8*, void*);
using BankLoad = bool (*)(u8*, void*, u32);

struct AudioFile {
    u32 size, offset;
    const char* external;
};
struct WaveInfo {
    u32 file, count;
    bool individual;
};
using ReadAudioFile = bool (*)(void*, u32, AudioFile*, int);
using ReadWaveInfo = bool (*)(void*, u32, WaveInfo*);
struct SoundRequest {
    alignas(4) u8 native[0x18];
};
inline constexpr u32 soundIds[] = {0x010007da, 0x01000963, 0x0100084d, 0x0100084f};
constexpr unsigned movementSoundCount = sizeof(soundIds) / sizeof(soundIds[0]);
constexpr u32 plantSound = 0x0100062e; // SE_OBJ_PLANT_CMN_GROW
constexpr u16 froggyChair = 0x2bc6;
constexpr u32 chairSitSound = 0x01000847, chairStandSound = 0x01000848;
constexpr u32 smallSoundBytes = 0x80000;
using TvAllocator = bool (*)(void*, u32, void*, const void*, u32, bool);

// The manager owns the child heaps. The extra root stays registered across
// stage changes, just like the game's NoDevice root, and contains no CRO data.
struct HeapList {
    int count, capacity;
    void** entries;
};
constexpr u32 bankBytes = 0x19000; // model bank, two 1000-byte VRAM control heaps and alignment
constexpr u32 legacyTownBanks = 8, actorBytes = 0xb80, actorSlack = 3;
constexpr u32 previewTags = 32, previewWorkspace = 0x16800, previewOverhead = 0x800;
constexpr u32 tvReserve = 0xa0000;
// Each bank holds one model and two VRAM control heaps.
// Each allocation has a 16-byte ExpHeap header.
// Each preview needs a descriptor, a child, and alignment. The extra
// first-fit margin is a single allocation guard, not a per-tag charge.
constexpr u32 rootBankBytes = 0x17700 + 2 * 1000 + 3 * 16;
constexpr u32 previewReserve =
    previewTags * (previewWorkspace + 128 + 2 * 16 + 128) + previewOverhead;

// Each resource owns one GeneralObj with an asynchronous loader, an
// allocator and a primary model. Additional placements own independent
// native skeletal models referring to that same immutable CGFX.
struct ModelView;
struct Visual {
    ModelView* resource;
    Displayed* owner;
    Visual* next;
    u32 model[3];
    Center center;
    u8 x, z, rotation;
    bool placed, drawn, actorSubmitted;
};
// The allocator address is retained by the skeletal model. Keep it
// alive until the model finalizer runs, even for later duplicates.
struct PreviewAllocator {
    u32 methods;
    u8* heap;
};
struct PreviewCopy : Visual {
    PreviewAllocator allocator;
};
struct ModelView {
    ModelView* next;
    u32 heapSize;
    u8* proc;
    void* parent;
    Item key;
    char path[48];
    u8 idle, power;
    bool stopping, lightingChecked, low, pinned;
    u16 priority; // Best dependent placement, in existing alignment padding.
    Visual first;
    // Even a file consisting entirely of U8 triangles fits 16-bit counts.
    u16 reduced, packedVertices;
    u32 reclaimed; // Bytes actually returned to the loader heap.
};
static_assert(offsetof(ModelView, first) == 76 && offsetof(ModelView, reduced) == 120 &&
              offsetof(ModelView, packedVertices) == 122 && sizeof(ModelView) == 128);
static_assert(offsetof(Visual, drawn) == 40 && offsetof(Displayed, visual) == 80 &&
              decltype(displays)::nodeBytes == 96);
extern ModelView* resources[16];
// One recent measurement per hash bucket. Collisions only discard a
// size hint, never a resource or a placement.
struct PreviewSize {
    Item key;
    u8 power;
    bool low;
    u16 words;
};
// Keep the stock town's individual-wave budget, but commit its second
// half only if the first native heap has rolled back a failed request.
// Both heaps and all registered waves survive until the native unload.
constexpr u32 townAudioPage = smallSoundBytes / 2;

using AudioUpdate = void (*)(void*, const Center*, float);

struct Footprint {
    u8 shape, rotation;
};
// USA 1.5 unitCount reports 1, 2, 4, 6 or 9 cells. Shape 4 is centered.
constexpr unsigned maxFootprintUnits = 9;

using LocalPlayer = u8* (*)(u32, bool);

// A wide object counts once in each 16x16 acre its native tiles occupy.
struct Acres {
    int ids[maxFootprintUnits]{};
    unsigned size{};
    bool contains(int id) const {
        return of_std::find(ids, ids + size, id) != ids + size;
    }
};

using TileLookup = u8* (*)(void*, int, int, u32);

struct StepAside {
    u8* player;
    Center start, end;
};

using SearchPlace = int (*)(Placement*, const Item*, u32);

// SearchFtr supplies the exact five indoor targets for the player's
// 16-sector angle. Its result buffer doubles as the scoped query token.
struct SurfaceQuery {
    u32 native[8];
    Displayed* hit;
    u8 hand;
};
// Source setting for loose tabletop icons only. Furniture uses its own yaw.
constexpr bool rotateLooseIcons = false;
inline u16 LooseYaw(const Placement& placement, s16 turnDelta = 0) {
    return rotateLooseIcons ? u16((placement.rotation << 14) + turnDelta) : 0;
}

using WorldLookup = u8* (*)(void*, const Center*, u32);
using GyroidCommand = void (*)(u32, int, int, u32, u32);
using KindTest = bool (*)(u32, u32);
struct GyroidTarget {
    u8* actor{};
    int x{}, z{};
    u32 layer{};
};

// Only reached for a bound lp_m material. The indoor stage predicate
// skips Set outdoors, but Update and the material submission still run.
// Drive the next native fade here without touching the room light registry.
extern "C" void LampColor();

// Ground records are independent of displayed actors. Only watch cells touched
// by a validated native FG request. The queue can finish several frames later.
struct GroundWatch {
    u8 x, z;
    u16 frames;
    Item before;
};
struct FlowerTurn {
    u8 x, z, ticks;
    s8 direction;
};
extern "C" bool FlowerModelsEnabled();
using FieldMatrix = void (*)(u8*, bool, float);
extern "C" void CampShift();

struct Matrix34 {
    float rows[3][4];
};
struct Angles {
    s16 x, y, z;
};
using SetMatrix = void (*)(void*, const Matrix34*);
using MakeOutdoorMatrix = void (*)(Matrix34*, const Center*, const Angles*);
using SetScale = void (*)(void*, const Center*);

using ActionGate = bool (*)(u32);
using PocketItem = const Item* (*)(u32, u32);
using PocketLock = u32 (*)(u32, u32);
using MenuReturn = u32 (*)(u32, u32, u32);
using Display = u32 (*)(u32, const Item*);

using CreateActor = void* (*)(const Placement*);
using DebitSlot = u32 (*)(u32, u32, const Item*, u32, u32);
using PlayerAction = bool (*)(u8*, bool);
using Gate = bool (*)();
// Called on successful module unload or on a fresh command list when the
// native loader retained the module. Never free engine-owned actors here.
// The persistent records belong to storage, independently of these nodes.
// Packet 0 is a return-only handler on stock USA 1.5. Guests opt in
// with a unicast request. The wire format contains no pointers or save data
// beyond the active placement records for the requested outdoor stage.
constexpr u32 VisitVersion = 0x0146564f;
constexpr unsigned PageRows = 16;
struct VisitHeader {
    u32 version, epoch;
    u16 cursor, next;
    u8 stage, count, kind, reserved;
};
struct VisitPage {
    VisitHeader header;
    storage::Record rows[PageRows];
};
static_assert(sizeof(VisitHeader) == 16 && sizeof(VisitPage) == 144);
// Packet 0 carries a bounded set of changed rows. Only the host sends
// tracks. A visitor can request one switch change on an existing device.
constexpr u8 PowerUpdate = 5, SwitchRequest = 6;
extern "C" void FurnitureVisitMessage();
// The room grid can return the child itself outdoors. ModuleFtr's
// draw predicate recursively visits the parent at +60C without a guard.
extern "C" void TableParent();
extern "C" void TableRegister();
using Destroy = void (*)(u32, u8*);
// 59ECA4 tests normal foreground items against BsField's current
// trapezoid. Reuse the same bounds, including the row-dependent taper.
constexpr u16 modelOnly = 8192, outside = 0xffff;
// Same squared-distance bands for actor residency and pressure previews.
constexpr unsigned nearScore = 4 * 6 * 6, warmScore = 4 * 7 * 7;
// The indoor initializer seeds both power bytes before configuring the model.
using SetupActor = void (*)(u8*, u32, u32, u32, u32);
// The file is still private and unbound here. Keep DATA (materials,
// animation, mesh order and transforms) in place and compact only IMAG.
// A vertex with a rigid palette index is in that bone's local frame.
// Only corners in the same cell AND frame can collapse together.
// Match the native U8 palette and signed byte position layout. One
// quantization per vertex, even when many triangles share the corner.
struct LodCorner {
    s8 xyz[3];
    u8 bone;
};
constexpr float lodCell = 4.f;
// Native compact interleave (e.g. int_hnw_bachinL) is UV float2,
// signed byte XYZ, signed byte normal, optional joint, then padding.
// Keep the slot order synchronized with the descriptors before binding.
struct LodChannels {
    u32 *pos, *uv, *normal, *joint;
    OF_COMPACT bool CanPack(const u32* vb) const {
        if (*vb != 0x40000002 || !uv || *pos != 0x40000001 || *uv != *pos || uv == pos ||
            uv[1] != 4 || uv[9] != 0x1406 || uv[10] != 2 || uv[11] != 0x3f800000 || uv[12] != 12)
            return false;
        if (!normal)
            return !joint && vb[10] == 2 && vb[9] == 20;
        return vb[9] == 24 && vb[10] == (joint ? 4u : 3u) && *normal == *pos && normal[1] == 1 &&
               normal[9] == 0x1400 && normal[10] == 3 && normal[12] == 20 &&
               (!joint || *joint == *pos);
    }
    OF_COMPACT void Pack() const {
        pos[1] = 4;
        pos[10] = 2;
        uv[1] = 0;
        uv[9] = 0x1400;
        uv[10] = 3;
        uv[11] = __builtin_bit_cast(u32, lodCell);
        uv[12] = 8;
        if (normal)
            normal[12] = 11;
        if (joint)
            joint[12] = 14;
    }
};
// Keep the existing async load budget for unknown files. The file
// starts at a 128-byte boundary, so a reload at a different heap base
// can shift the archive and everything after it by at most 127 bytes.
constexpr u32 gyroidWorkspace = 0xb000;

using StageTest = bool (*)(u32, u32);

using SelectContact = u8* (*)(u32);

// Match the AcFtr validator's live world-space tiles. A placement record
// can still describe the previous pose during consecutive grips.
struct MotionTiles {
    u32 count;
    Center center;
    u32 flags;
    struct {
        int x, z;
    } cells[maxFootprintUnits];
    u8 extra[124];
    bool contains(int x, int z) const {
        for (unsigned i = 0; i < count; ++i)
            if (cells[i].x == x && cells[i].z == z)
                return true;
        return false;
    }
};
static_assert(sizeof(MotionTiles) == 216);

using AppearReady = bool (*)(const u8*);
using SlideSound = u32 (*)(const u8*);

using SetActorState = bool (*)(u8*, u32);

extern "C" void FurnitureSpeakerRequest();
extern "C" void FurnitureSpeakerRelease();
extern "C" void FurnitureShopForeground();
extern "C" void FurnitureRemovalShop();

using StartAction = bool (*)(u8*, u32, const void*, u32);

// Latch the original target at the native A action. A flower has no
// furniture grab state to keep the walking controller facing the target.
struct FlowerTarget {
    int x, z;
    unsigned face;
};
constexpr u32 FlowerTurned = 1u << 31;

// Only substitute the local walking vector. The shared controller and the
// native action buttons remain untouched, including Y pickup and tool use.
extern "C" void FlowerStick();
constexpr u32 displayAction = 0x40;

struct PocketRow {
    u8 active, pad[3];
    u32 zero, context, label, arg0, arg1, action;
    u8 style, reserved[3];
};
static_assert(sizeof(PocketRow) == 32);

extern "C" void FurnitureContactStage();
extern "C" void FurnitureMotionGate();
extern "C" void FurnitureTurnGate();
extern "C" void FurnitureTurnSound();
extern "C" void FurnitureAppendPocketRow();
extern "C" void OF_AppendPocketInline();
extern "C" void FurniturePocketAction();
extern "C" void FurnitureDesignRows();

extern "C" void FurnitureWriteCell();
extern "C" int PocketGround(const Item*);

struct InteractionCall {
    Site site;
    u32 callback;
    Hook hook;
};
} // namespace furniture
