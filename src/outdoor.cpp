// Keep internal helpers compact in the fixed stock RX window.
// Branch gateways and all native hook targets retain their ARM ABI.
#define OF_COMPACT __attribute__((target("thumb")))
#include "native.hpp"
#include "outdoor.hpp"
#include "native_placements.hpp"
#include "trampoline_table.hpp"

namespace furniture {
namespace {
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
constexpr auto& sites = staticSites;
Hook menuReturnHook, placeSearchHook, placeFactoryHook, debitHook, playerActionHook, pushGateHook;
Hook furnitureMessageHook, displayStateHook;
Hook destroyHook, actionProbeHook, deviceAddressHook, uiHeapHook, actionCommitHook, gripPermissionHook;
Hook appearSoundHook, slideSoundHook, pullSoundHook, turnSoundHook, turnGateHook, pickupCreditHook;
Hook motionGateHook, grabStageHook, contactStageHook;
Hook modelMatrixHook, drawScaleHook;
Hook pocketRowsHook, pocketActionHook;
Hook sceneAnimHook, sceneReleaseHook, audioFileHook, audioStreamHook, waveInfoHook;
Hook commitHook, inputHook, itemTableHook;
Hook gardenReloadHook;
Hook stageFileHook, moduleHook, buildHook, scanHook, calcHook, loadHook, unloadHook, capacityHook;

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
of_std::atomic<Status> status{Status::Idle};
// StartInitialize reads the creation argument through Process + 8. Keep it
// alive across asynchronous process initialization and stage disposal.
struct Center {
    float x, y, z;
};
void ModelCenter(Center& pos, const Placement& placement);
bool restored{}, storageReady{};
u32 pendingMenu{};
u8 bankWait{};
bool designSlot{};
constexpr unsigned titleTown = 0x5e;
unsigned managedStage = 165;
bool managedScene = false; // game thread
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
of_support::StableList<Displayed, storage::Capacity + 48> displays;
static_assert(decltype(displays)::nodeBytes == 96 && offsetof(Displayed, actor) == 44 &&
              offsetof(Displayed, power) == 54 && offsetof(Displayed, placed) == 28);
Displayed* placing{};
Displayed* held{};
Center gripOrigin{};
Displayed* pendingTap{};
unsigned tapFrames{};
Displayed* picking{};
u8* pickupPlayer{};
bool pickupCredited{};
Placement pendingLoose{};
u32 managerBanks{}, actorBlocks{};
constexpr unsigned acreLimit = 64;  // Count pieces, even if they're off screen.
// Leave 96 KiB free from the measured contiguous space after the first bank.
constexpr unsigned modelBudget = 1 + (345600 - 98304) / (96000 + 2944);
// Per-scene counters. Sample contiguous heap headroom on the game thread.
struct StreamStats {
    u32 ticks, live, warm, pending, created, destroyed, hits, misses, reused, requests, stageFree,
        structureFree;
    u32 evictions;
};
StreamStats streamStats{};
struct StreamCache {
    Displayed* actors[16];

    u32 lastView;
};
StreamCache cache{};
// Actor destruction invalidates pointer lookups, not player motion.
struct Travel {
    float x, z;
    int dx, dz;
};
Travel travel{};
constexpr u8 retention = 60, retryTicks = 16;
OF_COMPACT Displayed* Owner(const u8* actor) {
    if (!managedScene || !actor)
        return nullptr;
    const auto* argument = *reinterpret_cast<const Placement* const*>(actor + 8);
    auto& hit = cache.actors[(reinterpret_cast<u32>(actor) >> 7) & 15];
    if (hit && hit->actor == actor && &hit->argument == argument) {
        ++streamStats.hits;
        return hit;
    }
    ++streamStats.misses;
    auto* start = reinterpret_cast<void*>(u32(argument) - offsetof(Displayed, argument));
    if (auto* display = displays.fromStart(start); display && display->actor == actor)
        return hit = display;
    return nullptr;
}

Item selectedItem{};

using GetInfo = const StageInfo* (*)(u8);
using RunCommands = bool (*)(const StageInfo*, const void*, bool*);
using GetField = void* (*)();
RunCommands runCommands{};
GetField getField{};
using StageCapacity = u32 (*)(u32);
StageCapacity stageCapacity{};

// StartInitialize uses this one result for both its actor pool and model banks.
// Other field objects share the town capacity table, so keep their calls native.
template <class Function> Function At(Site site) {
    return reinterpret_cast<Function>(sites[site]);
}
// If two functions look right, we don't know which one to hook.
u32 Unique(const Signature& pattern, u32 start = 0x100000, u32 end = (0x100000 + OF_textSize)) {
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

// Dispatch via the original entry for the selected executable profile.
template <Site site, class Result, class... Args> Result OriginalEntry(Args... args) {
    using Function = Result (*)(Args...);
    return reinterpret_cast<Function>(of_trampoline::Original(sites[site]))(args...);
}
#define OF_ORIGINAL(site, result, ...) OriginalEntry<site, result>(__VA_ARGS__)

// Vapecord's ARM BL hook convention. Bind the original before enabling hooks.
u32 OriginalCall(Site site) {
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

// The USA loader takes the CRO image and its size, writable workspace and
// size, then three loader options. Keep stack arguments in their original order.
using LoadCro = u32 (*)(const u32*, u32, void*, u32, u32, u32, u32);
using UnloadCro = s32 (*)(u32);
LoadCro loadCro{};
UnloadCro unloadCro{};

// DLLHeap can run out of writable space on town entry. Each module has a
// separate buffer for its data and BSS for the lifetime of its SDK handle.
// USA 0x34CC8C rounds .data to eight bytes before appending .bss.
constexpr u32 WorkspaceSize(u32 data, u32 bss) {
    return ((data + 7u) & ~7u) + bss;
}
u32 netHeapSlot{};
// The RO service cannot relocate writable data in the stock IPS alias.
constexpr u8* ftrWorkspace = nullptr;
constexpr u8* indoorWorkspace = nullptr;
enum class IndoorLoad { Requested, FileRead, NoImageSpace, SizeMismatch, Busy, Rejected, Loaded };
of_std::atomic<IndoorLoad> indoorLoad{IndoorLoad::Requested};
// Ftr (48000), Indoor (8F000), action bank (42400), alignment and workspaces.
constexpr u32 visitHeapBytes = 0x130000;
void* visitHeap{};
constexpr u32 smallVisitBytes = 0x98000;
void* systemHeap{};
struct NativeBuffer {
    u8* buffer{};
    void* parent{};
    bool allocate(u32 size) {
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
    void release() {
        if (buffer)
            At<void (*)(void*, void*)>(expFree)(parent, buffer);
        parent = nullptr;
        buffer = nullptr;
    }
};
// The SDK sizes the normal heap from remaining commit at 11CD2C.
// Keep the large actor and stereo pools out of that startup calculation.
// They share the offline NoDevice parent already used by the CRO loader.
NativeBuffer displayMemory{}, stereoMemory{};
using StereoPool = decltype(Displayed::stereo);
extern "C" bool ofNew3DS();
extern "C" u8 __payload_bss_end[];
u8* dedicatedPools{};
u32 visitExtra{};
// GardenSound 0x897 contains the 0xC1240-byte gyroid wave archive.
// Allow room for the complete archive and the other active sequences.
constexpr u32 voiceBytes = 0x140000;
constexpr u32 standardExtension = voiceBytes + 0x1c0000;
// One larger tier for extended-memory sessions. Keep the same sound
// prefix and native tag/bank counts. The rest is the shared model heap.
constexpr u32 expandedExtension = 0x800000;
bool newConsole{};
u32 voiceReservation{};
void* voiceBuffer{};
// Run once after hook installation and before HeapInit. The game subtracts
// committed memory and its fixed linear arena from APPMEMALLOC at 11CD2C.
// N3DS hardware alone does not guarantee an extended application budget.
extern "C" OF_COMPACT void OutdoorReservePools() {
    if (!ofNew3DS())
        return;
    newConsole = true;
    const u32 limit = At<u32 (*)()>(appMemoryLimit)();
    const u32 used = At<u32 (*)()>(appMemoryUsed)();
    ofBoot[18] = limit;
    ofBoot[19] = used;
    constexpr u32 bytes = (decltype(displays)::bytes + StereoPool::bytes + 4095) & ~4095u;
    constexpr u32 normalReserve = 0x3ce000 + 0x40000;
    constexpr u32 nativeReserve = 0x31b8000 + normalReserve;
    if (!used || used >= limit || limit - used < nativeReserve + bytes)
        return;
    const u32 bootBytes = (reinterpret_cast<u32>(__payload_bss_end) - 0xafa000 + 4095) & ~4095u;
    const u32 extra = limit - used >= nativeReserve + bytes + visitHeapBytes ? visitHeapBytes : 0;
    const u32 spare = limit - used - nativeReserve - bytes - extra;
    // After the sound prefix, reserve space for actor banks, shared models and
    // TV audio when the application budget permits. Retry smaller tails
    // if the kernel cannot reserve the whole range at startup.
    const u32 sizes[] = {expandedExtension, standardExtension, voiceBytes + 0xa0000,
                         voiceBytes,        0x80000,           0};
    for (u32 extension : sizes) {
        if (extension > spare)
            continue;
        // Only take the larger tier if the unused normal arena can still
        // accommodate another entire startup and visitor working set.
        if (extension == expandedExtension && spare - extension < normalReserve + extra)
            continue;
        const u32 base = 0x0e000000 - bootBytes - bytes - extension;
        u32 addr = 0;
        if (R_FAILED(svcControlMemory(&addr, base, 0, bytes + extension, 3, MEMPERM_READWRITE)))
            continue;
        if (addr == base) {
            ofBoot[20] = extension;
            if (extension)
                voiceReservation = addr;
            dedicatedPools = reinterpret_cast<u8*>(addr + extension);
            visitExtra = extra;
        } else
            svcControlMemory(&addr, addr, 0, bytes + extension, MEMOP_FREE, MEMPERM_DONTCARE);
        return;
    }
}
OF_COMPACT bool AllocateScenePools(bool visiting, unsigned stage = titleTown) {
    if (dedicatedPools) {
        displays.bind(dedicatedPools);
        StereoPool::bind(dedicatedPools + decltype(displays)::bytes, 256);
        return true;
    }
    if (visiting) {
        // Share the existing visit allocation with a small stereo pool.
        // Preserve the network reserve and at least 64 placement nodes.
        auto* heap = *reinterpret_cast<void**>(netHeapSlot);
        if (!heap)
            return false;
        const u32 free = At<u32 (*)(void*, int)>(maxHeapAllocation)(heap, 8);
        constexpr auto stride = decltype(displays)::nodeBytes;
        // Keep room for the guest's ground records as well as the
        // network reserve. The previous pool left only 0x4000 including
        // allocator overhead, too little for the 0x4000 record array.
        const u32 reserve =
            0x4000 + ((stage == Street || Campground(stage)) ? sizeof(storage::Records) + 128 : 0);
        if (free < reserve + 64 * stride)
            return false;
        constexpr u32 slot = sizeof(StereoPool::Slot);
        const u32 speakers = of_std::min<u32>(16, (free - reserve - 64 * stride) / slot);
        const u32 count =
            of_std::min<u32>((free - reserve - speakers * slot) / stride, storage::Capacity);
        if (!displayMemory.allocate(count * stride + speakers * slot))
            return false;
        displays.bind(displayMemory.buffer, count);
        StereoPool::bind(displayMemory.buffer + count * stride, speakers);
        return true;
    }
    if (!displayMemory.allocate(decltype(displays)::bytes))
        return false;
    unsigned count = 256;
    while (!stereoMemory.allocate(sizeof(StereoPool::Slot) * count)) {
        if (count == 32) {
            displayMemory.release();
            return false;
        }
        count /= 2;
    }
    displays.bind(displayMemory.buffer);
    StereoPool::bind(stereoMemory.buffer, count);
    return true;
}
void ReleaseScenePools() {
    displays.bind(nullptr);
    StereoPool::bind(nullptr, 0);
    stereoMemory.release();
    displayMemory.release();
}
struct ModuleWorkspace {
    const char* name;
    u32 nameOffset, fileSize, dataSize, bssSize;
    u8* buffer;
    of_std::atomic<u32> owner;
    NativeBuffer memory{};
    bool allocate(u32 size) {
        if (!memory.allocate(size))
            return false;
        buffer = memory.buffer;
        return true;
    }
    void release() {
        memory.release();
        buffer = nullptr;
    }
};
ModuleWorkspace workspaces[] = {
    {"ModuleFtr", 0x2c000, 0x48000, 0x80, 0xf34, ftrWorkspace, {0}},
    {"ModuleIndoor", 0x6b000, 0x8f000, 0x5b4, 0x1020, indoorWorkspace, {0}},
};

using ActorMessage = void (*)(u8*, u32, u32);
struct ChestModule {
    u32 handle{};
    ActorMessage message{};
    bool (*changeTalkState)(u8*, u32){};
};
ChestModule chest;

OF_COMPACT void BindChest(u32 handle, u32 codeOffset, u32 codeSize) {
    if (!handle || codeOffset != 0x180 || codeSize != 0x2be80)
        return;
    const u32 start = handle + codeOffset, end = start + codeSize;
    static const Signature dispatch = {0, false, {0x38, 0x40, 0x2d, 0xe9, 0x00, 0x50, 0xa0,
                                                  0xe1, 0x00, 0x00, 0x90, 0xe5, 0x01, 0x40,
                                                  0xa0, 0xe1, 0xf0, 0x30, 0x90, 0xe5, 0x05,
                                                  0x00, 0xa0, 0xe1, 0x33, 0xff, 0x2f, 0xe1}};
    const u32 handler = Unique(dispatch, start, end);
    if (!handler || handler > end - 0xe8)
        return;
    const u32 call = handler + 0xe4;
    const auto* op = reinterpret_cast<const u32*>(call);
    if (op[-2] != 0xe3a01001 || op[-1] != 0xe1a00005 || *op >> 24 != 0xeb)
        return;
    const u32 target = call + 8 + (static_cast<s32>(*op << 8) >> 6);
    if (target < start || target > end - 0x50)
        return;
    const auto* body = reinterpret_cast<const u32*>(target);
    if (body[0] != 0xe92d4070 || body[1] != 0xe351000c || body[0x4c / 4] != 0x15c54835)
        return;
    chest = {handle, reinterpret_cast<ActorMessage>(handler),
             reinterpret_cast<bool (*)(u8*, u32)>(target)};
}

constexpr u32 blockedCalls[]{OF_blocked0, OF_blocked1, OF_blocked2, OF_blocked3};
constexpr u32 callbacks[][3] = {
    {OF_grab0, OF_grab1, OF_grab2},    {OF_grab3, OF_grab4, OF_grab5},
    {OF_grab6, OF_grab7, OF_grab8},    {OF_grab9, OF_grab10, OF_grab11},
    {OF_grab12, OF_grab13, OF_grab14}, {OF_grab15, OF_grab16, OF_grab17},
    {OF_grab18, OF_grab19, OF_grab20}, {OF_grab21, OF_grab22, OF_grab23}};

// The CRS identifies action rows even when regional CRO code moves.
// Check their unlinked instruction windows, masking branch displacements.
OF_COMPACT bool IndoorMatches(const u32* image, u32 end) {
    constexpr u32 pickup[] = {OF_pickup0, OF_pickup1, OF_pickup2};
    u32 hash = 2166136261u;
    for (unsigned i = 0; i < 27; ++i) {
        const u32 pos = i < 24 ? callbacks[i / 3][i % 3] : pickup[i - 24];
        if (pos < 0x180 || pos > end - 32 || (pos & 3))
            return false;
        for (unsigned j = 0; j < 8; ++j) {
            u32 op = image[pos / 4 + j];
            if ((op & 0x0e000000) == 0x0a000000)
                op &= 0xff000000;
            hash = (hash ^ op) * 16777619u;
        }
    }
    return hash == OF_actionHash;
}
extern "C" void BlockedRoomCaller();
Hook blockedEntryHook, motionFloorHook, removalShopHook, shopForegroundHook, speakerRequestHook,
    speakerReleaseHook, fieldGainHook;
extern "C" void FurnitureMotionFloor();
using MusicStage = bool (*)();
MusicStage isMusicStage{};
bool outdoorMusic{};
OF_COMPACT bool EnsureOutdoorMusic();
bool Offline();
bool RenderSession();
OF_COMPACT bool QueueActorSound(u32 sound, bool gyroid = false);
extern "C" void GyroidRoomCaller();

struct GyroidModule {
    u32 handle{}, thunk{}, update{}, start{}, prepare{};
};
GyroidModule gyroidModule;

extern "C" bool OutdoorGyroidRoom(u32 caller, u8* actor) {
    if (caller == gyroidModule.update || caller == gyroidModule.start ||
        caller == gyroidModule.prepare) {
        if (outdoorMusic && managedScene && CurrentStage() == managedStage && Owner(actor) &&
            RenderSession()) {
            // The CRO has just assigned the variant-specific sound ID. Queue it
            // during initialization so loading overlaps the placement animation.
            if (caller == gyroidModule.prepare) {
                const auto* obj = *reinterpret_cast<const u8* const*>(actor + 0x300);
                if (obj)
                    QueueActorSound(*reinterpret_cast<const u32*>(obj + 8 + 0x74), true);
            }
            return true;
        }
    }
    return OF_ORIGINAL(musicPredicate, bool);
}

OF_COMPACT void BindGyroid(u32 handle, u32 offset, u32 size, u32 liveSetter = 0) {
    if (!handle || gyroidModule.handle || offset != 0x180 || size < 0x4000)
        return;
    // AcFtrHaniwa::vf_DC begins with the audio-object null check. All three
    // callers keep the actor in r4 and share one relocated music-stage import.
    static const Signature update = {0, false, {0x70, 0x40, 0x2d, 0xe9, 0x00, 0x40, 0xa0, 0xe1,
                                                0x02, 0x5b, 0x84, 0xe2, 0x02, 0x8b, 0x2d, 0xed,
                                                0x00, 0x03, 0x90, 0xe5, 0x00, 0x00, 0x50, 0xe3}};
    const u32 begin = handle + offset, end = begin + size;
    // The live AcFtrHaniwa state setter immediately precedes vf_DC.
    // Recheck only that signature when the loader linked its imports late.
    const u32 fn = liveSetter ? Unique(update, liveSetter + 0x64, liveSetter + 0x7c)
                              : Unique(update, begin, end);
    if (!fn || fn + 0x7ec >= end)
        return;
    GyroidModule binding{handle, 0, fn + 0x20, fn + 0x3ac, fn + 0x7e8};
    const u32 actionCallers[] = {binding.update, binding.start, binding.prepare};
    for (u32 lr : actionCallers) {
        const auto* call = reinterpret_cast<const u32*>(lr - 4);
        if (call[0] >> 24 != 0xeb || call[1] != 0xe3500000)
            return;
        const u32 target = lr + 4 + (static_cast<s32>(call[0] << 8) >> 6);
        if (target < begin || target > end - 8 || (binding.thunk && binding.thunk != target))
            return;
        binding.thunk = target;
    }
    const auto* stub = reinterpret_cast<const u32*>(binding.thunk);
    if (stub[0] != 0xe51ff004 || stub[1] != (u32)isMusicStage)
        return;
    // The IPS intercepts the permanent predicate. The CRO import remains
    // loader-owned, including when a later module link refreshes its literal.
    gyroidModule = binding;
}

void UnbindGyroid() {
    gyroidModule = {};
}

// The file reader runs asynchronously during stage preparation. Input
// and title callbacks also write status, so it cannot own module routing.
enum class ModulePlan : u8 { Native, Injected, Spare };
ModulePlan modulePlan{};
u32 LoadStageCro(const u32* image, u32 imageSize, void* workspace, u32 size, u32 autoLink,
                 u32 fixLevel, u32 option) {
    const bool augment = size && modulePlan != ModulePlan::Native;
    for (auto& module : workspaces) {
        if (!image || imageSize < module.fileSize || image[0x80 / 4] != 0x304f5243 ||
            image[0x90 / 4] != module.fileSize || image[0x84 / 4] != module.nameOffset ||
            image[0xbc / 4] != module.dataSize || image[0x94 / 4] != module.bssSize ||
            of_std::memcmp(reinterpret_cast<const char*>(image) + module.nameOffset, module.name,
                           of_std::strlen(module.name) + 1))
            continue;
        const bool indoor = &module == &workspaces[1];
        // Fingerprint unlinked RX before the loader applies CRO relocations.
        // Unrecognized native modules stay under the game's sole ownership.
        const u32 offset = image[0xb0 / 4], bytes = image[0xb4 / 4];
        if (offset != 0x180 || bytes != module.nameOffset - offset ||
            !(indoor ? IndoorMatches(image, module.nameOffset)
                     : ModuleTextMatches((u32)image + offset, bytes, OF_ModuleFtrCRC))) {
            if (!augment)
                return loadCro(image, imageSize, workspace, size, autoLink, fixLevel, option);
            if (indoor)
                indoorLoad.store(IndoorLoad::Rejected);
            return 0;
        }
        if (!indoor)
            ofBoot[12] = (u32)image;
        const u32 codeOffset = image[0xb0 / 4], codeSize = image[0xb4 / 4];
        if (!augment) {
            const u32 handle =
                loadCro(image, imageSize, workspace, size, autoLink, fixLevel, option);
            if (!indoor) {
                BindChest(handle, codeOffset, codeSize);
                BindGyroid(handle, codeOffset, codeSize);
            }
            return handle;
        }
        if (!workspace) {
            if (size != WorkspaceSize(module.dataSize, module.bssSize)) {
                if (indoor)
                    indoorLoad.store(IndoorLoad::SizeMismatch);
                return 0;
            }
            u32 free = 0;
            if (!module.owner.compare_exchange_strong(free, 1)) {
                if (indoor)
                    indoorLoad.store(IndoorLoad::Busy);
                return 0;
            }
            if (!module.allocate(size)) {
                if (indoor)
                    indoorLoad.store(IndoorLoad::NoImageSpace);
                module.owner.store(0);
                return 0;
            }
        }
        const u32 handle = loadCro(image, imageSize, workspace ? workspace : module.buffer, size,
                                   autoLink, fixLevel, option);
        if (!workspace) {
            if (!handle)
                module.release();
            module.owner.store(handle);
        }
        if (!indoor)
            ofBoot[15] = handle;
        if (!indoor)
            BindChest(handle, codeOffset, codeSize);
        if (!indoor && handle)
            BindGyroid(handle, codeOffset, codeSize);
        if (indoor)
            indoorLoad.store(handle ? IndoorLoad::Loaded : IndoorLoad::Rejected);
        return handle;
    }
    return !augment || workspace
               ? loadCro(image, imageSize, workspace, size, autoLink, fixLevel, option)
               : 0;
}

OF_COMPACT void ForgetOutdoorScene();
s32 UnloadStageCro(u32 handle) {
    const bool furnitureModule =
        handle > 1 && (handle == chest.handle || handle == gyroidModule.handle ||
                       handle == workspaces[0].owner.load());
    const auto gyroidBinding = gyroidModule;
    if (handle && gyroidBinding.handle == handle)
        UnbindGyroid();
    const auto previous = chest;
    if (chest.handle == handle)
        chest = {};
    const s32 result = unloadCro(handle);
    if (result < 0 && handle && gyroidBinding.handle == handle) {
        gyroidModule = gyroidBinding;
    }
    if (result < 0 && previous.handle == handle)
        chest = previous;
    if (result >= 0 && handle > 1) {
        // Native scene teardown has finished. Do not call back into an
        // unloaded CRO or retain its actors while the next stage is built.
        if (furnitureModule && managedScene)
            ForgetOutdoorScene();
        for (auto& module : workspaces) {
            u32 expected = handle;
            // Keep the reservation until RO has unlinked the module and
            // the native allocation is returned to its original heap.
            if (module.owner.compare_exchange_strong(expected, 1)) {
                module.release();
                module.owner.store(0);
            }
        }
    }
    return result;
}

bool Offline() {
    // Both wrappers use the same permanent singleton. Scene transitions may clear it.
    u32 slot, manager;
    return Process::Read32(sites[netType] + 20, slot) && Process::Read32(slot, manager) &&
           manager && At<unsigned (*)()>(netType)() == 0 && !At<bool (*)()>(multiPlayer)();
}

OF_COMPACT bool FriendVisit() {
    u32 slot, manager;
    if (!Process::Read32(sites[netType] + 20, slot) || !Process::Read32(slot, manager) || !manager)
        return false;
    const unsigned type = At<unsigned (*)()>(netType)();
    // CreateSession assigns player 0 before JoinMgr selects FRIEND_MATCH.
    // Never opt into random matchmaking, tours or dream sessions.
    if (type == 1)
        return true;
    if (type || !At<bool (*)()>(multiPlayer)())
        return false;
    const auto* m = reinterpret_cast<const u8*>(manager);
    return At<bool (*)()>(netHost)() || (m[0x132ac] && m[0x132ae] && m[0x13268] < 4);
}
bool RenderSession() {
    return Offline() || FriendVisit();
}
bool guestScene{};
// The local hold clip can run without ModuleIndoor on small systems.
enum VisitGrip : u8 { Released, Holding, Tilted };
VisitGrip visitGrip{};
OF_COMPACT bool VisitMoving() {
    return visitGrip && held && held->actor && !held->removed && !held->retiring &&
           (held->move.dx || held->move.dz || held->move.turn);
}
OF_COMPACT bool AssignedToVisit() {
    if (!FriendVisit() || !At<bool (*)()>(multiPlayer)())
        return false;
    // GetMyPlayerNo returns zero for an unassigned guest as well as the host.
    const auto* mgr = **reinterpret_cast<const u8* const* const*>(sites[netType] + 20);
    return mgr && mgr[0x132ac] && mgr[0x132ae] && mgr[0x13268] < 4;
}
OF_COMPACT bool VisitingHost() {
    return !guestScene && AssignedToVisit() && At<bool (*)()>(netHost)();
}
OF_COMPACT bool FurnitureEditAllowed(bool* company = nullptr) {
    if (Offline())
        return !guestScene;
    if (!VisitingHost() || CurrentStage() != managedStage)
        return false;
    // NetGameMgr::StageMgr (+1C0), PlayerStages (+1), Transitions (+6).
    // Reject both a present guest and one already entering this stage.
    const auto* m = **reinterpret_cast<const u8* const* const*>(sites[netType] + 20);
    const auto* stages = m + 0x1c1;
    for (unsigned i = 1; i < 4; ++i)
        if (stages[i] == managedStage || stages[5 + i] == managedStage) {
            if (company)
                *company = true;
            return false;
        }
    return stages[0] == managedStage && (stages[4] & 1) && storageReady && storage::Ready() &&
           !At<bool (*)()>(saving)();
}
OF_COMPACT bool ActiveDisplay(u8* actor) {
    auto* display = Owner(actor);
    return display && !display->removed && !display->retiring && managedScene &&
           CurrentStage() == managedStage && RenderSession() && !At<bool (*)()>(saving)();
}

u32 playerActions{};
OF_COMPACT bool GrabActionsLinked();
OF_COMPACT bool EnsureSpeakerState(Displayed&);
OF_COMPACT __attribute__((noinline)) void
DispatchFurnitureMessageImpl(u8* actor, u32 message, u32 player, ActorMessage original);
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
        if (stereo)
            OSD::Notify("Stereo menu state refused");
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
void ResetOutdoorStereo();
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
StereoState fallbackStereo;
StereoState* commandStereo{};
float stereoMix{};
bool streamStarted{};
u8 streamSong{};
u64 streamStart{};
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
extern "C" void StereoActorItems();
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
OF_COMPACT storage::Record RowFor(const Displayed&);
OF_COMPACT void PublishPower(const storage::Record&);
OF_COMPACT void RecordPlacement(const Displayed& display);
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
OF_COMPACT __attribute__((noinline)) bool PlayOutdoorSelectionImpl(u8* actor, u32 state, u32 lo,
                                                                   u32 hi, const Item* song,
                                                                   const Item* next, u32 flags);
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
using EjectCleanup = void (*)(u32, u32, const Item*);
EjectCleanup nativeEjectCleanup{};

OF_COMPACT __attribute__((noinline)) void EjectSongImpl(u32 resident, u32 stage, const Item* item);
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

extern "C" bool OutdoorStereoRoom(u32 stage, u8* actor);
extern "C" void StereoPowerRoom();
bool (*ownRoom)(u32){};
extern "C" bool OutdoorStereoRoom(u32 stage, u8* actor) {
    return ownRoom(stage) || (stage == managedStage && outdoorMusic && ActiveDisplay(actor));
}

// Stage resource requests retain their heap at +0xCC. The destructor at
// 0x139714 frees the image (+0xD0) through that same heap after CRO unload.
struct StagePath {
    const void* vtable;
    const char* name;
};
using ReadStageFile = bool (*)(void*, const StagePath*, void*, int);
ReadStageFile readStageFile{};

using SceneAnims = bool (*)(u8*, void*);
using BankLoad = bool (*)(u8*, void*, u32);
SceneAnims loadSceneAnims{};
BankLoad loadAnimBank{};
void (*releaseSceneAnims)(u8*){};

of_std::atomic<bool> animationReady{false};

// SystemTask::prepare creates SystemDebugRootHeap immediately before
// SystemHeap. Both live for the whole task. Check the previous child in
// sead::Heap::mChildren, including its sentinel, before using the sibling.
OF_COMPACT void* VisitAnimationHeap() {
    if (!systemHeap)
        return nullptr;
    const auto* system = static_cast<const u32*>(systemHeap);
    constexpr u32 childList = 0x28, listNode = 0x38;
    const u32 parent = system[0x24 / 4];
    const u32 previous = system[listNode / 4];
    if (!previous || previous == parent + childList)
        return nullptr;
    auto* sibling = reinterpret_cast<u32*>(previous - listNode);
    if (sibling[0] != system[0] || sibling[0x24 / 4] != parent || sibling[0x20 / 4] != 0x4c800)
        return nullptr;
    const auto* name = reinterpret_cast<const char*>(sibling[0x14 / 4]);
    return name && !of_std::strcmp(name, "SystemDebugRootHeap") ? sibling : nullptr;
}

OF_COMPACT __attribute__((noinline)) bool LoadTownAnimsImpl(u8* table, void* stageHeap);
bool LoadTownAnims(u8* table, void* stageHeap) {
    return LoadTownAnimsImpl(table, stageHeap);
}
OF_COMPACT bool LoadTownAnimsImpl(u8* table, void* stageHeap) {
    if (!loadSceneAnims(table, stageHeap))
        return false;
    if (!IsTown() || !RenderSession())
        return true;
    if (table[0x35e2] & 2) {
        animationReady.store((table[0x35e0] & 2) != 0);
        return true;
    }
    // With the gate open, leave StageHeap alone. BsShadowMapMgr still needs
    // a contiguous 0xf000 after the other town loads finish. Otherwise, the native split request at 0x108 + 0x1c will fail.
    const bool visiting = FriendVisit();
    const bool smallVisit = visiting && visitExtra == smallVisitBytes;
    void* heap = visiting ? visitHeap : *reinterpret_cast<void**>(netHeapSlot);
    // Bank 1's native split request is at 0x108 + 0x1c. Once submitted,
    // keep the recorded owner (+0xcc) until the native destructor frees it.
    const bool pending = table[0x20c] != 0;
    if (smallVisit)
        heap = pending ? *reinterpret_cast<void**>(table + 0x1f0) : VisitAnimationHeap();
    // humanAnimIndoor.bcres is 271171 bytes. Keep the existing SystemHeap
    // reserve if the idle sibling is unavailable or too fragmented.
    constexpr u32 animationBytes = 0x42400;
    const auto largest = At<u32 (*)(void*, int)>(maxHeapAllocation);
    if (!heap || (!pending && largest(heap, 128) < animationBytes)) {
        if (!smallVisit || pending || !systemHeap || largest(systemHeap, 128) < animationBytes + 0x40000) {
            animationReady.store(false);
            return true;
        }
        heap = systemHeap;
    }
    const bool loaded = loadAnimBank(table, heap, 1);
    animationReady.store(loaded && (table[0x35e0] & 2));
    return loaded;
}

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
ReadAudioFile readAudioFile{};
ReadWaveInfo readWaveInfo{};
constexpr u32 soundIds[] = {0x010007da, 0x01000963, 0x0100084d, 0x0100084f};
constexpr unsigned movementSoundCount = sizeof(soundIds) / sizeof(soundIds[0]);
constexpr u32 plantSound = 0x0100062e; // SE_OBJ_PLANT_CMN_GROW
SoundRequest requests[movementSoundCount + 1];
unsigned soundRequestCount{};
u32 audioManagerSlot{};
of_std::atomic<void*> movementReader{nullptr};
of_std::atomic<void*> individualWaveReader{nullptr};
alignas(8) u8 movementSoundHeap[0x20];
void* soundBacking{};
void* soundParent{};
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
constexpr u16 froggyChair = 0x2bc6;
constexpr u32 chairSitSound = 0x01000847, chairStandSound = 0x01000848;
constexpr u32 smallSoundBytes = 0x80000;
void* tvBuffers[2]{};
void* tvParent{};
using TvAllocator = bool (*)(void*, u32, void*, const void*, u32, bool);
TvAllocator tvAllocator{};
bool (*hasTvHeaps)(){};
void* StructureHeap() {
    return *reinterpret_cast<void**>(netHeapSlot - 0x40);
}
// BsFtrMgr uses heapGlobals + 4, the parent of StrcHeap.
void* StageHeap() {
    return *reinterpret_cast<void**>(netHeapSlot - 0x60);
}

// The manager owns the child heaps. The extra root stays registered across
// stage changes, just like the game's NoDevice root, and contains no CRO data.
struct HeapList {
    int count, capacity;
    void** entries;
};
void* modelRoot{};
u32 modelRootSize{};
void* FurnitureAudioParent() {
    if (newConsole && (!managedStage || managedStage == titleTown))
        return modelRoot;
    return managedStage == Street ? StageHeap() : StructureHeap();
}
constexpr u32 bankBytes = 0x19000; // model bank, two 1000-byte VRAM control heaps and alignment
of_std::atomic<u32> linearModelSize{};
// Both layout allocators share 2D_UI_Heap. Letter setup needs the paper
// archive and an aligned 0x20000-byte image in that heap at the same time.
void InitUiHeap(u32 bytes, void* parent) {
    systemHeap = parent;
    OF_ORIGINAL(uiHeapInit, void, bytes, parent);
}
// The archive loader checks the entire wave allocation against the SDK
// device arena (group 13C254, wave table 141320, sample 13F260).
// Exchange the reservation only after HeapInit sampled committed memory.
// The engine passes the original size to its own root at 11C7EC.
u32 InitLinear(u32 bytes) {
    if (bytes == 0x3120000)
        visitExtra = smallVisitBytes;
    if (voiceReservation && bytes == 0x31b8000) {
        u32 ignored;
        const u32 reserved = ofBoot[20];
        const auto rc =
            svcControlMemory(&ignored, voiceReservation, 0, reserved, MEMOP_FREE, MEMPERM_DONTCARE);
        ofBoot[21] = rc;
        if (!R_FAILED(rc)) {
            voiceReservation = 0;
            // A normal reservation can succeed while the contiguous
            // device allocation fails. Fall straight back to the previous
            // ladder instead of issuing 80 extra linear allocation calls.
            for (u32 size = reserved; size >= 0x30000;
                 size = size > standardExtension ? standardExtension : size - 0x10000) {
                const auto result = OF_ORIGINAL(linearInitCall, u32, bytes + size);
                ofBoot[21] = result;
                if (R_FAILED(result))
                    continue;
                voiceBuffer = At<u8* (*)()>(deviceStart)() + bytes;
                linearModelSize.store(of_std::min(size, voiceBytes));
                if (size >= voiceBytes + 0x18000)
                    modelRootSize = size - voiceBytes;
                return result;
            }
        }
    }
    return OF_ORIGINAL(linearInitCall, u32, bytes);
}
// Bank indices before firstRootBank use the original stage/structure split.
u32 bankNumber{}, townBanksRemaining{}, firstRootBank{};
constexpr u32 legacyTownBanks = 8, actorBytes = 0xb80, actorSlack = 3;
constexpr u32 previewTags = 32, previewWorkspace = 0x16800, previewOverhead = 0x800;
constexpr u32 tvReserve = 0xa0000;
// Extended-root bank stride observed in the native manager: one model,
// two VRAM control heaps, and a 16-byte ExpHeap header for each.
// Each preview needs a descriptor, a child, and alignment. The extra
// first-fit margin is a single allocation guard, not a per-tag charge.
constexpr u32 rootBankBytes = 0x17700 + 2 * 1000 + 3 * 16;
constexpr u32 previewReserve =
    previewTags * (previewWorkspace + 128 + 2 * 16 + 128) + previewOverhead;
OF_COMPACT u32 SpareBanks(void* heap, u32 reserve, u32 bytes) {
    if (!heap)
        return 0;
    const auto free = At<u32 (*)(void*, int)>(maxHeapAllocation)(heap, 128);
    return free > reserve ? (free - reserve) / bytes : 0;
}

OF_COMPACT void EnsureModelRoot(u32 wanted) {
    if (modelRoot || !wanted)
        return;
    // HeapMgr::initialize(size) embeds its tree lock, SafeString vtable and
    // fixed root array as literals. Register under the same native tree lock.
    const u32 init = sites[heapInitRoot];
    auto* lock = *reinterpret_cast<void**>(init + 0x94);
    auto* roots = *reinterpret_cast<HeapList**>(init + 0xa8);
    const u32 name[] = {*reinterpret_cast<const u32*>(init + 0xa4),
                        *reinterpret_cast<const u32*>(init + 0xa0)};
    At<void (*)(void*)>(treeLock)(lock);
    if (roots->count >= 0 && roots->count < roots->capacity && roots->capacity == 4) {
        // The SDK sees the entire expanded linear arena. The native root
        // and sound heap cover only its original region and audio prefix.
        auto* tail = static_cast<u8*>(voiceBuffer) + voiceBytes;
        modelRoot = At<void* (*)(void*, u32, const void*, bool)>(createRootHeap)(
            tail, modelRootSize, name, true);
        if (modelRoot)
            roots->entries[roots->count++] = modelRoot;
    }
    At<void (*)(void*)>(treeUnlock)(lock);
}

void ReleaseEmptyModelRoot() {}

OF_COMPACT u32 VramBankCapacity(u32 limit) {
    // BsFtrMgr alternates the 0x5014 and 0x157c allocations between A and B.
    u32 remaining[2]{};
    unsigned i = 0;
    const Site vramSites[] = {vramA, vramB};
    for (auto site : vramSites) {
        auto* heap = At<void* (*)()>(site)();
        if (!heap)
            return 0;
        auto** methods = *reinterpret_cast<void***>(heap);
        const auto bytes = reinterpret_cast<u32 (*)(void*, int)>(methods[6])(heap, 4);
        ofBoot[22 + i] = bytes;
        remaining[i++] = bytes > 0x30000 ? bytes - 0x30000 : 0;
    }
    for (unsigned n = 0; n < limit; ++n) {
        auto& large = remaining[n & 1];
        auto& small = remaining[(n & 1) ^ 1];
        if (large < 0x5014 || small < 0x157c)
            return n;
        large -= 0x5014;
        small -= 0x157c;
    }
    return limit;
}

Hook maxFurnitureHook, floorHook, musicPredicateHook, soundCapacityHook;
u32 SoundCapacity(u32 stage) {
    const u32 native = OF_ORIGINAL(soundCapacityCall, u32, stage);
    // FtrSoundObject is allocated separately, potentially before the model
    // manager. Reserve the maximum here so every later actor has an emitter.
    if ((!OutdoorStage(stage) || !stage) || CurrentStage() != stage || !RenderSession() ||
        (!(managedScene && managedStage == stage) && status.load() != Status::Loading))
        return native;
    const auto wanted = FurnitureCapacity(stage, native);
    return wanted > native ? wanted : native;
}
u32 MaxFurniture(u32 stage) {
    if (stage && managedScene && managedStage == stage && CurrentStage() == stage &&
        (managerBanks || !Campground(stage)))
        return managerBanks;
    return OF_ORIGINAL(maxFurniture, u32, stage);
}

// 691240 allocates AcFtr objects. The following 213854 call uses the
// original count for model banks. Town's mode-3 processes take objects
// but have no lease at +318. Never allocate extra VRAM for those actors.
bool AllocateActors(void* pool, u32 count) {
    if (managedStage || !managedScene || count != managerBanks || !count || !RenderSession())
        return OF_ORIGINAL(actorPoolCall, bool, pool, count);
    const bool extra = stageCapacity(0) >= count + actorSlack &&
                       SpareBanks(StageHeap(), 0x18000, actorBytes) >= count + actorSlack;
    bool ok = extra && OF_ORIGINAL(actorPoolCall, bool, pool, count + actorSlack);
    if (!ok)
        ok = OF_ORIGINAL(actorPoolCall, bool, pool, count);
    // The native allocator can return success for an existing pool.
    // Trust its installed count and backing, never the requested size.
    const auto* actual = static_cast<const u32*>(pool);
    actorBlocks = ok && actual[2] ? actual[1] : 0;
    if (!actorBlocks)
        managerBanks = 0;
    return ok;
}
OF_COMPACT __attribute__((noinline)) u32 ManagerCapacityImpl(u32 stage);
u32 ManagerCapacity(u32 stage) {
    return ManagerCapacityImpl(stage);
}
OF_COMPACT u32 ManagerCapacityImpl(u32 stage) {
    const u32 capacity = FurnitureCapacity(stage, stageCapacity(stage));
    townBanksRemaining = bankNumber = actorBlocks = 0;
    firstRootBank = modelBudget;
    if (!managedScene || stage != managedStage)
        return stageCapacity(stage);
    const u32 limit = of_std::min(capacity, VramBankCapacity(capacity));
    ofBoot[24] = limit;
    if (Campground(stage)) {
        // Keep the original ten StageHeap allocations even under pressure.
        // State 4 had 0x2c7c24 free after native actors, audio and shops.
        // Never redirect the campground's banks through StructureHeap.
        const u32 budget = SpareBanks(StageHeap(), 0x200000, bankBytes);
        managerBanks = of_std::max(stageCapacity(stage), of_std::min(limit, budget));
        return managerBanks;
    }
    if (stage == Street) {
        // Shops request their own child heaps AFTER this loop. A free-space
        // sample of StrcHeap here includes the space reserved for buildings.
        // Keep both model buffers and VRAM control blocks on native StageHeap.
        // 0x17700 model + two 0x3e8 controls + allocator overhead per slot.
        const u32 affordable = SpareBanks(StageHeap(), 0x220000, bankBytes);
        const u32 budget = affordable < 2 ? 2 : affordable;
        managerBanks = of_std::min(limit, budget);
    } else {
        u32 structureBanks = SpareBanks(StructureHeap(), 0x130000, 0x1a000);
        u32 ceiling = stage == 0 ? legacyTownBanks : 12u;
        u32 extraBanks = 0;
        if (!stage) {
            // hobj::Post needs two children (0x2000 and 0x5400) after
            // manager setup. On New 3DS leave StrcHeap entirely to town
            // structures, even if the extra linear root is unavailable.
            structureBanks = newConsole ? 0u : of_std::min(structureBanks, 2u);
            if (modelRootSize) {
                EnsureModelRoot(modelRootSize);
                // Count only space available now, after any title previews.
                // The model and both VRAM controls follow the same parent.
                extraBanks = SpareBanks(modelRoot, 0, bankBytes);
                if (modelRootSize == expandedExtension - voiceBytes) {
                    // Use contiguous space after title resources. Leave all
                    // preview tags, TV and native bankless slots available.
                    const auto banks =
                        SpareBanks(modelRoot, previewReserve + tvReserve, rootBankBytes);
                    const auto actors =
                        SpareBanks(StageHeap(), 0x18000 + actorSlack * actorBytes, actorBytes);
                    if (capacity > actorSlack)
                        ceiling = of_std::max(modelBudget,
                                              of_std::min(banks, actors, capacity - actorSlack));
                }
            }
            ceiling = of_std::min(ceiling, modelBudget + structureBanks + extraBanks);
        }
        ofBoot[25] = ceiling;
        firstRootBank += structureBanks;
        managerBanks = of_std::min(limit, firstRootBank + extraBanks, ceiling);
        // Move the three original bank heaps and their VRAM controls too.
        // This leaves StageHeap room for the larger contiguous AcFtr pool.
        if (!stage && managerBanks > legacyTownBanks)
            firstRootBank = 0;
    }
    bankNumber = 0;
    townBanksRemaining = managerBanks;
    return managerBanks;
}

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
// Hash chains grow with the resident set. IDs are allocated by the
// native GeneralObj tag bitmap. No furniture actor or bank is leased.
ModelView* resources[16]{};
ModelView* creatingView{};
ModelView* generalOwners[previewTags]{}; // native BsGeneralObj::Param::id bitmap
unsigned ResourceIndex(Item item) {
    return (item.ID ^ (item.ID >> 4) ^ item.Flags ^ (item.Flags >> 4)) & 15;
}
auto& ResourceBucket(Item item) {
    return resources[ResourceIndex(item)];
}
// One recent measurement per hash bucket. Collisions only discard a
// size hint, never a resource or a placement.
struct PreviewSize {
    Item key;
    u8 power;
    bool low;
    u16 words;
};
PreviewSize previewSizes[sizeof(resources) / sizeof(*resources)]{};
OF_COMPACT ModelView* ResourceFor(u8* proc) {
    if (!proc)
        return nullptr;
    const u32 tag = *reinterpret_cast<u32*>(proc + 496);
    auto* modelView = tag < previewTags ? generalOwners[tag] : nullptr;
    return modelView && modelView->proc == proc ? modelView : nullptr;
}
OF_COMPACT void Detach(Displayed& display) {
    if (display.visual) {
        display.visual->owner = nullptr;
        display.visual = nullptr;
    }
}
OF_COMPACT void ReleaseView(ModelView& modelView) {
    if (creatingView == &modelView)
        creatingView = nullptr;
    for (auto& slot : generalOwners)
        if (slot == &modelView)
            slot = nullptr;
    auto** link = &ResourceBucket(modelView.key);
    while (*link && *link != &modelView)
        link = &(*link)->next;
    if (*link)
        *link = modelView.next;
    At<void (*)(void*, void*)>(expFree)(modelView.parent, &modelView);
}
OF_COMPACT void HideView(ModelView& modelView) {
    if (modelView.stopping)
        return;
    modelView.stopping = true;
    modelView.proc[486] = 0;
    At<void (*)(void*)>(stopProcess)(modelView.proc);
}
bool AllocateModelBank(void* allocator, u32 size, void* parent, const void* name, u32 direction,
                       bool lock) {
    // Match both synchronous and deferred +0x40 initialization.
    // Its standard 50 KiB is smaller than some furniture CGFX files.
    if (size == 51200) {
        auto* obj = static_cast<u8*>(allocator) - 20;
        auto* view = creatingView ? creatingView : ResourceFor(obj);
        if (view && *reinterpret_cast<char**>(obj + 492) == view->path) {
            view->proc = obj;
            size = view->heapSize;
        }
    } else if (size == 0x17700 && townBanksRemaining) {
        --townBanksRemaining;
        if (managedStage != Street) {
            if (bankNumber >= firstRootBank)
                parent = modelRoot;
            else if (bankNumber >= modelBudget)
                parent = StructureHeap();
        }
        ++bankNumber;
        const bool ok = tvAllocator(allocator, size, parent, name, direction, lock);
        if (!ok && !managedStage)
            managerBanks = 0;
        return ok;
    }
    return tvAllocator(allocator, size, parent, name, direction, lock);
}

void* AllocateVramBank(u32 size, const void* name, void* vram, u32 controlSize, void* parent) {
    if (managedScene && managedStage != Street && bankNumber > firstRootBank && modelRoot)
        parent = modelRoot;
    auto* result = At<void* (*)(u32, const void*, void*, u32, void*)>(vramCreate)(
        size, name, vram, controlSize, parent);
    if (!result && managedScene && !managedStage)
        managerBanks = 0;
    return result;
}

void DeleteTvBuffer(void* buffer) {
    auto table = *reinterpret_cast<const u32* const*>(buffer);
    reinterpret_cast<void (*)(void*)>(table[1])(buffer);
}

u8* OutdoorTvResource(u8* manager) {
    auto* tv = OF_ORIGINAL(tvResource, u8*, manager);
    // ModuleFtr checks for a missing TV manager, but its powered-on path
    // assumes the screen resource at +8 exists even if TV setup was skipped.
    // Use the native no-resource return without changing the actor's switch.
    if (managedScene && tv && !*reinterpret_cast<void* const*>(tv + 8))
        return nullptr;
    return tv;
}

bool EnsureTvAudio() {
    if (hasTvHeaps())
        return true;
    if (!managedScene || !IsTown() || !RenderSession() || tvParent)
        return false;
    // TV setup can precede the model bank sizing callback.
    if (!managedStage && newConsole)
        EnsureModelRoot(modelRootSize);
    auto* mgr = *reinterpret_cast<u8**>(soundDataSlot);
    auto* parent = FurnitureAudioParent();
    u32 minFree = managedStage == Street ? 0x200000u : tvReserve;
    // The manager loads its screen and program only if both sound slots
    // exist at initialization. Stock-memory New 3DS sessions can have
    // neither the extra model root nor a dedicated audio buffer.
    if (!parent && !managedStage && newConsole && !modelRootSize && !voiceBuffer) {
        parent = StructureHeap();
        // Native sound pair, receptor, program and alternating loaders.
        // Leave the same contiguous gyroid and structure reserve as the
        // model fallback, plus allocator headers and alignment.
        constexpr u32 tvBytes = 2 * 0x20000 + 0x1800 + 0x5000 + 2 * 0xc800;
        minFree = tvBytes + 0x1000 + smallSoundBytes + 0x18000;
    }
    if (!mgr || !parent || At<u32 (*)(void*, int)>(maxHeapAllocation)(parent, 32) < minFree)
        return false;
    auto** slots = reinterpret_cast<void**>(mgr + 0x1c);
    if (slots[0] || slots[1])
        return false;
    for (auto& buffer : tvBuffers) {
        void* mem = At<void* (*)(void*, u32, int)>(expAllocate)(parent, 0x30, 32);
        if (mem)
            buffer = At<void* (*)(void*, u32, void*)>(audioHeapCtor)(mem, 0x20000, parent);
        if (!buffer || !*reinterpret_cast<void**>(static_cast<u8*>(buffer) + 0x24)) {
            for (auto& part : tvBuffers)
                if (part) {
                    DeleteTvBuffer(part);
                    part = nullptr;
                }
            return false;
        }
    }
    slots[0] = tvBuffers[0];
    slots[1] = tvBuffers[1];
    tvParent = parent;
    return hasTvHeaps();
}

bool AllocateTvResource(void* allocator, u32 size, void* parent, const void* name, u32 direction,
                        bool lock) {
    return tvAllocator(allocator, size, tvParent ? tvParent : parent, name, direction, lock);
}

SoundRequest instrumentRequest{};
alignas(8) u8 instrumentHeap[0x20]{};
void* instrumentBacking{};
void* instrumentParent{};
// Keep the stock town's individual-wave budget, but commit its second
// half only if the first native heap has rolled back a failed request.
// Both heaps and all registered waves survive until the native unload.
constexpr u32 townAudioPage = smallSoundBytes / 2;
alignas(8) u8 extraInstrumentHeap[0x20]{};
void* extraInstrumentBacking{};
const u8* ShownArea();
// A stock-memory session can identify as New 3DS without either extra
// arena. Only borrow from StrcHeap once the town field is running.
OF_COMPACT void* TownFallbackHeap(u32 bytes, bool sound, u32* measured = nullptr) {
    if (managedStage || modelRootSize || !storageReady)
        return nullptr;
    const auto* area = ShownArea();
    if (!area)
        return nullptr;
    const auto* field = area - 0x354c;
    if (field[14] != 1 || field[15])
        return nullptr;
    // Keep the loaded town's normal structure reserve and one small
    // sound heap available even if the model request comes first.
    const u32 reserve =
        voiceBuffer ? 0x100000u : 0x18000u + (!sound && !instrumentBacking ? townAudioPage : 0u);
    auto* heap = static_cast<u8*>(StructureHeap());
    if (!heap)
        return nullptr;
    const u32 required = bytes + 0x800;
    const u32 largest = At<u32 (*)(void*, int)>(maxHeapAllocation)(heap, 128);
    if (largest >= reserve + required)
        return heap;
    // A smaller free block before the reserved block can take the model.
    // Match the native forward, first-fit allocator. Never pool fragments
    // to satisfy one request or borrow the contiguous gyroid sound space.
    if (sound || voiceBuffer || largest < reserve + 0x800 || heap[0x50] != 1 || heap[0x74] != 0)
        return nullptr;
    const bool locked = heap[0x70] & 1;
    if (locked)
        At<void (*)(void*)>(treeLock)(heap + 0x54);
    // A released preview leaves exactly its two allocations. ExpHeap
    // charges the first alignment itself. The 8-aligned ModelView is
    // followed by a 16-byte split header and a 4-aligned child heap.
    // The parent reserve above stays in a separate, larger block.
    constexpr u32 splitHeader = 0x10;
    static_assert(sizeof(ModelView) % 4 == 0);
    auto* block =
        At<const u32* (*)(void*, u32, u32, u32)>(alignedFreeBlock)(heap, bytes + splitHeader, 8, 0);
    // Reclaimed previews can coalesce into a block bigger than the
    // reserve. If even its raw size is below the aligned maximum, a
    // different block still holds the entire reserve, including sound.
    bool separate = block && block[3] < largest;
    if (block && !separate) {
        // First-fit can select the largest hole even with a complete
        // reserve behind it. Native best-fit identifies a smaller hole
        // satisfying the aligned reserve without combining fragments.
        auto* spare = At<const u32* (*)(void*, u32, u32, u32)>(alignedFreeBlock)(
            heap, reserve + 0x800, 128, 1);
        separate = spare && spare != block;
    }
    // ModelView and its child are separate first-fit allocations. A small
    // earlier hole can hold the view even when no hole holds both. For
    // an already measured gyroid, the archive starts at align128(heap +
    // 0xa8). With no alignment loss the previous high-water mark suffices.
    if (!separate && measured) {
        auto fit = At<const u32* (*)(void*, u32, u32, u32)>(alignedFreeBlock);
        const auto* view = fit(heap, sizeof(ModelView), 8, 0);
        const u32 used = *measured - 128;
        const auto* child = fit(heap, used, 4, 0);
        if (view && child && view != child && view[3] < used && child[3] < largest &&
            !(child[2] >> 16) && !((u32(child) + splitHeader + 0xa8) & 127)) {
            *measured = used;
            separate = true;
        }
    }
    if (locked)
        At<void (*)(void*)>(treeUnlock)(heap + 0x54);
    return separate ? heap : nullptr;
}
OF_COMPACT void* InitInstrumentHeap(void* heap, void* parent, u32 size, void* backing = nullptr) {
    if (parent)
        backing = At<void* (*)(void*, u32, int)>(expAllocate)(parent, size, 32);
    if (!backing)
        return nullptr;
    At<void (*)(void*)>(soundHeapCtor)(heap);
    if (At<bool (*)(void*, void*, u32)>(soundHeapCreate)(heap, backing, size))
        return backing;
    At<void (*)(void*)>(soundHeapDtor)(heap);
    if (parent)
        At<void (*)(void*, void*)>(expFree)(parent, backing);
    return nullptr;
}
OF_COMPACT bool QueueActorSound(u32 sound, bool gyroid) {
    if ((sound >> 24) != 1)
        return false;
    auto* loads = *reinterpret_cast<void**>(soundDataSlot);
    if (loads && At<bool (*)(void*, u32, u32)>(soundLoaded)(loads, sound, ~0u))
        return true;
    if (!instrumentBacking) {
        void* parent = nullptr;
        void* backing = nullptr;
        u32 size = smallSoundBytes;
        if (!managedStage && voiceBuffer) {
            backing = voiceBuffer;
            size = linearModelSize.load();
        }
        if (!backing) {
            parent = FurnitureAudioParent();
            if (!managedStage && !modelRootSize) {
                size = townAudioPage;
                if (!parent && gyroid)
                    parent = TownFallbackHeap(size, true);
            }
            if (!parent)
                return false;
            const u32 free = At<u32 (*)(void*, int)>(maxHeapAllocation)(parent, 32);
            const u32 reserve = managedStage == Street ? StreetAudioReserve()
                                : managedStage         ? 0x30000u
                                                       : 0x10000u;
            if (free < reserve + 0x20000)
                return false;
            size = of_std::min<u32>(size, (free - reserve) & ~31u);
        }
        auto* mgr = *reinterpret_cast<u8**>(audioManagerSlot);
        auto* player = mgr ? *reinterpret_cast<u8**>(mgr + 0x10) : nullptr;
        auto* data = player ? *reinterpret_cast<u8**>(player + 0x144) : nullptr;
        auto* archive = data ? *reinterpret_cast<u8**>(data + 0x10) : nullptr;
        if (!archive || !*reinterpret_cast<void**>(archive + 4))
            return false;
        instrumentBacking = InitInstrumentHeap(instrumentHeap, parent, size, backing);
        if (!instrumentBacking)
            return false;
        instrumentParent = parent;
        At<void (*)(void*)>(soundRequestCtor)(&instrumentRequest);
        const auto address = At<const void* (*)(void*, u32)>(soundFileAddress);
        const bool sharedMovement =
            individualWaveReader.load() == *reinterpret_cast<void**>(archive + 4);
        // Keep a resident archive intact. Otherwise prefer the native
        // group when it fits, or individual waves on smaller heaps.
        splitWaveMask.store((sharedMovement || !address(data, 0x8c5) ? 1u : 0u) |
                            (address(data, 0x8c6) ? 0u
                             : size >= 0x110000   ? 4u
                                                  : 2u));
        furnitureReader.store(*reinterpret_cast<void**>(archive + 4));
    }
    const auto state = *reinterpret_cast<const volatile u8*>(instrumentRequest.native + 12);
    if (state == 1 || state == 2)
        return false;
    // USA GardenSound group six contains the gyroid banks and CWAR.
    // 132734 loads the group, 138028 registers the embedded files. Let
    // the game own both that request and the subsequent sequence loads.
    const auto mask = splitWaveMask.load();
    if (mask & 8) {
        // A failed group load has already rolled back at 2FEF18.
        splitWaveMask.store((mask & 1) | (state == 4 ? 2u : 0u));
    } else if (gyroid && (mask & 4)) {
        splitWaveMask.store((mask & 1) | 8);
        sound = 0x06000006;
    }
    void* heap = instrumentHeap;
    if (state == 4 && !extraInstrumentBacking && !voiceBuffer && instrumentParent &&
        TownFallbackHeap(townAudioPage, true) == instrumentParent)
        extraInstrumentBacking =
            InitInstrumentHeap(extraInstrumentHeap, instrumentParent, townAudioPage);
    if (extraInstrumentBacking)
        heap = extraInstrumentHeap;
    At<void (*)(void*, void*, u32)>(soundRequest)(&instrumentRequest, heap, sound);
    return sound != 0x06000006;
}
OF_COMPACT bool IsOrgel(const u8* actor);
OF_COMPACT void PrepareActorSound(Displayed& display) {
    if (IsOrgel(display.actor)) {
        // Same lookup as 0x332528. Request the sequence and its bank before
        // the animation calls the sound object, using the scene-owned heap.
        const auto song = *reinterpret_cast<const u32*>(display.actor + 0x838);
        if (song < 91 && EnsureOutdoorMusic())
            display.soundQueued =
                QueueActorSound(*reinterpret_cast<const u32*>(sites[orgelBaseId]) + song);
        return;
    }
    // The native seat action times both cues. Make their sound archive
    // dependencies available before the player uses this outdoor seat.
    if (display.placed.item.ID == froggyChair) {
        if (!display.chairSitQueued)
            display.chairSitQueued = QueueActorSound(chairSitSound);
        else
            display.soundQueued = QueueActorSound(chairStandSound);
        return;
    }
    auto* obj = *reinterpret_cast<u8**>(display.actor + 0x300);
    if (!obj)
        return;
    auto table = *reinterpret_cast<const u32* const*>(obj);
    if (table[0x74 / 4] == sites[prepareInstrument]) {
        if (!EnsureOutdoorMusic())
            return;
        auto* info = *reinterpret_cast<const u32* const*>(obj + 8 + 0x7c);
        if (!info)
            return;
        At<void (*)(u8*)>(prepareInstrument)(obj);
        display.soundQueued = QueueActorSound(*info);
    } else if (table[0x74 / 4] == sites[prepareGyroid]) {
        if (display.gyroidLoadDelay) {
            --display.gyroidLoadDelay;
            return;
        }
        if (!gyroidModule.handle || !outdoorMusic) {
            display.gyroidLoadDelay = 15;
            if (!At<bool (*)(u8*)>(gyroidKind)(display.actor))
                return;
            if (!gyroidModule.handle) {
                const auto setter = (*reinterpret_cast<const u32* const*>(display.actor))[0x98 / 4];
                if ((setter & 0xfff) != 0x660 || setter < 0x3660)
                    return;
                BindGyroid(setter - 0x3660, 0x180, 0x2be80, setter);
                if (!gyroidModule.handle)
                    return;
            }
            if (!EnsureOutdoorMusic())
                return;
            display.gyroidLoadDelay = 0;
        }
        const u32 id = *reinterpret_cast<const u32*>(obj + 8 + 0x74);
        auto* loads = *reinterpret_cast<void**>(soundDataSlot);
        if (!loads || (id >> 24) != 1)
            return;
        if (!At<bool (*)(void*, u32, u32)>(soundLoaded)(loads, id, ~0u)) {
            // 2FEF18 marks a failed request before rolling its heap back.
            // Avoid submitting the same failed bank every eight updates.
            const auto* req = static_cast<const volatile u8*>(instrumentRequest.native);
            const bool failed =
                req[12] == 4 && *reinterpret_cast<const volatile u32*>(req + 20) == id;
            QueueActorSound(id, true);
            display.gyroidLoadDelay = failed ? 30 : 7;
            return;
        }
        At<void (*)(u8*)>(prepareGyroid)(obj);
        // Registration returns 0 for the first voice, 0x41 when full.
        display.soundQueued =
            *reinterpret_cast<const u32*>(obj + 0x80) < 64 && *reinterpret_cast<void**>(obj + 0x84);
        if (!display.soundQueued)
            display.gyroidLoadDelay = 15;
    } else
        display.soundQueued = true;
}

void UnloadTownTv(void* tv) {
    OF_ORIGINAL(tvUnload, void, tv);
    if (instrumentBacking) {
        At<void (*)(void*)>(soundRequestDtor)(&instrumentRequest);
        if (extraInstrumentBacking) {
            At<void (*)(void*)>(soundHeapDtor)(extraInstrumentHeap);
            At<void (*)(void*, void*)>(expFree)(instrumentParent, extraInstrumentBacking);
            extraInstrumentBacking = nullptr;
        }
        At<void (*)(void*)>(soundHeapDtor)(instrumentHeap);
        if (instrumentParent)
            At<void (*)(void*, void*)>(expFree)(instrumentParent, instrumentBacking);
        instrumentBacking = instrumentParent = nullptr;
    }
    furnitureReader.store(nullptr);
    splitWaveMask.store(0);
    if (!tvParent)
        return;
    auto* mgr = *reinterpret_cast<u8**>(soundDataSlot);
    for (unsigned i = 2; i <= 3; ++i) {
        auto& buffer = tvBuffers[i - 2];
        if (mgr && reinterpret_cast<void**>(mgr + 0x14)[i] == buffer) {
            At<void (*)(void*)>(cancelSoundRequest)(mgr + 0x2c + i * 0x18);
            mgr[0xbc] &= ~(1u << i);
            reinterpret_cast<void**>(mgr + 0x14)[i] = nullptr;
            DeleteTvBuffer(buffer);
        }
        buffer = nullptr;
    }
    tvParent = nullptr;
}

void SetSpeakerGain(void* obj, float gain) {
    const auto table = *reinterpret_cast<const u32* const*>(obj);
    reinterpret_cast<void (*)(void*, float)>(table[0x24 / 4])(obj, gain);
}

using AudioUpdate = void (*)(void*, const Center*, float);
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

// 0011D5CC requests the normal-memory block used by the NoDevice root.
// The native DLLHeap and NetHeap children both retain their fixed sizes.
u32 InitNoDevice(void* block, u32 size) {
    if (size == 0x3cd800 &&
        At<u32 (*)()>(normalHeapBytes)() >= 0x3ce000 + visitExtra + (visitExtra == smallVisitBytes ? 0x8000 : 0x40000)) {
        size += visitExtra;
    }
    ofBoot[10] = size;
    return OF_ORIGINAL(noDeviceInit, u32, block, size);
}
// TaskMgr takes every remaining byte of NoDevice after 0011C9C0.
// Create a sibling of DLLHeap and NetHeap before returning to that caller.
// Leave the entire stock remainder and one extra page for native tasks.
u32 InitGameHeaps(u32 arg) {
    const u32 result = OF_ORIGINAL(gameHeaps, u32, arg);
    auto* root = *reinterpret_cast<u8**>(netHeapSlot - 0x64);
    if (!visitHeap && visitExtra && root && *reinterpret_cast<u32*>(root + 0x20) == 0x3ce000 + visitExtra &&
        At<u32 (*)(void*, int)>(maxHeapAllocation)(root, 4) >= visitExtra) {
        const u32 name[] = {*reinterpret_cast<u32*>(root + 0x10), (u32) "VisitFtr"};
        visitHeap = At<void* (*)(u32, const u32*, void*, int, bool)>(makeChildHeap)(
            visitExtra - 0x1000, name, root, 1, true);
    }
    return result;
}
// 0034CB08 reduces all RO errors to a null handle. Preserve the original
// result for the next hardware dump before the stage reader frees its file.
u32 LoadRoImage(u32 out, u32 session, u32 image, u32 target, u32 bytes, u32 data, u32 zero,
                u32 dataSize, u32 bss, u32 bssSize, u32 link, u32 fix, u32 option) {
    const u32 result = OF_ORIGINAL(roLoad, u32, out, session, image, target, bytes, data, zero,
                                   dataSize, bss, bssSize, link, fix, option);
    if (image == ofBoot[12]) {
        ofBoot[13] = target;
        ofBoot[14] = result;
    }
    return result;
}
OF_COMPACT __attribute__((noinline)) bool ReadTownModuleImpl(void* resource, const StagePath* path,
                                                             void* heap, int alignment);
bool ReadTownModule(void* resource, const StagePath* path, void* heap, int alignment) {
    return ReadTownModuleImpl(resource, path, heap, alignment);
}
OF_COMPACT bool ReadTownModuleImpl(void* resource, const StagePath* path, void* heap,
                                   int alignment) {
    if (modulePlan != ModulePlan::Native && alignment == 4096 && path && path->name) {
        const bool useSpareForFtr = modulePlan == ModulePlan::Spare;
        const bool indoor = of_std::strcmp(path->name, "ModuleIndoor.cro") == 0;
        const bool furniture = of_std::strcmp(path->name, "ModuleFtr.cro") == 0;
        const auto largest = At<u32 (*)(void*, int)>(maxHeapAllocation);
        // Use spare VisitFtr space when the normal DLL heap is under pressure.
        if ((indoor || (furniture && visitExtra != smallVisitBytes)) && visitHeap &&
            (useSpareForFtr || FriendVisit()) &&
            largest(visitHeap, alignment) >= workspaces[indoor ? 1 : 0].fileSize) {
            if (indoor)
                indoorLoad.store(IndoorLoad::FileRead);
            ofBoot[11] = (u32)visitHeap;
            return readStageFile(resource, path, visitHeap, alignment);
        }
        // With the winter event and gates open, DLLHeap was 0x7048
        // short of Ftr. Move the smaller seasonal read only if it fits
        // with room for its alignment and the read-only actor list.
        if (useSpareForFtr && FriendVisit() && (!visitHeap || visitExtra == smallVisitBytes) &&
            !of_std::strcmp(path->name, "ModuleWinter.cro")) {
            auto* net = *reinterpret_cast<void**>(netHeapSlot);
            if (net && largest(net, alignment) >= 0x24000)
                return readStageFile(resource, path, net, alignment);
        }
        // Stage reads are queued. Earlier village requests can consume
        // DLLHeap after this call, before Ftr actually allocates its image.
        if (indoor || (furniture && useSpareForFtr)) {
            // Both heaps belong to NoDevice. The native resource reader owns
            // the allocation and releases it through the heap it received.
            auto* spare = *reinterpret_cast<void**>(netHeapSlot);
            const u32 bytes = workspaces[indoor ? 1 : 0].fileSize;
            // Ftr may be read first. Reserve the pending Indoor image and
            // alignment, movement animation bank and writable workspaces.
            const u32 reserve = indoor ? 0u
                                       : 0x48000u + (indoorLoad.load() == IndoorLoad::Requested
                                                         ? workspaces[1].fileSize + 4096
                                                         : 0u);
            if (spare && largest(spare, alignment) >= bytes + reserve) {
                heap = spare;
                if (indoor)
                    indoorLoad.store(IndoorLoad::FileRead);
            } else if (indoor) {
                indoorLoad.store(IndoorLoad::NoImageSpace);
            }
        }
    }
    return readStageFile(resource, path, heap, alignment);
}
// The campground already loads Ftr. Check what the stage asked for before adding it again.
const StageInfo* ModuleRequest(u8 stage) {
    modulePlan = ModulePlan::Native;
    const auto infoFor = At<GetInfo>(getInfo);
    const StageInfo* original = infoFor(stage);
    if (!OutdoorStage(stage)) {
        status.store(Status::Idle);
        return original;
    }
    status.store(Status::Idle);
    const bool campground = Campground(stage);
    if (!original || !RenderSession() || (original->modules != nullptr) != campground)
        return original;
    if (campground &&
        (original->modules->count != 1 || of_std::strcmp(original->modules->names[0], "Ftr")))
        return original;
    for (unsigned i = 11; i < 18; ++i)
        ofBoot[i] = 0;
    ofBoot[14] = ~0u;

    const StageInfo* camp = infoFor(159);
    if (!camp || !camp->modules || camp->modules->count != 1 ||
        of_std::strcmp(camp->modules->names[0], "Ftr") != 0)
        return original;
    static const char* const names[] = {camp->modules->names[0], "Indoor"};
    static const StageInfo::Modules modules{names, 2};
    static StageInfo moduleInfo[5]{};
    auto& request = moduleInfo[campground ? 3 + stage - CampWest : stage == Island ? 2 : stage];
    request = *original;
    bool grips = true;
    if (FriendVisit())
        grips = visitHeap != nullptr;
    request.modules = grips ? &modules : camp->modules;
    modulePlan = (stage == 0 || stage == Island) ? ModulePlan::Spare : ModulePlan::Injected;
    status.store(Status::Loading);
    indoorLoad.store(grips ? IndoorLoad::Requested : IndoorLoad::Rejected);
    return &request;
}

OF_COMPACT __attribute__((noinline)) bool BuildStageImpl(const StageInfo* info,
                                                         const void* functions, bool* ran);
bool BuildStage(const StageInfo* info, const void* functions, bool* ran) {
    return BuildStageImpl(info, functions, ran);
}
OF_COMPACT bool BuildStageImpl(const StageInfo* info, const void* functions, bool* ran) {
    modulePlan = ModulePlan::Native;
    Scene scene{};
    const auto infoFor = At<GetInfo>(getInfo);
    const bool town =
        info && ReadScene(scene) && OutdoorStage(scene.stage) && info == infoFor(scene.stage);
    // Save and Continue can rebuild stage commands while the manager still
    // owns live pointers into displays. Retain those nodes in that case.
    if (town && managedScene && managedStage == scene.stage && scene.manager) {
        if (status.load() == Status::Idle || status.load() == Status::Loading)
            status.store(Status::Ready);
        return runCommands(info, functions, ran);
    }
    if (storage::Ready())
        storage::FlushTemp();
    ForgetOutdoorScene();
    ReleaseEmptyModelRoot();
    ofBoot[16] = town | (scene.linked << 1) | (scene.manager << 2);
    ofBoot[17] = scene.stage;
    // Stage 94 has only a field list, led by the title camera process.
    // Leave its commands and all gameplay gates untouched.
    if (scene.stage == titleTown && info && info == infoFor(titleTown) && info->count == 1 &&
        info->commands && !info->commands->kind && info->commands->count == 15 &&
        info->commands->data) {
        const auto* field = static_cast<const Entry*>(info->commands->data);
        if (field[0].process == 530 && field[1].process == 87 && field[9].process == 623)
            managedStage = titleTown;
    }
    if (!town)
        return runCommands(info, functions, ran);
    // A refused transition must leave the town's native command list intact.
    status.store(Status::Unavailable);
    // Both AutoCamp layouts already own BsFtrMgr. Preserve all three
    // commands, including their shop/NPC setup and native furniture.
    if (Campground(scene.stage)) {
        if (scene.manager || !scene.linked || !RenderSession() || info->count != 3 ||
            !info->commands || info->commands[1].kind || info->commands[1].count != 9 ||
            info->commands[2].kind != 3)
            return runCommands(info, functions, ran);
        const auto* entries = static_cast<const Entry*>(info->commands[1].data);
        if (!entries || entries[2].process != 238 || entries[2].arg)
            return runCommands(info, functions, ran);
        if (!AllocateScenePools(FriendVisit(), scene.stage))
            return runCommands(info, functions, ran);
        storage::Select(storage::Area::Camp);
        managedStage = scene.stage;
        managedScene = true;
        status.store(Status::Loading);
        return runCommands(info, functions, ran);
    }
    const unsigned list = scene.stage == Island ? 0 : 1;
    const unsigned count = scene.stage == Island ? 11 : scene.stage == Street ? 7 : 15;
    const unsigned insert = scene.stage == Street ? 2 : 1;
    if (scene.manager || !scene.linked || !RenderSession() || info->count != 2 || !info->commands ||
        info->commands[list].kind != 0 || info->commands[list].count != count ||
        info->commands[1 - list].kind != 2)
        return runCommands(info, functions, ran);
    const StageInfo* camp = infoFor(159);
    if (!camp || camp->count != 3 || camp->commands[1].kind != 0 || camp->commands[1].count != 9)
        return runCommands(info, functions, ran);
    const auto* field = static_cast<const Entry*>(info->commands[list].data);
    const auto* campsite = static_cast<const Entry*>(camp->commands[1].data);
    if (!field || !campsite || field[insert - 1].process != 87 || field[insert].process != 108 ||
        campsite[1].process != 87 || campsite[2].process != 238 || campsite[2].arg ||
        campsite[3].process != 108)
        return runCommands(info, functions, ran);
    Entry entries[16];
    for (unsigned i = 0; i < count; ++i) {
        if (field[i].process == 238)
            return runCommands(info, functions, ran);
        entries[i + (i >= insert)] = field[i];
    }
    entries[insert] = campsite[2];
    Command commands[] = {info->commands[0], info->commands[1]};
    commands[list] = {0, static_cast<u16>(count + 1), entries};
    if (!AllocateScenePools(FriendVisit(), scene.stage))
        return runCommands(info, functions, ran);
    storage::Select(scene.stage == Island   ? storage::Area::Island
                    : scene.stage == Street ? storage::Area::MainStreet
                                            : storage::Area::Field);
    // ModuleFtr can be supplied by the original loader with a workspace.
    // Bind after linking even if this load skipped our workspace allocation.
    if (chest.handle && !gyroidModule.handle)
        BindGyroid(chest.handle, 0x180, 0x2be80);
    managerBanks = 0;
    managedStage = scene.stage;
    StageInfo extended = *info;
    extended.commands = commands;
    status.store(Status::Loading);
    managedScene = true;
    return runCommands(&extended, functions, ran);
}

void* FieldForRoomReconstruction() {
    // This call belongs exclusively to EndInitialize's saved-room item scan.
    // Outdoor dropped leaves belong to the town foreground manager.
    if (managedScene && IsTown() && !Campground(managedStage))
        return nullptr;
    return getField();
}

struct Footprint {
    u8 shape, rotation;
};
// USA 1.5 unitCount reports 1, 2, 4, 6 or 9 cells. Shape 4 is centered.
constexpr unsigned maxFootprintUnits = 9;
// AcFtr splits the pivot between its origin (574CC8) and the yawed
// model translation (752C64). BsGeneralObj needs the combined center.
bool Loose(const Placement& placement) {
    return placement.layer && placement.type == 0xff;
}
float SurfaceHeight(int, int);
void ModelCenter(Center& pos, const Placement& placement) {
    At<void (*)(Center*, int, int)>(groundCenter)(&pos, placement.x, placement.z);
    if (placement.layer)
        pos.y = SurfaceHeight(placement.x, placement.z);
    Footprint footprint{};
    At<void (*)(Footprint*, const Item*, u32)>(makeFootprint)(&footprint, &placement.item,
                                                              placement.rotation);
    const auto n = At<u32 (*)(const Footprint*)>(unitCount)(&footprint);
    int left = 0, right = 0, top = 0, bottom = 0;
    for (unsigned i = 1; i < n && i < maxFootprintUnits; ++i) {
        auto delta = At<const int* (*)(const Footprint*, u32)>(unitOffset)(&footprint, i);
        left = of_std::min(left, delta[0]);
        right = of_std::max(right, delta[0]);
        top = of_std::min(top, delta[1]);
        bottom = of_std::max(bottom, delta[1]);
    }
    pos.x += 16.f * (left + right);
    pos.z += 16.f * (top + bottom);
}
OF_COMPACT bool Covers(const Placement& arg, int x, int z) {
    if (Loose(arg))
        return arg.x == x && arg.z == z;
    Footprint footprint{};
    At<void (*)(Footprint*, const Item*, u32)>(makeFootprint)(&footprint, &arg.item, arg.rotation);
    unsigned n = At<u32 (*)(const Footprint*)>(unitCount)(&footprint);
    for (unsigned i = 0; i < n && i < maxFootprintUnits; ++i) {
        const int* delta = At<const int* (*)(const Footprint*, u32)>(unitOffset)(&footprint, i);
        if (x == arg.x + delta[0] && z == arg.z + delta[1])
            return true;
    }
    return false;
}

// Index by 4x4 anchor blocks. Native footprints reach at most two
// tiles from the anchor. Hash collisions still require an exact unit match.
Displayed* tiles[32]{};  // Several blocks can land in the same bucket.
Displayed*& Block(int x, int z) {
    return tiles[(unsigned(x) + 7u * unsigned(z)) & 31];
}
OF_COMPACT void Index(Displayed& display) {
    auto& secondDisplay = Block(display.placed.x >> 2, display.placed.z >> 2);
    display.tileNext = secondDisplay;
    secondDisplay = &display;
}
OF_COMPACT void Unindex(Displayed& display) {
    auto** link = &Block(display.placed.x >> 2, display.placed.z >> 2);
    while (*link && *link != &display)
        link = &(*link)->tileNext;
    if (*link)
        *link = display.tileNext;
    display.tileNext = nullptr;
}
OF_COMPACT Displayed* AtUnit(int x, int z, const Displayed* except = nullptr, int layer = -1) {
    for (int a = (x - 2) >> 2; a <= ((x + 2) >> 2); ++a)
        for (int b = (z - 2) >> 2; b <= ((z + 2) >> 2); ++b)
            for (auto* display = Block(a, b); display; display = display->tileNext)
                if (!display->removed && display != except &&
                    (layer < 0 || display->placed.layer == layer) &&
                    unsigned(x - display->placed.x + 2) <= 4 &&
                    unsigned(z - display->placed.z + 2) <= 4 && Covers(display->placed, x, z))
                    return display;
    return nullptr;
}
bool Occupied(int x, int z, const Displayed* except = nullptr) {
    return AtUnit(x, z, except) != nullptr;
}

using LocalPlayer = u8* (*)(u32, bool);
LocalPlayer localPlayer{};
OF_COMPACT bool Live(const Displayed& display);
OF_COMPACT bool Solid(const Displayed& display) {
    const auto* meta = At<const u8* (*)(const Item*)>(collisionParam)(&display.placed.item);
    if (meta && (meta[4] & 4))
        return false;
    return true;
}
bool BlocksStep(const Displayed& display) {
    return !Live(display) && Solid(display);
}
OF_COMPACT bool NpcObstacle(int x, int z) {
    auto* display = AtUnit(x, z, nullptr, 0);
    return display && Solid(*display);
}
bool NpcRoute(int x, int z, u32 field) {
    return OF_ORIGINAL(npcRoute, bool, x, z, field) ||
           (managedScene && managedStage == 0 && !displays.empty() && CurrentStage() == 0 &&
            NpcObstacle(x, z) && Offline());
}

// A villager can skip MoveTest outside the camera even with a resident
// model. Players still use the native body for all resident furniture.
void ConstrainStep(Center* to, const Center* from, float radius, bool villager) {
    if (of_std::fabs(to->x - from->x) < 16 && of_std::fabs(to->z - from->z) < 16) {
        for (int axis = 0; axis < 2; ++axis) {
            auto& value = axis ? to->z : to->x;
            const float old = axis ? from->z : from->x;
            if (value == old)
                continue;
            Center edge = *to;
            if (!axis)
                edge.z = from->z;
            const float r = value > old ? radius : -radius;
            (axis ? edge.z : edge.x) += r;
            // The 31-unit villager diameter spans at most two 32-unit
            // rows. Test both, then reject only actual circle overlap.
            float& side = axis ? edge.x : edge.z;
            const float center = side;
            for (int i = 0; i < (villager ? 2 : 1); ++i) {
                if (villager)
                    side = center + (i ? radius : -radius);
                int x, z;
                At<void (*)(int*, int*, const Center*)>(worldToUnit)(&x, &z, &edge);
                auto* display = AtUnit(x, z, nullptr, 0);
                if (!display || !(villager ? Solid(*display) : BlocksStep(*display)))
                    continue;
                Center c;
                At<void (*)(Center*, int, int)>(groundCenter)(&c, x, z);
                const float pivot = axis ? c.z : c.x;
                if ((old - pivot) * r >= 0 || of_std::fabs(old - pivot) < 16.f)
                    continue;
                if (villager) {
                    const float along = of_std::fabs(value - pivot) - 16.f;
                    const float across = of_std::fabs(center - (axis ? c.x : c.z)) - 16.f;
                    if (across > 0 && along > 0 &&
                        along * along + across * across >= radius * radius)
                        continue;
                }
                value = old;
                break;
            }
        }
    }
}
void PlayerStep(void* test, Center* to, const Center* from, u8* player, float radius, u32 group,
                u32 mask, u32 flags) {
    if (managedScene && !displays.empty() && player && player == localPlayer(4, true) && !held &&
        !picking)
        ConstrainStep(to, from, radius, false);
    At<void (*)(void*, Center*, const Center*, u8*, float, u32, u32, u32)>(moveTest)(
        test, to, from, player, radius, group, mask, flags);
}

// Match BsNpcMgr::CreateWalkingVillagers' free-unit search and the
// reposition operation used by AcNpc::OnBuild for an obstructed actor.
OF_COMPACT void RecoverVillager(u8* npc, const Center& pos) {
    int x, z;
    At<void (*)(int*, int*, const Center*)>(worldToUnit)(&x, &z, &pos);
    if (!NpcObstacle(x, z) || At<bool (*)(u32, bool)>(checkOrder)(14, false) ||
        At<bool (*)()>(saving)())
        return;
    Center safe;
    using Predicate = bool (*)(int, int);
    using Search = bool (*)(Center*, const Center*, int, Predicate, int, bool, int);
    if (At<Search>(npcFindFree)(&safe, &pos, 2, At<Predicate>(npcWalkable), 0, true, 0)) {
        auto table = *reinterpret_cast<const u32* const*>(npc);
        reinterpret_cast<bool (*)(u8*, u8, const Center*, u16)>(table[0xb8 / 4])(
            npc, 7, &safe, *reinterpret_cast<const u16*>(npc + 0x2e));
    }
}
void StepVillager(u8* move, bool falling) {
    auto update = At<void (*)(u8*, bool)>(npcStep);
    auto* npc = *reinterpret_cast<u8**>(move + 0x28);
    if (!managedScene || displays.empty() || !npc ||
        (*reinterpret_cast<const u32* const*>(npc))[0x30 / 4] != sites[villagerDraw] || !IsTown() ||
        !Offline()) {
        update(move, falling);
        return;
    }
    auto& pos = *reinterpret_cast<Center*>(npc + 0x14);
    if (managedStage == 0 && CurrentStage() == 0) {
        // AcNpc::Calc applies body pushes before NpcMove::Update.
        const auto& before = *reinterpret_cast<const Center*>(npc + 0x20);
        update(move, falling);
        const Center proposed = pos;
        ConstrainStep(&pos, &before, 15.5f, true);
        auto& velocity = *reinterpret_cast<Center*>(npc + 0x93c);
        if (pos.x != proposed.x)
            velocity.x = 0;
        if (pos.z != proposed.z)
            velocity.z = 0;
        RecoverVillager(npc, pos);
        return;
    }
    const Center before = pos;
    update(move, falling);
    if (before.x == pos.x && before.z == pos.z)
        return;
    auto toUnit = At<void (*)(int*, int*, const Center*)>(worldToUnit);
    int oldX, oldZ, x, z;
    toUnit(&oldX, &oldZ, &before);
    toUnit(&x, &z, &pos);
    auto* display = (x != oldX || z != oldZ) ? AtUnit(x, z, nullptr, 0) : nullptr;
    if (display && (BlocksStep(*display) || At<bool (*)(u32, bool)>(checkOrder)(14, false))) {
        pos.x = before.x;
        pos.z = before.z;
        auto& velocity = *reinterpret_cast<Center*>(npc + 0x93c);
        velocity.x = velocity.z = 0;
    }
}

// A wide object counts once in each 16x16 acre its native tiles occupy.
struct Acres {
    int ids[maxFootprintUnits]{};
    unsigned size{};
    bool contains(int id) const {
        return of_std::find(ids, ids + size, id) != ids + size;
    }
};
int AcreId(int x, int z) {
    return (z / 16) * 16 + x / 16;
}
OF_COMPACT Acres CoveredAcres(const Placement& placement) {
    if (Loose(placement))
        return {{AcreId(placement.x, placement.z)}, 1};
    Footprint footprint{};
    At<void (*)(Footprint*, const Item*, u32)>(makeFootprint)(&footprint, &placement.item,
                                                              placement.rotation);
    const auto units = At<u32 (*)(const Footprint*)>(unitCount)(&footprint);
    Acres result{};
    if (units > maxFootprintUnits)
        return result;
    for (unsigned i = 0; i < units; ++i) {
        auto offset = At<const int* (*)(const Footprint*, u32)>(unitOffset)(&footprint, i);
        int id = AcreId(placement.x + offset[0], placement.z + offset[1]);
        if (!result.contains(id))
            result.ids[result.size++] = id;
    }
    return result;
}
OF_COMPACT bool CanEnterAcre(int id, const Displayed* moving) {
    if (moving && CoveredAcres(moving->placed).contains(id))  // Moving within a full acre is fine.
        return true;
    unsigned count = 0;
    for (const auto& display : displays)
        if (!display.removed && &display != moving && CoveredAcres(display.placed).contains(id) &&
            ++count >= acreLimit)
            return false;
    return true;
}
OF_COMPACT bool AcresHaveRoom(const Placement& target, const Displayed* moving = nullptr) {
    const auto acres = CoveredAcres(target);
    for (unsigned i = 0; i < acres.size; ++i)
        if (!CanEnterAcre(acres.ids[i], moving))
            return false;
    return acres.size != 0;
}

OF_COMPACT bool FlatUnit(int x, int z) {
    auto* field = getField();
    if (!field || unsigned(x) > 255 || unsigned(z) > 255)
        return false;
    auto* block = At<void* (*)(void*, int, int)>(jumpBlock)(field, x / 16, z / 16);
    return block && At<bool (*)(void*, int, int)>(flatUnit)(block, x % 16, z % 16);
}

bool insideDisplay{};

bool ClearMotion(const Center& from, const Center& to) {
    alignas(8) u8 test[0x4c]{};
    At<void (*)(void*)>(moveInit)(test);
    const u32 mask = At<u32 (*)()>(moveMask)();
    At<void (*)(void*, const Center*, const Center*, u32, float, u32, u32, u32)>(moveTest)(
        test, &to, &from, 0, 15.f, 1, mask, 0);
    return !At<bool (*)(const void*, u32)>(moveHit)(test, 15);
}

// Main Street's two pavement attributes have flag 01 and lack PUT flag
// 02. Their foreground is still real and must remain empty. Query the
// current Field instead of substituting the village's persistent Field.
bool checkingFurniture{};
bool FurnitureEmpty(const Item* item) {
    return At<bool (*)(const Item*)>(emptyFg)(item) ||
           (item->ID == 0x9d && (checkingFurniture || insideDisplay || held) && managedScene &&
            CurrentStage() == managedStage && RenderSession());
}
bool StreetPaving(int x, int z) {
    if (!managedScene || managedStage != Street || CurrentStage() != Street || !FlatUnit(x, z))
        return false;
    const u8 attr = At<u8 (*)(int, int, u8)>(unitAttribute)(x, z, 0);
    if (attr != 0xba && attr != 0xfc)
        return false;
    const auto* fg = At<const Item* (*)(void*, int, int, u8)>(fieldFg)(getField(), x, z, 0);
    return fg && (fg->ID == 0x9d || At<bool (*)(const Item*)>(emptyFg)(fg)) &&
           At<u32 (*)(u8, u8, u8)>(lockedSpot)(x, z, Street) == ~0u;
}

Placement* surfaceRequest{};
OF_COMPACT Displayed* Support(int x, int z);
bool OutdoorPlaceFloor(int x, int z, u8 field) {
    // CheckPlace asks for PUT terrain on every footprint cell. On Street,
    // island and AutoCamp the surface is the player's table, independent
    // of paving or ground permissions. Keep all other native checks.
    if (!field && managedStage && surfaceRequest && Support(x, z))
        return true;
    if (OF_ORIGINAL(placeFloorCall, bool, x, z, field))
        return true;
    return !field && insideDisplay && managedStage == Street && FurnitureEditAllowed() &&
           StreetPaving(x, z);
}

using TileLookup = u8* (*)(void*, int, int, u32);
TileLookup tileLookup{};

OF_COMPACT bool CurrentCell(const Displayed& display, int x, int z) {
    // 0x576354 caches the transformed footprint at AcFtr+0x684.
    if (!display.actor || display.actor[0x5f8] != 2)
        return false;
    const auto* tiles = reinterpret_cast<const int*>(display.actor + 0x684);
    if (unsigned(tiles[0]) > maxFootprintUnits)
        return false;
    for (int i = 0; i < tiles[0]; ++i)
        if (tiles[5 + 2 * i] == x && tiles[6 + 2 * i] == z)
            return true;
    return false;
}

bool ClearFurnitureUnit(int x, int z, const Displayed* moving = nullptr) {
    const bool pavement = managedStage == Street && StreetPaving(x, z);
    if (pavement || Campground(managedStage)) {
        // A swept rotation may contain the actor's own starting cells.
        if (moving && CurrentCell(*moving, x, z))
            return true;
        if (!pavement) {
            // The native lookup at 4E943C uses the grid literal at 4E9558.
            // Include the campground shop's own actors, even walk-through ones.
            auto* grid = *reinterpret_cast<void* const*>(sites[stateLookup] + 0x11c);
            if (!grid || !FlatUnit(x, z) || tileLookup(grid, x, z, 0))
                return false;
        }
        Center center{};
        At<void (*)(Center*, int, int)>(groundCenter)(&center, x, z);
        Center from = center;
        from.x += moving && CurrentCell(*moving, x - 1, z) ? 1.f : -1.f;
        if (!ClearMotion(from, center))
            return false;
        from = center;
        from.z += moving && CurrentCell(*moving, x, z - 1) ? 1.f : -1.f;
        if (!ClearMotion(from, center))
            return false;
        if (pavement)
            return true;
    }
    // Native DISPLAY (0x5cec3c) explicitly requires the village field.
    // PUT uses the same floor test as CheckPlace. Keep the slope test too.
    const bool town = managedStage == 0;
    checkingFurniture = true;
    // The last argument adds a proximity veto for other players. Existing
    // furniture is already placed, even if a visitor stands next to it.
    const bool allowed = At<bool (*)(int, int, u8, u32, bool)>(canDisplay)(x, z, managedStage,
                                                                           town ? 2 : 0, Offline());
    checkingFurniture = false;
    return allowed && (town || FlatUnit(x, z)) &&
           At<u32 (*)(u8, u8, u8)>(lockedSpot)(x, z, managedStage) == ~0u;
}

bool FitsGround(const Placement& arg, int playerX, int playerZ, const Displayed* except = nullptr) {
    Footprint footprint{};
    At<void (*)(Footprint*, const Item*, u32)>(makeFootprint)(&footprint, &arg.item, arg.rotation);
    const auto count = At<u32 (*)(const Footprint*)>(unitCount)(&footprint);
    if (!count || count > maxFootprintUnits)
        return false;
    const auto center = At<void (*)(Center*, int, int)>(groundCenter);
    Center player{};
    center(&player, playerX < 0 ? arg.x : playerX, playerZ < 0 ? arg.z : playerZ);
    for (u32 i = 0; i < count; ++i) {
        const auto offset = At<const int* (*)(const Footprint*, u32)>(unitOffset)(&footprint, i);
        int x = arg.x + offset[0], z = arg.z + offset[1];
        if (static_cast<unsigned>(x) > 255 || static_cast<unsigned>(z) > 255 ||
            (x == playerX && z == playerZ) || Occupied(x, z, except) ||
            !ClearFurnitureUnit(x, z, except))
            return false;
        Center tile{};
        center(&tile, x, z);
        if (tile.y != player.y)
            return false;
    }
    return true;
}

OF_COMPACT bool IsDesign(const Item& item) {
    return item.ID == 0x33a8 || (item.ID >= 0x33aa && item.ID <= 0x33b4);
}
OF_COMPACT bool Eligible(const Item& item) {
    if (IsDesign(item))
        return false;
    if (item.ID < 0x2000 || item.ID > 0x372a)
        return false;
    const auto* entry = At<const u8* (*)(const Item*)>(itemParam)(&item);
    return entry && At<bool (*)(const u8*)>(factoryAccepts)(entry) &&
           !At<bool (*)(const u8*)>(wallItem)(entry);
}

// BsFtrMgr::IsUnitReachable skips adjacent units. Run its MoveTest
// directly for a one-unit retreat, including the native MoveBg bodies.
bool WalkStep(int x, int z, int tx, int tz, Center& to) {
    if (unsigned(tx) > 255 || unsigned(tz) > 255 || !getField() ||
        !At<const Item* (*)(void*, int, int, u8)>(fieldFg)(getField(), tx, tz, 0) ||
        At<u32 (*)(u8, u8, u8)>(lockedSpot)(tx, tz, managedStage) != ~0u || !FlatUnit(tx, tz))
        return false;
    if (auto* display = AtUnit(tx, tz, nullptr, 0); display && BlocksStep(*display))
        return false;
    Center from{};
    auto center = At<void (*)(Center*, int, int)>(groundCenter);
    center(&from, x, z);
    center(&to, tx, tz);
    const auto* player = localPlayer(4, true);
    if (!player || from.y != to.y)
        return false;
    of_std::memcpy(&from, player + 0x14, sizeof(from));
    if (of_std::fabs(from.y - to.y) > 1.f)
        return false;
    return ClearMotion(from, to);
}

struct StepAside {
    u8* player;
    Center start, end;
};
StepAside pendingStep{};

using SearchPlace = int (*)(Placement*, const Item*, u32);
SearchPlace searchPlace{};
#include "tabletop.inc"
#include "table_motion.inc"

// Keep VFP in ARM code while the placement search runs in Thumb.
bool LevelMotion(const Center& from, const Center& to) {
    return from.y == to.y && ClearMotion(from, to);
}
OF_COMPACT int PrepareFurniture(Placement& arg, const Item& item) {
    pendingStep = {};
    Scene scene{};
    if (!managedScene || !ReadScene(scene) || scene.stage != managedStage || !scene.manager ||
        !scene.linked || !getField() || !FurnitureEditAllowed() || At<bool (*)()>(saving)())
        return 4;

    int playerX = 0, playerZ = 0;
    using PlayerTile = bool (*)(int*, int*, u8, bool);
    if (!At<PlayerTile>(playerTile)(&playerX, &playerZ, 4, true))
        return 4;
    auto player = localPlayer(4, true);
    if (!player)
        return 4;
    const auto* entry = At<const u8* (*)(const Item*)>(itemParam)(&item);
    if (!entry || !At<bool (*)(const u8*)>(factoryAccepts)(entry) ||
        At<bool (*)(const u8*)>(wallItem)(entry))
        return 4;
    // FurnitureEditAllowed above also covers a host alone in this area.
    if (insideDisplay && SurfaceKind(item) - 2 <= 1) {
        surfaceRequest = &arg;
        int result = searchPlace(&arg, &item, 0);
        surfaceRequest = nullptr;
        if (!result && arg.layer == 1 && arg.item == item)
            return 0;
    }
    const unsigned yaw = *reinterpret_cast<const u16*>(player + 0x2e);
    const int facing = ((yaw + 0x2000) >> 14) & 3;
    constexpr int dx[] = {0, 1, 0, -1}, dz[] = {1, 0, -1, 0};
    // Literal pool of fgobj::FindPlaceableUnitAroundPlayer. Follow the
    // game's eight-direction order even when an added actor blocks its pick.
    const auto* order = *reinterpret_cast<const int* const*>(sites[findUnit] + 0x2f0);
    const auto* offsets = *reinterpret_cast<const signed char* const*>(sites[findUnit] + 0x2f4);
    order += 9 * (((yaw + 0x1000) >> 13) & 7);
    using Check = int (*)(Placement*, int, int, u8, const Item*, u8, int, int, u32, u32);
    bool full = false;
    auto tryTile = [&](int x, int z, int standX, int standZ, unsigned direction) {
        if (unsigned(x) > 255 || unsigned(z) > 255)
            return false;
        const unsigned placementTurns[] = {0u, 2u, 1u, 3u};
        for (unsigned turn : placementTurns) {
            const u8 rotation = (direction + 2 + turn) & 3;
            Footprint footprint{};
            At<void (*)(Footprint*, const Item*, u32)>(makeFootprint)(&footprint, &item, rotation);
            const u32 units = At<u32 (*)(const Footprint*)>(unitCount)(&footprint);
            for (u32 i = 0; i < units && units <= maxFootprintUnits; ++i) {
                const auto offset =
                    At<const int* (*)(const Footprint*, u32)>(unitOffset)(&footprint, i);
                const int ax = x - offset[0], az = z - offset[1];
                if (unsigned(ax) > 255 || unsigned(az) > 255)
                    continue;
                if (At<Check>(checkPlace)(&arg, ax, az, rotation, &item, 0, standX, standZ,
                                          direction, 0) ||
                    arg.item != item || arg.layer || arg.x != ax || arg.z != az || arg.type != 1 ||
                    !FitsGround(arg, standX, standZ))
                    continue;
                if (AcresHaveRoom(arg))
                    return true;
                full = true;
            }
        }
        return false;
    };
    for (unsigned i = 1; i < 9; ++i) {
        const int slot = order[i];
        if (unsigned(slot) >= 9)
            return 4;
        const int ox = offsets[slot], oz = offsets[9 + slot];
        const int tx = playerX + ox, tz = playerZ + oz;
        const int dir = ox && oz ? facing : oz > 0 ? 0 : ox > 0 ? 1 : oz < 0 ? 2 : 3;
        if (unsigned(tx) <= 255 && unsigned(tz) <= 255 &&
            At<bool (*)(int, int, const Center*)>(outdoorReach)(
                tx, tz, reinterpret_cast<const Center*>(player + 0x14)) &&
            At<bool (*)(int, int, int, int)>(unitReach)(playerX, playerZ, tx, tz) &&
            tryTile(tx, tz, playerX, playerZ, dir))
            return 0;
    }
    // Extend the search in the native directional order on Main Street.
    // Check every intervening step, so a farther anchor cannot jump a wall.
    if (managedStage == Street) {
        bool blocked[9]{};
        for (int radius = 1; radius <= 4; ++radius)
            for (unsigned i = 1; i < 9; ++i) {
                if (blocked[i])
                    continue;
                const int slot = order[i], ox = offsets[slot], oz = offsets[9 + slot];
                const int tx = playerX + radius * ox, tz = playerZ + radius * oz;
                if (unsigned(tx) > 255 || unsigned(tz) > 255 || !FlatUnit(tx, tz)) {
                    blocked[i] = true;
                    continue;
                }
                Center from{}, to{};
                auto center = At<void (*)(Center*, int, int)>(groundCenter);
                center(&from, tx - ox, tz - oz);
                center(&to, tx, tz);
                if (!LevelMotion(from, to)) {
                    blocked[i] = true;
                    continue;
                }
                if (radius == 1 || Occupied(tx, tz) || !ClearFurnitureUnit(tx, tz))
                    continue;
                const int dir = ox && oz ? facing : oz > 0 ? 0 : ox > 0 ? 1 : oz < 0 ? 2 : 3;
                if (tryTile(tx, tz, playerX, playerZ, dir))
                    return 0;
            }
    }
    // The current square is last. Reserve a reachable exit outside the
    // complete footprint before asking CheckPlace about the vacated unit.
    const int alternativeTurns[] = {2, 1, 3, 0};
    for (int turn : alternativeTurns) {
        int dir = (facing + turn) & 3;
        int tx = playerX + dx[dir], tz = playerZ + dz[dir];
        Center exit{};
        if (!WalkStep(playerX, playerZ, tx, tz, exit) ||
            !tryTile(playerX, playerZ, tx, tz, (dir + 2) & 3))
            continue;
        Center start{};
        of_std::memcpy(&start, player + 0x14, sizeof(start));
        pendingStep = {player, start, exit};
        return 0;
    }
    if (!full)
        OSD::Notify(Utils::Format("No clear footprint around tile %d, %d", playerX, playerZ));
    return full ? 1 : 4;
}

// Vapecord Inventory::Opened and Game::BaseInvPointer, matched USA profile.
OF_COMPACT bool PocketsClosed() {
    u32 base, menu;
    u8 kind, open;
    if (!Process::Read32(OF_menuRoot, base))
        return false;
    if (!base)
        return true;
    if (!Process::Read32(base + 0xc, menu))
        return false;
    return !menu || (Process::Read8(menu + 0x24, kind) && kind == 0 &&
                     Process::Read8(menu + 0x1ec0 + 0x8419, open) && open == 0);
}

using WorldLookup = u8* (*)(void*, const Center*, u32);
WorldLookup worldLookup{};
using GyroidCommand = void (*)(u32, int, int, u32, u32);
GyroidCommand gyroidCommand{};
using KindTest = bool (*)(u32, u32);
KindTest isStageKind{};

OF_COMPACT u8* DisplayAt(int x, int z, u32 layer) {
    auto* display = AtUnit(x, z, nullptr, layer);
    auto* a = display && !display->retiring ? display->actor : nullptr;
    return a && a[14] == 1 && !a[15] && a[0x5f8] == 2 ? a : nullptr;
}

Hook seatHooks[bedFloorCall - seatFront + 1];
// Both BL sites share the stage predicate. The gateway branches without
// linking, so LR identifies the caller before any native call is made.
extern "C" __attribute__((naked)) void BedEntryCall() {
    asm volatile("mov r0,r8\nmov r1,r4\nmov r2,r7\nmov r3,r5\nb OutdoorSeatEntry");
}
extern "C" OF_COMPACT bool OutdoorSeatEntry(u8* actor, u8* contact, u8* chair, u8* chairContact) {
    const bool bed = reinterpret_cast<u32>(__builtin_return_address(0)) == sites[bedEntry] + 4;
    if (!bed) {
        actor = chair;
        contact = chairContact;
    }
    const bool native = OF_ORIGINAL(bedEntry, bool);
    if (!Campground(managedStage) || !contact || !ActiveDisplay(actor) || actor[14] != 1 ||
        actor[15] || actor[0x5f8] != 2)
        return native;
    // Retain both non-stage locks from 4E1518.
    auto* check = reinterpret_cast<const u8*>(OriginalCall(bedEntry));
    if (!native && ((*reinterpret_cast<const u8* const*>(check + 0x50))[3] ||
                    (**reinterpret_cast<const u8* const*>(check + 0x54) & 0x20)))
        return false;
    // Bed 6318D4 submits contact+44. Chair 18CE68 copies contact+32
    // for 5C5DF8, which requests the native sit action 0x79.
    *reinterpret_cast<float*>(contact + (bed ? 48 : 36)) =
        *reinterpret_cast<const float*>(actor + 0x18);
    return true;
}
// 7609FC transforms both side probes through AcFtr+548. 631714 selects
// the closer one, then 631720 checks the indoor grid. For AutoCamp use
// the actual outdoor cell and retain 57384C's player/NPC clearance test.
extern "C" __attribute__((naked)) void BedFloorCall() {
    asm volatile("mov r2,r8\nb OutdoorBedFloor");
}
extern "C" bool OutdoorBedFloor(int x, int z, u8* actor) {
    if (OF_ORIGINAL(bedFloorCall, bool, x, z))
        return true;
    if (!Campground(managedStage) || !ActiveDisplay(actor) || !FlatUnit(x, z))
        return false;
    auto* display = Owner(actor);
    auto* grid = *reinterpret_cast<void* const*>(sites[stateLookup] + 0x11c);
    if (!grid || tileLookup(grid, x, z, 0) || Occupied(x, z, display))
        return false;
    if (CurrentCell(*display, x, z))
        return true;
    int px, pz;
    Center to{};
    return At<bool (*)(int*, int*, u8, bool)>(playerTile)(&px, &pz, 4, true) &&
           WalkStep(px, pz, x, z, to) && to.y == *reinterpret_cast<const float*>(actor + 0x18);
}
// The outdoor furniture banks do not populate the indoor unit grid.
// Only substitute live placements while the local player is sitting on one.
// Native code still decides seat restrictions, passability, height and NPCs.
u8* SeatAt(void* grid, int x, int z, u32 layer) {
    if (managedScene && !layer && CurrentStage() == managedStage && RenderSession()) {
        const auto* player = localPlayer(4, false);
        if (player && player[0x1a9] == 0x7c) {
            int sx, sz;
            At<void (*)(int*, int*, const Center*)>(worldToUnit)(
                &sx, &sz, reinterpret_cast<const Center*>(player + 0x14));
            if (auto* seat = DisplayAt(sx, sz, 0)) {
                if (x == sx && z == sz)
                    return seat;
                if (auto* other = DisplayAt(x, z, 0))
                    return other;
            }
        }
    }
    return tileLookup(grid, x, z, layer);
}

u8* SwitchAt(void* manager, const Center* point, u32 layer) {
    if (managedScene && IsTown() && layer <= 1 && point && RenderSession() &&
        !At<bool (*)()>(saving)()) {
        int x, z;
        At<void (*)(int*, int*, const Center*)>(worldToUnit)(&x, &z, point);
        // ForwardSwitch passes the same ground-level point for both layers.
        auto* base = DisplayAt(x, z, 0);
        if (base && of_std::fabs(point->y - *reinterpret_cast<const float*>(base + 0x18)) <= 1.f) {
            if (!layer)
                return base;
            if (auto* top = DisplayAt(x, z, 1))
                return top;
        }
    }
    return worldLookup(manager, point, layer);
}

// Both the forward lookup and the grip-release lookup call this mutating
// native predicate. Keep probe calls read-only, and consume a tap only once.
bool actionProbe{};
bool (*nativeToggle)(u8*){};
struct GyroidTarget {
    u8* actor{};
    int x{}, z{};
    u32 layer{};
};
GyroidTarget gyroidTarget;
OF_COMPACT void StartGyroid(Displayed& display, u32 beat) {
    const auto previous = gyroidTarget;
    const auto& placement = display.placed;
    gyroidTarget = {display.actor, placement.x, placement.z, placement.layer};
    gyroidCommand(managedStage, placement.x, placement.z, placement.layer, beat);
    gyroidTarget = previous;
}

OF_COMPACT void CommitSwitch(Displayed& display);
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
// ModuleFtr AcFtrRemakeOrgel. Check both relocated class methods relative
// to the live vtable and the sound object's executable play entry.
OF_COMPACT bool IsOrgel(const u8* actor) {
    const auto* v = *reinterpret_cast<const u32* const*>(actor);
    if (v[38] + OF_orgelTable - OF_orgel0 != (u32)v || v[45] + OF_orgelTable - OF_orgel1 != (u32)v)
        return false;
    auto* sound = *reinterpret_cast<const u32* const* const*>(actor + 0x300);
    return sound && (*sound)[0x8c / 4] == sites[orgelPlay];
}
// Only reached for a bound lp_m material. The indoor stage predicate
// skips Set outdoors, but Update and the material submission still run.
// Drive the next native fade here without touching the room light registry.
extern "C" void LampColor();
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

u8* finishingSwitch{};
OF_COMPACT __attribute__((noinline)) bool ToggleFromInputImpl(u8* actor);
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
    if (actor[0x7a5] && actor[0x7a3] <= 1 && !Offline()) {
        display->power = actor[0x7a3] + 1;
        CommitSwitch(*display);
    }
    ofBoot[9] = 0x610 | (display->placed.layer << 1) | (actor[0x7a3] & 1);
    display->switchConsumed = grip->switchConsumed = true;
    display->releaseArmed = grip->releaseArmed = false;
    return true;
}

// The native gyroid command counts playing actors and applies the sound engine's
// voice limit before it dispatches the chosen actor state at the requested tile.
void RunGyroid(u32 stage, int x, int z, u32 layer, u32 beat) {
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

OF_COMPACT void StreamDisplays();

bool (*freeRoamInputCheck)(){};
bool FreeRoamInput() {
    return freeRoamInputCheck();
}

// Ground records are independent of displayed actors. Only watch cells touched
// by a validated native FG request. The queue can finish several frames later.
struct GroundWatch {
    u8 x, z;
    u16 frames;
    Item before;
};
GroundWatch watches[32]{};
void* groundField{};
bool ExtraGround() {
    return managedStage == Street || Campground(managedStage);
}
Item* GroundCell(int x, int z) {
    return At<Item* (*)(void*, int, int, u8)>(fieldFg)(groundField, x, z, 0);
}
storage::Record* guestDrops{};
unsigned guestDropCount{};
const storage::Record& GroundRow(unsigned i) {
    return guestScene ? guestDrops[i] : storage::GroundRows()[i];
}
unsigned GroundFree() {
    if (!guestScene)
        return storage::GroundSlot();
    return guestDrops ? guestDropCount : storage::NoSlot;
}
unsigned GroundIndex(int x, int z) {
    const auto count = guestScene ? guestDropCount : storage::Capacity;
    for (unsigned i = 0; i < count; ++i) {
        const auto& row = GroundRow(i);
        if (row.active && row.rotation == managedStage && row.x == x && row.z == z)
            return i;
    }
    return storage::NoSlot;
}
OF_COMPACT bool LoadGround(void* field) {
    if (!field || !ExtraGround() || !managedScene || CurrentStage() != managedStage ||
        field != getField())
        return false;
    if (guestScene)
        return field == groundField && guestDrops && AssignedToVisit();
    if (!Offline() && !VisitingHost())
        return false;
    if (field == groundField)
        return true;
    const auto* garden = At<const u64* (*)()>(gardenSave)();
    if (!garden || At<bool (*)()>(saving)() ||
        !storage::OpenGround(Campground(managedStage), *garden))
        return false;
    groundField = field;
    for (const auto& row : storage::GroundRows().rows) {
        if (!row.active || row.rotation != managedStage)
            continue;
        auto* cell = GroundCell(row.x, row.z);
        if (cell && cell->ID == 0x7ffe && !Occupied(row.x, row.z) &&
            At<u32 (*)(u8, u8, u8)>(lockedSpot)(row.x, row.z, managedStage) == ~0u)
            *cell = Item(row.id, row.flags);
    }
    return true;
}
// Only mirror successful native FG writes. Guests keep a volatile list
// for pickup/shop checks and can never write the host's items to their save.
bool MirrorGround(unsigned i, u8 x, u8 z, const Item& cell) {
    const bool empty = At<bool (*)(const Item*)>(emptyFg)(&cell);
    if (empty && i == storage::NoSlot)
        return true;
    if (i == storage::NoSlot)
        i = GroundFree();
    if (i >= storage::Capacity)
        return false;
    storage::Record row{};
    if (!empty)
        row = {cell.ID, cell.Flags, x, z, u8(managedStage), 1};
    if (!guestScene)
        return storage::SetGround(i, row);
    if (empty)
        guestDrops[i] = guestDrops[--guestDropCount];
    else {
        guestDrops[i] = row;
        if (i == guestDropCount)
            ++guestDropCount;
    }
    return true;
}
OF_COMPACT bool SyncGround() {
    if (!groundField || !LoadGround(groundField))
        return true;
    for (auto& watch : watches) {
        if (!watch.frames)
            continue;
        const auto* cell = GroundCell(watch.x, watch.z);
        --watch.frames;
        if (!cell || cell->ID == 0xffff || *cell == watch.before)
            continue;
        if (!MirrorGround(GroundIndex(watch.x, watch.z), watch.x, watch.z, *cell))
            return false;
        watch.frames = 0;
    }
    return true;
}
// The top two bits of real flower flags belong to the garden (including
// watering). Keep rotations in inactive, tagged sidecar rows instead.
// This index holds row numbers only. Never retain field object pointers.
u16 flowerIndex[256];
u32 flowerGrip{};
struct FlowerTurn {
    u8 x, z, ticks;
    s8 direction;
} flowerTurn{};
extern "C" bool FlowerModelsEnabled();
bool flowerRefreshPending{};
extern "C" void FlowerModeChanged() {
    flowerGrip = 0;
    flowerTurn = {};
    flowerRefreshPending = true;
}

// The first matrix is built before ObjectBase::SetSortKey. Check the bound
// CGFX model instead, including when a missing alias fell back to a native flower.
OF_COMPACT bool UsesFlowerModel(const u8* object) {
    const auto* instance = *reinterpret_cast<const u8* const*>(object + 0x5c);
    if (!instance)
        return false;
    const auto* model = *reinterpret_cast<const u32* const*>(instance + 8);
    if (!model || model[1] != 0x4c444d43) // CMDL
        return false;
    // stage_flowers.py puts each mlw_ name directly after its cloned model.
    constexpr unsigned nameOffset = 0x664;
    return model[3] == nameOffset - 12 && model[nameOffset / 4] == 0x5f776c6d;
}
u8 FlowerBucket(int x, int z) {
    return u8(31 * x + z);
}
bool Flower(const Item* item) {
    return item && !(item->Flags & 0x8000) && At<bool (*)(const Item*)>(flowerKind)(item);
}
unsigned FlowerSlot(int x, int z) {
    // One hit or miss in the common case. Only a colliding bucket
    // needs a scan, starting with its first saved row.
    const u16 hint = flowerIndex[FlowerBucket(x, z)];
    if (!hint)
        return storage::NoSlot;
    const auto& rows = storage::Rows();
    const unsigned first = (hint & 0x7fff) - 1;
    const unsigned end = hint & 0x8000 ? rows.size() : first + 1;
    for (unsigned i = first; i < end; ++i) {
        const auto& record = rows[i];
        if (record.x == x && record.z == z && record.flags == storage::FlowerTag + managedStage &&
            storage::FlowerRow(record))
            return i;
    }
    return storage::NoSlot;
}
void IndexFlower(unsigned i) {
    const auto& record = storage::Rows()[i];
    auto& first = flowerIndex[FlowerBucket(record.x, record.z)];
    if (!first)
        first = i + 1;
    else if (first != i + 1)
        first = 0x8000 | of_std::min<unsigned>(first & 0x7fff, i + 1);
}
using FieldMatrix = void (*)(u8*, bool, float);
FieldMatrix nativeFieldMatrix{};
const Placement* creatingLoose{};
extern "C" void CampShift();
// Native campground stock is displayed half a tile east of its cell.
// Select ordinary outdoor coordinates only for our own foreground items.
extern "C" OF_COMPACT bool OutdoorCampShift(const Item* item, u32 stage, int x, int z) {
    if (managedScene && stage == managedStage && Campground(stage) && unsigned(x) < 256 &&
        unsigned(z) < 256) {
        auto* top = AtUnit(x, z, nullptr, 1);
        if (top && Loose(top->placed) && top->placed.item == *item)
            return false;
        if (groundField && groundField == getField()) {
            const auto i = GroundIndex(x, z);
            if (i != storage::NoSlot) {
                const auto& row = GroundRow(i);
                const Item stored(row.id, row.flags);
                if (stored == *item)
                    return false;
                // Bumping a tree creates a separate stump with its own item ID.
                // Its parent still occupies the saved foreground cell.
                const auto* cell = GroundCell(x, z);
                if (cell && *cell == stored)
                    return false;
            }
            // Throw setup can precede the field write. Pickup may already
            // have cleared the saved record when it samples the position.
            for (const auto& watch : watches)
                if (watch.frames && watch.x == x && watch.z == z &&
                    (watch.before.ID == 0x7ffe || watch.before == *item))
                    return false;
        }
    }
    return OF_ORIGINAL(campShift, bool, 0x10000000u, stage);
}
OF_COMPACT void LoosePosition(Center& out, const Placement& placement) {
    At<void (*)(Center*, const Item*, int, int, bool)>(objectPosition)(
        &out, &placement.item, placement.x, placement.z, true);
}
void FlowerMatrix(u8* obj, bool mode, float height) {
    // Add the saved angle only while the game builds this frame's matrix.
    const auto* tile = reinterpret_cast<const int*>(obj + 0x28);
    if (creatingLoose && tile[0] == creatingLoose->x && tile[1] == creatingLoose->z &&
        *reinterpret_cast<const Item*>(obj + 0x64) == creatingLoose->item) {
        LoosePosition(*reinterpret_cast<Center*>(obj + 0x40), *creatingLoose);
        *reinterpret_cast<u16*>(obj + 0x6e) = LooseYaw(*creatingLoose);
        return nativeFieldMatrix(obj, mode, height);
    }
    const auto& turn = flowerTurn;
    const bool turning = turn.ticks && tile[0] == turn.x && tile[1] == turn.z;
    if (!storageReady || !managedScene || guestScene ||
        (!turning && !flowerIndex[FlowerBucket(tile[0], tile[1])]) ||
        CurrentStage() != managedStage || !FlowerModelsEnabled() ||
        !Flower(reinterpret_cast<const Item*>(obj + 0x64)) || !UsesFlowerModel(obj))
        return nativeFieldMatrix(obj, mode, height);
    const auto i = FlowerSlot(tile[0], tile[1]);
    auto& yaw = *reinterpret_cast<u16*>(obj + 0x6e);
    const u16 saved = yaw;
    if (i != storage::NoSlot)
        yaw += (storage::Rows()[i].rotation & 3) << 14;
    if (turning)
        yaw -= turn.direction * turn.ticks * 1024;
    nativeFieldMatrix(obj, mode, height);
    yaw = saved;
}
u8* FlowerObject(int x, int z) {
    auto* area = ShownArea();
    if (!area)
        return nullptr;
    auto* obj = At<u8* (*)(const u8*, int, int)>(fieldObject)(area - 0x354c, x, z);
    return obj && Flower(reinterpret_cast<const Item*>(obj + 0x64)) ? obj : nullptr;
}
void RefreshFlower(int x, int z) {
    if (auto* obj = FlowerObject(x, z))
        FlowerMatrix(obj, false, 0.f);
}

// Rebuild cached transforms once on the field thread after a Census toggle.
// Keep the saved rows indexed so pickup and trampling can still clear them.
OF_COMPACT void RefreshFlowerAngles() {
    flowerRefreshPending = false;
    if (!storageReady || guestScene)
        return;
    const auto* area = ShownArea();
    if (!area)
        return;
    // fieldObject walks the active list at field + 0x35a4, linked at object + 8.
    for (auto* obj = *reinterpret_cast<u8* const*>(area + (0x35a4 - 0x354c)); obj;
         obj = *reinterpret_cast<u8* const*>(obj + 8)) {
        const auto* tile = reinterpret_cast<const int*>(obj + 0x28);
        if (flowerIndex[FlowerBucket(tile[0], tile[1])] &&
            Flower(reinterpret_cast<const Item*>(obj + 0x64)))
            FlowerMatrix(obj, false, 0.f);
    }
}

OF_COMPACT void RestorePlacements();
OF_COMPACT void UpdateVisitScene();

int ManagerCalc(void* manager) {
    const int result = OF_ORIGINAL(managerCalc, int, manager);
    if (!managedScene || CurrentStage() != managedStage)
        return result;
    if (!audioAttempted && IsTownManager(manager))
        LoadMovementAudio();
    if (groundField)
        SyncGround();
    if (IsTownManager(manager) && !At<bool (*)()>(saving)()) {
        UpdateVisitScene();
        if (flowerRefreshPending)
            RefreshFlowerAngles();
    }
    if (!displays.empty() && IsTownManager(manager))
        StreamDisplays();
    if (IsTownManager(manager) && !guestScene && (Offline() || VisitingHost()) &&
        !At<bool (*)()>(saving)())
        storage::Tick();
    if (status.load() == Status::Loading && IsTownManager(manager))
        status.store(Status::Ready);
    return result;
}
struct Matrix34 {
    float rows[3][4];
};
struct Angles {
    s16 x, y, z;
};
using SetMatrix = void (*)(void*, const Matrix34*);
using MakeOutdoorMatrix = void (*)(Matrix34*, const Center*, const Angles*);
using SetScale = void (*)(void*, const Center*);
SetMatrix setMatrix{};
SetScale setScale{};
MakeOutdoorMatrix makeOutdoorMatrix{};

// Both hook sites receive the primary TransformNode embedded at AcFtr + 0x1b4.
// Process + 8 still references our creation argument in the user's town state.
const u8* OwnedActor(void* model) {
    const auto* actor = static_cast<const u8*>(model) - 0x1b4;
    if (Owner(actor) && IsTown())
        return actor;
    return nullptr;
}

OF_COMPACT void TurnLoose(const Placement& base);
void SetFurnitureMatrix(void* model, const Matrix34* flat) {
    const u8* actor = OwnedActor(model);
    if (!actor) {
        setMatrix(model, flat);
        return;
    }
    const auto& owner = *Owner(actor);
    if (owner.move.turn)
        TurnLoose(owner.placed);
    if (Campground(managedStage)) {
        // Mirror AutoCamp 0x751ABC..0x751AE8 before the merchandise-only
        // translations. Reuse its uncurved origin and native signed yaw.
        const auto& base = *reinterpret_cast<const Matrix34*>(actor + 0x548);
        Center pos{base.rows[0][3], base.rows[1][3], base.rows[2][3]};
        u16 yaw = *reinterpret_cast<const u16*>(actor + 0x2e);
        yaw += FollowTable(pos, owner, true);
        Matrix34 projected;
        At<void (*)(Matrix34*, const Center*, u16)>(campMatrix)(&projected, &pos, yaw);
        setMatrix(model, &projected);
        return;
    }
    // Preserve the native model origin (including floor-height adjustment).
    // BsGeneralObj::Calc uses this same camera-dependent matrix before SetMatrix.
    Center origin{flat->rows[0][3], flat->rows[1][3], flat->rows[2][3]};
    Angles delta{};
    delta.y = FollowTable(origin, owner, true);
    Matrix34 frame;
    makeOutdoorMatrix(&frame, &origin, &delta);
    Matrix34 curved = frame;
    for (unsigned row = 0; row < 3; ++row) {
        for (unsigned col = 0; col < 3; ++col) {
            curved.rows[row][col] = frame.rows[row][0] * flat->rows[0][col] +
                                    frame.rows[row][1] * flat->rows[1][col] +
                                    frame.rows[row][2] * flat->rows[2][col];
        }
    }
    setMatrix(model, &curved);
}

void DrawFurnitureScale(void* model, const Center* scale) {
    setScale(model, scale);
}

using ActionGate = bool (*)(u32);
using PocketItem = const Item* (*)(u32, u32);
using PocketLock = u32 (*)(u32, u32);
ActionGate originalGate{};
PocketItem pocketItem{};
PocketLock pocketLock{};
using MenuReturn = u32 (*)(u32, u32, u32);
using Display = u32 (*)(u32, const Item*);

using CreateActor = void* (*)(const Placement*);
using DebitSlot = u32 (*)(u32, u32, const Item*, u32, u32);
using PlayerAction = bool (*)(u8*, bool);
using Gate = bool (*)();

MenuReturn menuReturn{};

DebitSlot debitSlot{};
PlayerAction playerAction{};
Gate originalPushGate{};

// The pocket update revalidates this slot on every deferred return.
u32 selectedSlot{};
unsigned recoveryRecord = storage::NoSlot;
bool ReserveRecovery() {
    recoveryRecord = storage::FreeSlot();
    return recoveryRecord != storage::NoSlot;
}
OF_COMPACT storage::Record RowFor(const Displayed& display) {
    const auto& placement = display.placed;
    return {placement.item.ID,
            placement.item.Flags,
            placement.x,
            placement.z,
            (Loose(placement) ? storage::LoosePose(placement.rotation)
                              : storage::Pose(placement.rotation, display.power, placement.layer)),
            static_cast<u8>(1 + display.song)};
}
u32 placementNotices{}, powerNotices{};
OF_COMPACT void RecordPlacement(const Displayed& display) {
    if (guestScene || display.recordSlot == storage::NoSlot)
        return;
    if (display.visitorPower) {
        if (!storage::Ready() || display.recordSlot >= storage::Capacity)
            return;
        // A guest switch is session state. Preserve the saved power even
        // when the owner later moves the same piece.
        auto row = RowFor(display);
        const auto& saved = storage::Rows()[display.recordSlot];
        row.rotation = (row.rotation & ~12u) | (saved.rotation & 12u);
        if (of_std::memcmp(&saved, &row, sizeof(row)) && FurnitureEditAllowed() &&
            storage::Set(display.recordSlot, row) && !Offline())
            placementNotices = 14;
        return;
    }
    if (Offline())
        storage::Set(display.recordSlot, RowFor(display));
    else if (VisitingHost() && storage::Ready() && display.recordSlot < storage::Capacity) {
        // A streamed-in gyroid also reports its existing power. Do not
        // invalidate every guest's snapshot on each identical restore.
        const auto row = RowFor(display);
        const auto old = storage::Rows()[display.recordSlot];
        if (of_std::memcmp(&old, &row, sizeof(row)) && storage::Set(display.recordSlot, row)) {
            const bool same = old.active && old.id == row.id && old.flags == row.flags &&
                              old.x == row.x && old.z == row.z &&
                              !((old.rotation ^ row.rotation) & ~12u);
            if (same)
                PublishPower(row);
            else
                placementNotices = 14;
        }
    }
}
// Only a local restore supplies a writable slot. A visitor still uses
// the same footprint, support, pose and native foreground rules.
OF_COMPACT __attribute__((noinline)) void RestoreRow(const storage::Record& row, unsigned slot) {
    const Item item(row.id, row.flags);
    const bool loose = storage::LooseRow(row);
    if (!loose && !IsDesign(item) && !Eligible(item))
        return;
    const bool layer = row.rotation & storage::Tabletop;
    Placement placement{item, row.x, row.z, u8(row.rotation & 3), u8(layer), u8(loose ? 0xff : 0),
                        {}};
    if (layer ? !FitsSurface(placement) : !FitsGround(placement, -1, -1))
        return;
    auto& display = displays.emplace_back();
    display.placed = placement;
    Index(display);
    display.power = storage::Power(row);
    display.song = row.active - 1;
    display.recordSlot = slot;
    display.firstAppearance = false;
}
// A field manager can tick during arrival, before the player's tile is
// visible. Both local and visiting tables must wait for that same field.
OF_COMPACT __attribute__((noinline)) bool ArrivalReady() {
    int x, z;
    auto* area = ShownArea();
    return area && At<bool (*)(int*, int*, u8, bool)>(playerTile)(&x, &z, 4, true) &&
           At<bool (*)(const u8*, int, int)>(areaContains)(area, x, z);
}
OF_COMPACT void RestorePlacements() {
    const u32 player = At<u32 (*)()>(savePlayer)();
    if (!player || !getField() || !localPlayer(4, false))
        return;
    const auto* id = reinterpret_cast<const u16*>(player + 0x5646);
    const auto* garden = At<const u64* (*)()>(gardenSave)();
    if (!id[0] || !id[11] || !garden)
        return;
    if (!ArrivalReady())  // Wait for the field to finish loading.
        return;
    restored = true;
    // Full save reload while live actors still own their creation arguments:
    // never append a second copy or free native-owned nodes prematurely.
    if (!displays.empty()) {
        storageReady = false;
        return;
    }
    if (ExtraGround())
        LoadGround(getField());
    storageReady = storage::Open(*garden) && storage::Ready() && storage::CheckLegacy(id);
    if (!storageReady) {
        OSD::Notify(Utils::Format("Native furniture save unavailable (0x%08X). See OF SAVE log.",
                                  storage::LastError()));
        return;
    }
    OSD::Notify("Native furniture storage ready");
    const auto& saved = storage::Rows();
    for (auto& hint : flowerIndex)
        hint = 0;
    for (unsigned layer = 0; layer < 2; ++layer)
        for (unsigned i = 0; i < saved.size(); ++i) {
            const auto& row = saved[i];
            if (bool(row.rotation & storage::Tabletop) != layer)
                continue;
            if (storage::FlowerRow(row) && row.flags == storage::FlowerTag + managedStage) {
                auto* cell =
                    At<const Item* (*)(void*, int, int, u8)>(fieldFg)(getField(), row.x, row.z, 0);
                if (Flower(cell)) {
                    IndexFlower(i);
                    if (FlowerModelsEnabled())
                        RefreshFlower(row.x, row.z);
                } else if (cell && Offline())
                    storage::Set(i, {});
            }
            // Later metadata rows still apply when every display slot is used.
            if (displays.full())
                continue;
            if (row.active)
                RestoreRow(row, i);
        }
}
int (*nativeCommit)(bool){};
int SaveFurniture(bool updateSecureValue) {
    const auto* garden = At<const u64* (*)()>(gardenSave)();
    if (!garden)
        return nativeCommit(updateSecureValue);
    const u64 previous = *garden;
    // Verified native 005CB118 increments the 64-bit secure generation and
    // skips zero; 001B99BC invokes it only when updateSecureValue is true.
    u64 next = previous;
    if (updateSecureValue) {
        ++next;
        if (!next)
            ++next;
    }
    if (!SyncGround())  // Include drops in this save too.
        return 8;
    if (!storage::PrepareCommit(previous, next)) {
        OSD::Notify("Native furniture save refused. No furniture commit made.");
        return 8; // Same failure result as the native archive commit routine.
    }
    const int result = nativeCommit(updateSecureValue);
    storage::FinishCommit(result == 1, *garden);
    return result;
}
int ReloadGarden() {
    // 001D4318 is the full garden read call (not a room load). Drop the old
    // RAM/temp session even when reloading the same resident and generation.
    storage::Reset();
    groundField = nullptr;
    for (auto& watch : watches)
        watch = {};
    restored = storageReady = false;
    return reinterpret_cast<int (*)()>(OF_reloadFn)();
}

bool insidePush{};
// Called on successful module unload or on a fresh command list when the
// native loader retained the module. Never free engine-owned actors here.
// The persistent records belong to storage, independently of these nodes.
// Packet 0 is a return-only handler on stock USA 1.5. Guests opt in
// with a unicast request. The wire format contains no pointers or save data
// beyond the active placement records for the requested outdoor stage.
void Retire(Displayed& display);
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
VisitHeader requestsByGuest[4]{};
VisitPage received{};
u32 visitEpoch{}, visitCursor{}, visitRetry{};
// A move never carries an executable command. Invalidate only the matching
// snapshot, then fetch authoritative rows using a fresh epoch. A guest
// entering later requests the current positions without replaying moves.
VisitHeader subscriptions[4]{};
bool pageReady{}, refreshVisit{}, groundPage{}, refreshPower{}, powerPage{};
// Packet 0 carries a bounded set of changed rows. Only the host sends
// tracks. A visitor can request one switch change on an existing device.
constexpr u8 PowerUpdate = 5, SwitchRequest = 6;
VisitPage outgoingPower{};
storage::Record requestedSwitch[4]{};
OF_COMPACT void PublishPower(const storage::Record& row) {
    auto& count = outgoingPower.header.count;
    if (!powerNotices)
        count = 0;
    // Zero rows with an outstanding notice requests a full state refresh.
    if (!powerNotices || count) {
        // A Stop followed by Play can arrive before the next packet flush.
        // Retain one authoritative value per tile and layer.
        for (unsigned i = 0; i < count; ++i) {
            auto& old = outgoingPower.rows[i];
            if (row.x == old.x && row.z == old.z &&
                !((row.rotation ^ old.rotation) & storage::Tabletop)) {
                old = row;
                powerNotices = 14;
                return;
            }
        }
        if (count < PageRows)
            outgoingPower.rows[count++] = row;
        else
            count = 0;
    }
    powerNotices = 14;
}
OF_COMPACT void CommitSwitch(Displayed& display) {
    if (!guestScene) {
        const bool transient = display.visitorPower;
        display.visitorPower = false;
        RecordPlacement(display);
        if (transient && VisitingHost())
            PublishPower(RowFor(display));
        return;
    }
    if (visitCursor != storage::Capacity || display.song || !display.power)
        return;
    outgoingPower.header = {VisitVersion, visitEpoch, 0, 0, u8(managedStage), 1, SwitchRequest, 0};
    outgoingPower.rows[0] = RowFor(display);
}
// If a reused save slot precedes its table on a different page, revisit
// that suffix once. No guest save slots or second placement array.
u16 deferredPage{}; // first missing page cursor + 1, zero if none
bool topsOnly{};
OF_COMPACT void SyncLoose(const Placement&, bool);
void* guestDropHeap{};
extern "C" void FurnitureVisitMessage();
OF_COMPACT __attribute__((noinline)) void ReceiveVisit(u32 sender, const void* data, u32 bytes,
                                                       u32 target, u32 stage);
extern "C" void OutdoorVisitMessage(u32 sender, const void* data, u32 bytes, u32 target,
                                    u32 stage) {
    ReceiveVisit(sender, data, bytes, target, stage);
}
OF_COMPACT void ReceiveVisit(u32 sender, const void* data, u32 bytes, u32 target, u32 stage) {
    // PacketQueue holds its receive lock here. Only copy bounded messages.
    if (!data || sender > 3 || target > 3 || bytes < sizeof(VisitHeader))
        return;
    VisitHeader h;
    of_std::memcpy(&h, data, sizeof(h));
    if (h.version != VisitVersion || !h.epoch || h.reserved || !OutdoorStage(h.stage) ||
        h.cursor >= storage::Capacity || h.count > PageRows ||
        bytes != sizeof(h) + sizeof(storage::Record) * h.count)
        return;
    if (sender && !target &&
        (!h.kind || (h.kind == 3 && (h.stage == Street || Campground(h.stage)))) && !h.count &&
        !h.next && h.stage == stage) {
        requestsByGuest[sender] = h;
    } else if (sender && !target && h.kind == SwitchRequest && h.count == 1 &&
               h.stage == stage && !h.cursor && !h.next && !requestsByGuest[sender].version) {
        of_std::memcpy(&requestedSwitch[sender], static_cast<const u8*>(data) + sizeof(h),
                       sizeof(storage::Record));
        requestsByGuest[sender] = h;
    } else if (!sender && target && (h.kind == PowerUpdate || (h.kind == 2 && !h.count)) &&
               guestScene && h.epoch == visitEpoch && h.stage == managedStage && !h.cursor &&
               !h.next) {
        if (h.kind == 2)
            refreshVisit = true;
        else if (!h.count || pageReady || visitCursor != storage::Capacity)
            refreshPower = true;
        else {
            of_std::memcpy(&received, data, bytes);
            received.header.next = storage::Capacity;
            groundPage = false;
            powerPage = pageReady = true;
        }
    } else if (!sender && target && h.kind == (groundPage ? 4 : 1) && guestScene &&
               h.epoch == visitEpoch && h.stage == managedStage && h.cursor == visitCursor &&
               h.next > h.cursor && h.next <= storage::Capacity && h.next - h.cursor >= h.count &&
               (h.count == PageRows || h.next == storage::Capacity) && !pageReady) {
        of_std::memcpy(&received, data, bytes);
        pageReady = true;
    }
}
OF_COMPACT bool QueueVisit(const u8* queue, u32 target, const VisitHeader* h) {
    const auto* ptr = reinterpret_cast<const u32*>(queue);
    // Never append inside a native packet or consume its last 4 KiB.
    if (queue[0x44] || !ptr[0] || ptr[1] != ptr[2] || ptr[2] - ptr[0] > 0x15800)
        return false;
    At<void (*)(u32, u32, const void*, u32)>(enqueueVisit)(
        0, target, h, sizeof(*h) + sizeof(storage::Record) * h->count);
    return true;
}
OF_COMPACT storage::Area VisitArea(u8 stage) {
    return !stage            ? storage::Area::Field
           : stage == Street ? storage::Area::MainStreet
           : stage == Island ? storage::Area::Island
                             : storage::Area::Camp;
}
OF_COMPACT void ApplyVisitPower(const storage::Record& row) {
    if (!storage::ActivePlacement(row) || storage::LooseRow(row))
        return;
    const bool layer = row.rotation & storage::Tabletop;
    auto* d = AtUnit(row.x, row.z, nullptr, layer);
    if (!d || Loose(d->placed) || d->placed.x != row.x || d->placed.z != row.z ||
        d->placed.item != Item(row.id, row.flags) || d->placed.rotation != (row.rotation & 3))
        return;
    const u8 power = storage::Power(row);
    if (!guestScene) {
        // Never accept a guest's track, transform or inventory change. Check
        // the host's live actor before allowing a switch request.
        auto* actor = DisplayAt(row.x, row.z, layer);
        if (!actor || !power || row.active != 1 || d->song || IsSpeaker(actor) || IsOrgel(actor) ||
            (!actor[0x7a5] && !At<bool (*)(u8*)>(gyroidKind)(actor)))
            return;
    }
    if (d->power == power && d->song == row.active - 1)
        return;
    d->power = power;
    d->song = row.active - 1;
    d->songStart = 0;
    d->restorePower = power != 0;
    d->gyroidLoadDelay = 0;
    if (!guestScene) {
        d->visitorPower = true;
        PublishPower(RowFor(*d));
    }
}
OF_COMPACT __attribute__((noinline)) void ProcessVisitsImpl(u8* queue);
void ProcessVisits(u8* queue) {
    return ProcessVisitsImpl(queue);
}
OF_COMPACT void ProcessVisitsImpl(u8* queue) {
    OF_ORIGINAL(netProcess, void, queue);
    const bool assigned = AssignedToVisit();
    if (!assigned || At<bool (*)()>(saving)()) {
        if (!assigned) {
            placementNotices = powerNotices = 0;
            outgoingPower.header = {};
            for (auto& sub : subscriptions)
                sub = {};
        }
        for (auto& req : requestsByGuest)
            req = {};
        return;
    }
    const unsigned me = At<unsigned (*)()>(localNumber)();
    if (me) {
        if (me > 3 || !guestScene || !managedScene || CurrentStage() != managedStage ||
            refreshVisit)
            return;
        auto& change = outgoingPower.header;
        if (change.kind == SwitchRequest && (change.epoch != visitEpoch || QueueVisit(queue, 0, &change)))
            change = {};
        if (pageReady || visitCursor >= storage::Capacity)
            return;
        if (visitRetry) {
            --visitRetry;
            return;
        }
        VisitHeader req{VisitVersion,     visitEpoch, u16(visitCursor),       0,
                        u8(managedStage), 0,          u8(groundPage ? 3 : 0), 0};
        if (QueueVisit(queue, 0, &req))
            visitRetry = 45;
        return;
    }
    for (unsigned peer = 1; peer < 4; ++peer) {
        auto& sub = subscriptions[peer];
        const u32 bit = 1u << peer;
        if ((placementNotices | powerNotices) & bit) {
            auto* notice = &sub;
            if (!(placementNotices & bit)) {
                notice = &outgoingPower.header;
                notice->version = VisitVersion;
                notice->stage = sub.stage;
                notice->epoch = sub.epoch;
                notice->kind = PowerUpdate;
            }
            if (sub.epoch && sub.stage == managedStage && !QueueVisit(queue, peer, notice))
                continue;
            placementNotices &= ~bit;
            powerNotices &= ~bit;
        }
        auto& req = requestsByGuest[peer];
        if (!req.version)
            continue;
        VisitPage page{};
        auto& h = page.header;
        h = req;
        req = {};
        if (h.kind == SwitchRequest) {
            if (!guestScene && managedScene && sub.epoch == h.epoch && sub.stage == h.stage &&
                h.stage == managedStage && CurrentStage() == managedStage && VisitingHost())
                ApplyVisitPower(requestedSwitch[peer]);
            continue;
        }
        const auto* garden = At<const u64* (*)()>(gardenSave)();
        if (!garden)
            continue;
        const bool ground = h.kind == 3;
        const auto* saved = storage::VisitRows(
            ground ? (h.stage == Street ? storage::Area::StreetDrops : storage::Area::CampDrops)
                   : VisitArea(h.stage),
            *garden);
        if (!saved)
            continue;
        sub = {VisitVersion, h.epoch, 0, 0, h.stage, 0, 2, 0};
        h.kind = ground ? 4 : 1;
        h.next = h.cursor;
        while (h.next < storage::Capacity && h.count < PageRows) {
            const auto& row = (*saved)[h.next++];
            if (!row.active || (ground && row.rotation != h.stage))
                continue;
            auto& result = page.rows[h.count++];
            result = row;
            if (!ground && h.stage == managedStage && !storage::LooseRow(row)) {
                // A late visitor sees the current switch without a save write.
                auto* d = AtUnit(row.x, row.z, nullptr, row.rotation & storage::Tabletop ? 1 : 0);
                if (d && d->visitorPower && d->recordSlot == h.next - 1u)
                    result = RowFor(*d);
            }
        }
        QueueVisit(queue, peer, &h);
    }
}
OF_COMPACT void ResetVisit() {
    guestScene = pageReady = refreshVisit = groundPage = false;
    outgoingPower.header = {};
    placementNotices = powerNotices = guestDropCount = 0;
    refreshPower = powerPage = false;
    deferredPage = 0;
    topsOnly = false;
    if (guestDrops)
        At<void (*)(void*, void*)>(expFree)(guestDropHeap, guestDrops);
    guestDrops = nullptr;
    guestDropHeap = nullptr;
    // Subscriptions are session data. The host can leave and re-enter
    // town while a visitor stays there. ProcessVisits clears them on disconnect.
    visitRetry = visitCursor = 0;
    if (!++visitEpoch)
        ++visitEpoch;
    for (auto& req : requestsByGuest)
        req = {};
}
OF_COMPACT void UpdateVisitScene() {
    const bool local = Offline();
    if (!local && !AssignedToVisit())
        return;
    const bool guest = !local && !At<bool (*)()>(netHost)();
    if (guest != guestScene || refreshVisit) {
        // Keep each creation argument alive through the actor destructor.
        // A visiting player's displays never acquire local record slots.
        if (!displays.empty()) {
            for (auto& d : displays) {
                // Foreground icons have no AcFtr destructor. Remove their
                // matching native object before releasing the old cell.
                if (!d.removed && Loose(d.placed))
                    SyncLoose(d.placed, true);
                d.removed = true;
                Retire(d);
            }
            return;
        }
        ResetVisit();
        groundField = nullptr;
        for (auto& watch : watches)
            watch = {};
        guestScene = guest;
        restored = storageReady = false;
    }
    if (!guest) {
        if (ExtraGround() && !groundField)
            LoadGround(getField());
        if (!restored)
            RestorePlacements();
        return;
    }
    // Re-read power and songs without retiring seats, resetting player
    // contact or recreating props. Finish any initial ground pages first.
    if (refreshPower && !pageReady && visitCursor == storage::Capacity) {
        refreshPower = groundPage = false;
        powerPage = true;
        visitCursor = visitRetry = 0;
        if (!++visitEpoch)
            ++visitEpoch;
    }
    if (!pageReady || !getField() || !localPlayer(4, false))
        return;
    if (!visitCursor && !groundPage && !powerPage && !ArrivalReady())
        return;
    const auto& h = received.header;
    // Save slots can be reused. Resolve every base on this page before
    // testing its children, even if the child has the lower slot number.
    for (unsigned pass = topsOnly; pass < (groundPage ? 1u : 2u); ++pass)
        for (unsigned n = 0; n < h.count; ++n) {
            const auto& row = received.rows[n];
            if (groundPage) {
                // Authorize pickups only for matching native FG cells. Network
                // metadata alone never creates items or grants inventory credit.
                if (guestDrops && row.active == 1 && row.rotation == managedStage &&
                    guestDropCount < storage::Capacity)
                    guestDrops[guestDropCount++] = row;
                continue;
            }
            if (bool(row.rotation & storage::Tabletop) != pass || !storage::ActivePlacement(row))
                continue;
            if (powerPage) {
                ApplyVisitPower(row);
                continue;
            }
            if (displays.full() ||
                !At<const Item* (*)(void*, int, int, u8)>(fieldFg)(getField(), row.x, row.z, 0))
                continue;
            // Recheck only when a later page can still supply the base.
            if (pass && !topsOnly && !deferredPage && h.next < storage::Capacity &&
                !AtUnit(row.x, row.z, nullptr, 0))
                deferredPage = h.cursor + 1;
            RestoreRow(row, storage::NoSlot);
        }
    visitCursor = h.next;
    if (visitCursor == storage::Capacity) {
        topsOnly = deferredPage != 0;
        if (topsOnly) {
            // Use a fresh epoch so delayed packets cannot append duplicate
            // placements. FitsSurface rejects occupied and orphaned cells.
            visitCursor = deferredPage - 1;
            deferredPage = 0;
            if (!++visitEpoch)
                ++visitEpoch;
        }
    }
    if (powerPage && visitCursor == storage::Capacity)
        powerPage = false;
    else if (!groundPage && ExtraGround() && visitCursor == storage::Capacity) {
        guestDropHeap = SpareBanks(visitHeap, 0, sizeof(storage::Records))
                            ? visitHeap
                            : *reinterpret_cast<void**>(netHeapSlot);
        if (SpareBanks(guestDropHeap, 0, sizeof(storage::Records)))
            guestDrops = At<storage::Record* (*)(void*, u32, int)>(expAllocate)(
                guestDropHeap, sizeof(storage::Records), 8);
        if (guestDrops) {
            groundPage = true;
            groundField = getField();
            visitCursor = 0;
        }
    }
    visitRetry = 0;
    pageReady = false;
}
OF_COMPACT void ForgetOutdoorScene() {
    ResetVisit();
    groundField = nullptr;
    for (auto& watch : watches)
        watch = {};
    visitGrip = Released;
    pendingLoose.layer = 0;
    flowerGrip = 0;
    flowerTurn = {};
    flowerRefreshPending = false;
    placing = held = picking = pendingTap = nullptr;
    pickupPlayer = nullptr;
    // Called after the native process tree has shut down.
    // Native child finalizers have already unbound all scene nodes.
    for (auto& head : resources)
        head = nullptr;
    for (auto& hint : previewSizes)
        hint = {};
    for (auto& slot : generalOwners)
        slot = nullptr;
    for (auto& bucket : tiles)
        bucket = nullptr;
    designSlot = false;
    cache = {};
    streamStats = {};
    travel = {};
    displays.clear();
    ReleaseScenePools();
    restored = storageReady = false;
    managedScene = false;
    managedStage = 165;
    pendingMenu = 0;
    commandStereo = nullptr;
    ResetOutdoorStereo();
    gyroidTarget = {};
    pendingStep = {};
    pickupCredited = false;
    managerBanks = bankNumber = townBanksRemaining = firstRootBank = actorBlocks = 0;
    recoveryRecord = storage::NoSlot;
}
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
OF_COMPACT bool Spawn(Displayed& display) {
    display.soundQueued = display.chairSitQueued = false;
    display.gyroidLoadDelay = 0;
    display.switchConsumed = display.releaseArmed = false;
    display.move = {};
    display.argument = display.placed;
    display.argument.type = display.firstAppearance ? 1 : 0;
    display.actor = static_cast<u8*>(reinterpret_cast<CreateActor>(Factory())(&display.argument));
    if (display.actor) {
        ++streamStats.created;
        display.anchored = false;
        display.handoff = 0;
        display.coldFrames = 0;
        display.firstAppearance = false;
        display.restorePower = display.power != 0;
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
// The room grid can return the child itself outdoors. ModuleFtr's
// draw predicate recursively visits the parent at +60C without a guard.
extern "C" void TableParent();
extern "C" void TableRegister();
extern "C" u8* OutdoorTableParent(void* grid, int x, int z, u8* child) {
    if (auto* top = Owner(child); top && CurrentStage() == managedStage) {  // Look under it.
        auto* base = DisplayAt(top->placed.x, top->placed.z, 0);
        return base != child ? base : nullptr;
    }
    return OF_ORIGINAL(tableParent, u8*, grid, x, z, 0u);
}
using Destroy = void (*)(u32, u8*);
Destroy destroy{};
OF_COMPACT __attribute__((noinline)) void DestroyDisplayImpl(u32 kind, u8* actor);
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
// Proc::Exists reads the field globals literal, then the live Proc at +0x14.
const u8* ShownArea() {
    auto globals = *reinterpret_cast<const u8* const*>(sites[fieldProcLiteral]);
    auto proc = *reinterpret_cast<const u8* const*>(globals + 0x14);
    return proc ? proc + 0x354c : nullptr;
}
// 59ECA4 tests normal foreground items against BsField's current
// trapezoid. Reuse the same bounds, including the row-dependent taper.
constexpr u16 modelOnly = 8192, outside = 0xffff;
// Same squared-distance bands for actor residency and pressure previews.
constexpr unsigned nearScore = 4 * 6 * 6, warmScore = 4 * 7 * 7;
// Read actual displacement, including diagonals. A facing change at
// rest must not tell the streamer to vacate the opposite side.
bool UpdateTravel(const u8* player) {
    const auto& p = *reinterpret_cast<const Center*>(player + 0x14);
    const float x = p.x - travel.x, z = p.z - travel.z;
    const int dx = of_std::fabs(x) * 2 > of_std::fabs(z) ? (x > 0 ? 1 : -1) : 0;
    const int dz = of_std::fabs(z) * 2 > of_std::fabs(x) ? (z > 0 ? 1 : -1) : 0;
    const bool changed = travel.dx != dx || travel.dz != dz;
    travel = {p.x, p.z, dx, dz};
    if (!streamStats.ticks)
        travel.dx = travel.dz = 0;
    return changed;
}
// The indoor initializer seeds both power bytes before configuring the model.
using SetupActor = void (*)(u8*, u32, u32, u32, u32);
SetupActor setupActor{};
void SetupDisplayActor(u8* actor, u32 mode, u32 offset, u32 angle, u32 flags) {
    auto* display = Owner(actor);
    if (display && display->power >= 1 && display->power <= 2 &&
        (*reinterpret_cast<const u32* const*>(actor))[0x50 / 4] != sites[audioMessage] &&
        !IsOrgel(actor) && !At<bool (*)(u8*)>(gyroidKind)(actor))
        At<void (*)(u8*, u32, bool)>(requestPower)(actor, display->power - 1, false);
    setupActor(actor, mode, offset, angle, flags);
}

OF_COMPACT void UpdatePower(Displayed& display) {
    auto* actor = display.actor;
    const bool stereo =
        (*reinterpret_cast<const u32* const*>(actor))[0x50 / 4] == sites[audioMessage];
    const bool gyroid = At<bool (*)(u8*)>(gyroidKind)(actor);
    // Closed and playing boxes can both have 1 in the two switch bytes.
    // Only the native one-shot state machine owns their playback.
    if (IsOrgel(actor)) {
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

// The same name table and relative paths as LoadItemResource. Restrict
// previews to standalone furniture CGFX, excluding mannequins, patterns
// and special actors that require a different resource or a second model.
OF_COMPACT const char* PreviewName(const Item& item) {
    if (item.ID < 0x2000 || item.ID > 0x372a || IsDesign(item))
        return nullptr;
    const auto table = *reinterpret_cast<const char* const* const*>(sites[loadItemResource] + 0xfc);
    auto* name = table[item.ID - 0x2000];
    if (!name || (of_std::memcmp(name, "int_", 4) && of_std::memcmp(name, "rmk_", 4)))
        return nullptr;
    // The int_bromide_ files supply only textures for a separate frame.
    if (!of_std::memcmp(name, "int_bromide_", 12))
        return nullptr;
    return name;
}
#include "stream_models.inc"

// One footprint traversal for culling, facing and distance. A chair and
// the near edge of a large table compete on equal terms.
OF_COMPACT u16 ViewRank(Displayed& display, int px, int pz, int fx, int fz, const u8* area) {
    const auto& placement = display.placed;
    int x = placement.x - px, z = placement.z - pz;
    const unsigned previous = display.priority;
    display.priority = outside;
    int along = 0;
    // Follow the camera's northern edge. Tall models can still be on
    // screen after their ground pivot has left the native FG trapezoid.
    constexpr int north = 4;
    const int fringe = !managedStage ? 4 : 2;
    const auto* bounds = reinterpret_cast<const int*>(area);
    if ((x < -9 || x > 8 || z < -9 || z > 8) &&
        (placement.x + 1 < bounds[0] || placement.z + 1 < bounds[1] - north - fringe ||
         placement.x - 1 > bounds[2] || placement.z - 1 > bounds[3]))
        return outside;
    Footprint footprint{};
    At<void (*)(Footprint*, const Item*, u32)>(makeFootprint)(&footprint, &placement.item,
                                                              placement.rotation);
    const auto count = At<u32 (*)(const Footprint*)>(unitCount)(&footprint);
    unsigned rank = outside;
    for (unsigned i = 0; i < count && i < maxFootprintUnits; ++i) {
        auto delta = At<const int* (*)(const Footprint*, u32)>(unitOffset)(&footprint, i);
        int dx = x + delta[0], dz = z + delta[1];
        const int row = pz + dz, col = px + dx;
        const bool inRows = row >= bounds[1] - north - fringe && row <= bounds[3];
        if (!inRows && (unsigned(dx + 8) >= 16 || unsigned(dz + 8) >= 16))
            continue;
        unsigned score = of_std::min(4u * (dx * dx + dz * dz), 4095u);
        if (dx == fx && dz == fz)
            score = 1;
        if (score > 4) {
            // The outermost column of each native FG row is the incoming
            // preview band. Test the outward neighbour first so interior
            // tiles need only one native call. Keep reach independent.
            const auto contains = At<bool (*)(const u8*, int, int)>(areaContains);
            const int sample = of_std::min(bounds[3], of_std::max(row, bounds[1]));
            const int cx = col - (bounds[0] + bounds[2]) / 2;
            const bool edge = !contains(area, col + (cx < 0 ? -1 : 1), sample);
            // The FG trapezoid excludes the near corners. At full speed the
            // camera trails the player and a queued row needs several ticks
            // to bind. Admit the incoming row as preview demand before the
            // pivot enters the field. Keep the native northern extent.
            // Retain a loaded side column through the return turn. As for
            // native actors, release one tile farther out than acquisition.
            const int side = display.visual || display.actor ? 7 : 6;
            const bool incoming =
                unsigned(dx + side) <= unsigned(2 * side) && unsigned(dz + 6) <= 11;
            if (edge && !incoming && !contains(area, col, sample))
                continue;
            if (!inRows)
                score += incoming ? modelOnly : 4096;
            else if (edge || (row < bounds[1] - north && dz < -8))
                score += modelOnly;
            else {
                // Camera center breaks distance ties without projecting a matrix.
                const int cz = row - (bounds[1] + bounds[3]) / 2;
                score += of_std::min(3u, unsigned(cx * cx + cz * cz) / 16);
            }
        }
        if (score < rank) {
            rank = score;
            along = dx * travel.dx + dz * travel.dz;
        }
    }
    if (rank == outside)
        return outside;
    // Two bits for proximity, two for travel direction, twelve for
    // distance. Preserve the original ordering within each band.
    unsigned order = rank;
    if (rank > 4) {
        const unsigned band = rank <= nearScore ? 0 : rank < 4096 ? 1 : rank >= modelOnly ? 2 : 3;
        order = (band << 14) | ((1 + (along < 0) - (along > 0)) << 12) | (rank & 4095);
        // At rest the camera tie-break can otherwise give a stopped
        // switch the last bank over an equally close playing device.
        // Change only scheduling order, never physical rank or reach.
        if (!band && !travel.dx && !travel.dz && display.power)
            order = (order & ~3u) + (display.power == 1 ? 3 : 0);
    }
    // Contact or a closer step can retry allocation.
    const bool contact = rank <= 4 && display.rank > 4;
    if (previous == outside)
        display.retryWide = false;
    if (previous == outside || (rank & 4095) <= nearScore)
        display.pressureLod = false;
    if (contact || (along > 0 && (order >> 2) < (previous >> 2)))
        display.previewRetry = 0;
    display.priority = order;
    return rank;
}

// The SDK draw path at 0x4B1D14 assumes each populated sampler has
// a usable LUT. Walk the same CGFX dictionaries as 0x317C70 once per
// loaded preview. Follow relative offsets only inside the loaded DATA.
OF_COMPACT bool LightingReady(const ModelView& view) {
    const auto* raw = *reinterpret_cast<const u8* const*>(view.proc + 36);
    if (!raw || *reinterpret_cast<const u32*>(raw) != 0x58464743)
        return false;
    const u32 size = *reinterpret_cast<const u32*>(raw + 12);
    if (size < 0x40 || size > view.heapSize)
        return false;
    auto link = [&](const u8* base, u32 offset, u32 need) -> const u8* {
        const auto* field = base + offset;
        const u32 rel = *reinterpret_cast<const u32*>(field);
        const u32 pos = u32(field - raw) + rel;
        return rel && !(pos & 3) && need <= size && pos <= size - need ? raw + pos : nullptr;
    };
    const auto* models = link(raw, 32, 44);
    const auto* model = models ? link(models, 40, 196) : nullptr;
    if (!model)
        return false;
    const u32 count = *reinterpret_cast<const u32*>(model + 188);
    if (!count || count > size / 16)
        return false;
    const auto* materials = link(model, 192, 28 + 16 * count);
    if (!materials)
        return false;
    for (unsigned i = 0; i < count; ++i) {
        const auto* mat = link(materials, 40 + 16 * i, 652);
        if (!mat)
            return false;
        const auto* shader = link(mat, 648, 44);
        if (!shader)
            return false;
        if (!*reinterpret_cast<const u32*>(shader + 40))
            continue;
        const auto* table = link(shader, 40, 24);
        if (!table)
            return false;
        for (unsigned slot = 0; slot < 24; slot += 4) {
            if (!*reinterpret_cast<const u32*>(table + slot))
                continue;
            const auto* sampler = link(table, slot, 12);
            const auto* ref = sampler ? link(sampler, 8, 16) : nullptr;
            if (!ref || !At<const void* (*)(const u8* const*)>(resolveLighting)(&ref))
                return false;
        }
    }
    return true;
}

#include "stream_cache.inc"

// Bs field process 623 computes the camera's ground rectangle at +354C
// before it scans the field. Stage 94 has neither a player nor BsFtrMgr.
// Keep the field hook in ARM and its preview scheduling in Thumb,
// like the GeneralObj draw and teardown helpers.
OF_COMPACT __attribute__((noinline)) u32 UpdateFieldAreaImpl(u8* field) {
    const u32 result = OF_ORIGINAL(fieldAreaCall, u32, field);
    if (managedStage != titleTown || managedScene || CurrentStage() != titleTown || !field ||
        field + 0x354c != ShownArea() || field[14] != 1 || field[15])
        return result;
    const auto* rect = reinterpret_cast<const int*>(field + 0x354c);
    if (rect[0] >= rect[2] || rect[1] >= rect[3] || rect[0] < 0 || rect[1] < 0 || rect[2] > 255 ||
        rect[3] > 255)
        return result;
    const int x = (rect[0] + rect[2] + 1) / 2, z = (rect[1] + rect[3] + 1) / 2;
    const u32 view = (x << 16) | z;
    ++streamStats.ticks;
    const bool refresh = ofBoot[11] != view || streamStats.ticks % 6 == 0;
    ofBoot[11] = view;
    if (!restored) {
        if (!displays.empty())
            return result;
        const auto* garden = At<const u64* (*)()>(gardenSave)();
        if (!garden || !*garden || At<bool (*)()>(saving)())
            return result;
        const auto* rows = storage::TitleRows(*garden);
        restored = true;
        ofBoot[12] = rows ? 1 : 0;
        if (!rows || !AllocateScenePools(true))
            return result;
        for (unsigned layer = 0; layer < 2; ++layer)
            for (unsigned i = 0; i < rows->size() && !displays.full(); ++i) {
                const auto& row = (*rows)[i];
                if (!row.active || storage::LooseRow(row) ||
                    bool(row.rotation & storage::Tabletop) != layer)
                    continue;
                const Item item(row.id, row.flags);
                if (!PreviewName(item) || (layer && !Support(row.x, row.z)))
                    continue;
                auto& d = displays.emplace_back();
                d.placed = {item, row.x, row.z, u8(row.rotation & 3), u8(layer), 0, {}};
                Index(d);
                d.power = storage::Power(row);
                ofBoot[12] = ofBoot[12] + 1;
            }
    }
    PreviewQueue next{};
    unsigned visible = 0;
    for (auto& d : displays) {
        if (d.previewRetry)
            --d.previewRetry;
        if (d.previewRejected)
            continue;
        if (refresh || !d.ranked) {
            d.rank = ViewRank(d, x, z, 0, 0, field + 0x354c);
            d.ranked = true;
        }
        if (d.rank == outside)
            continue;
        ++visible;
        next.Consider(d);
    }
    ofBoot[13] = visible;
    streamStats.pending = 0;
    StreamViews(next);
    return result;
}
u32 UpdateFieldArea(u8* field) {
    return UpdateFieldAreaImpl(field);
}

// Follow the foreground execution list, not the furniture update clock.
OF_COMPACT bool LooseInFlight(const u8* area, const Placement& placement) {
    for (auto* o = *reinterpret_cast<const u8* const*>(area + 0x3598 - 0x354c); o;
         o = *reinterpret_cast<const u8* const*>(o + 8)) {
        const auto* tile = reinterpret_cast<const int*>(o + 0x28);
        if (tile[0] == placement.x && tile[1] == placement.z &&
            *reinterpret_cast<const Item*>(o + 0x64) == placement.item)
            return true;
    }
    return false;
}
OF_COMPACT u8* LooseObject(const Placement& placement) {
    auto* area = ShownArea();
    auto* o = area ? At<u8* (*)(const u8*, int, int)>(fieldObject)(area - 0x354c, placement.x,
                                                                   placement.z)
                   : nullptr;
    return o && *reinterpret_cast<const Item*>(o + 0x64) == placement.item ? o : nullptr;
}
// Rebuild from the source cell each tick. Camera updates must see the
// same world position as the matrix, even after the player releases A.
void PositionLoose(u8* obj, const Displayed& top) {
    auto& pos = *reinterpret_cast<Center*>(obj + 0x40);
    LoosePosition(pos, top.placed);
    // Both modes move the slot around the pivot.
    const s16 delta = FollowTable(pos, top);
    *reinterpret_cast<u16*>(obj + 0x6e) = LooseYaw(top.placed, delta);
    nativeFieldMatrix(obj, false, 0.f);
}
// AcFtr advances +2E at 0x570EFC. Sample it at the table's matrix
// submission, using the old footprint until CommitTops reindexes it.
OF_COMPACT void TurnLoose(const Placement& base) {
    Footprint footprint{};
    At<void (*)(Footprint*, const Item*, u32)>(makeFootprint)(&footprint, &base.item,
                                                              base.rotation);
    const auto n = At<u32 (*)(const Footprint*)>(unitCount)(&footprint);
    for (unsigned i = 0; i < n && i < maxFootprintUnits; ++i) {
        auto off = At<const int* (*)(const Footprint*, u32)>(unitOffset)(&footprint, i);
        auto* display = AtUnit(base.x + off[0], base.z + off[1], nullptr, 1);
        if (display && Loose(display->placed))
            if (auto* obj = LooseObject(display->placed))
                PositionLoose(obj, *display);
    }
}
// Proc has already unlinked the throw before draining this queue.
// Select the upper layer here so the landing and resting frames meet.
bool QueuedLoose(const u8* proc, int x, int z, bool upper) {
    auto create = At<bool (*)(const u8*, int, int, bool)>(createLoose);
    if (managedScene && CurrentStage() == managedStage && proc + 0x354c == ShownArea()) {
        auto* display = AtUnit(x, z, nullptr, 1);
        if (display && Loose(display->placed) && !LooseInFlight(proc + 0x354c, display->placed)) {
            display->coldFrames = 0;
            if (LooseObject(display->placed))
                return true;
            creatingLoose = &display->placed;
            const bool ok = create(proc, x, z, true);
            creatingLoose = nullptr;
            return ok;
        }
    }
    return create(proc, x, z, upper);
}
// The foreground proc owns these models. Reacquire by cell on every
// area change, since native streaming may have destroyed the old object.
OF_COMPACT void SyncLoose(const Placement& placement, bool remove) {
    auto* area = ShownArea();
    if (!area)
        return;
    auto* proc = area - 0x354c;
    auto* obj = At<u8* (*)(const u8*, int, int)>(fieldObject)(proc, placement.x, placement.z);
    if (remove) {
        if (obj && *reinterpret_cast<const Item*>(obj + 0x64) == placement.item)
            At<void (*)(const u8*, u8*, bool, bool)>(removeLoose)(proc, obj, true, true);
    } else if (!obj &&
               At<bool (*)(const u8*, int, int)>(areaContains)(area, placement.x, placement.z)) {
        creatingLoose = &placement;
        At<bool (*)(const u8*, int, int, bool)>(createLoose)(proc, placement.x, placement.z, true);
        creatingLoose = nullptr;
    }
}
// Credit and hand rendering have separate animation markers. Keep only
// the placement value, since the display record can already be recycled.
OF_COMPACT void FinishLoosePickup() {
    if (!pendingLoose.layer)
        return;
    if (managedScene && CurrentStage() == managedStage)
        SyncLoose(pendingLoose, true);
    pendingLoose.layer = 0;
}
bool HandItemEmpty(const Item* item) {
    const bool empty = OF_ORIGINAL(handItemEmpty, bool, item);
    if (!empty && pendingLoose.layer && pickupPlayer &&
        item == reinterpret_cast<const Item*>(pickupPlayer + 0x88c) &&
        pickupPlayer[0x1a9] == 0x43 && *item == pendingLoose.item)
        FinishLoosePickup();
    return empty;
}
// The base reached its native destination. Select by the old footprint
// so a permutation of occupied cells moves every placement exactly once.
OF_COMPACT void CommitTops(const Placement& old, int dx, int dz, int turn) {
    if (old.layer || SurfaceKind(old.item) != 1)
        return;
    struct Transfer {
        Displayed* top;
        u8* obj;
    } loose[maxFootprintUnits];
    unsigned count = 0;
    for (auto& top : displays) {
        auto& p = top.placed;
        if (!p.layer || top.removed || !Covers(old, p.x, p.z))
            continue;
        if (Loose(p) && count < maxFootprintUnits) {
            auto* obj = LooseObject(p);
            loose[count++] = {&top, obj};
            if (obj)
                At<void (*)(int, int)>(clearLoose)(p.x, p.z);
        }
        Unindex(top);
        CarryPose(p, old, dx, dz, turn);
        Index(top);
        top.ranked = false;
        if (top.visual)
            top.visual->placed = false;
        if (auto* actor = top.actor) {
            // AcFtr copies the argument to +5E4. Its native origin helper
            // applies item-specific offsets. Refresh the same 216-byte
            // footprint layout consumed by the movement validator.
            top.argument.x = actor[0x5e8] = p.x;
            top.argument.z = actor[0x5e9] = p.z;
            if (turn) {
                top.argument.rotation = actor[0x5ea] = p.rotation;
                *reinterpret_cast<u16*>(actor + 0x2e) = u16(p.rotation << 14);
            }
            Center origin;
            At<void (*)(u8*, Center*)>(furnitureOrigin)(actor, &origin);
            of_std::memcpy(actor + 0x14, &origin, sizeof(origin));
            const s16 zero = 0;
            At<void (*)(u8*, u8*, const Center*, const s16*, void*)>(actorTiles)(
                actor, actor + 0x684, nullptr, &zero, nullptr);
        }
        RecordPlacement(top);
    }
    // Clear all old cells before a turn can exchange two occupants.
    // Keep the native model and shadow alive across the handoff.
    for (unsigned i = 0; i < count; ++i) {
        auto* obj = loose[i].obj;
        if (!obj)
            continue;
        auto& top = *loose[i].top;
        const auto& p = top.placed;
        auto* tile = reinterpret_cast<int*>(obj + 0x28);
        tile[0] = p.x;
        tile[1] = p.z;
        obj[0x74] = p.z; // low byte of ObjectBase::SetSortKey
        At<void (*)(Center*, int, int)>(groundCenter)(reinterpret_cast<Center*>(obj + 0x34), p.x,
                                                      p.z);
        At<void (*)(int, int)>(markLoose)(p.x, p.z);
        PositionLoose(obj, top);
    }
}
bool ReachedSlide(const Center& pos, const Displayed::Move& move) {
    return of_std::fabs(pos.x - move.x) < 0.1f && of_std::fabs(pos.z - move.z) < 0.1f;
}
// Keep the hand offset through the final frame even after an early A-up.
// Floating point instructions need the ARM entry on the 3DS.
__attribute__((section(".text.visit"), noinline)) void FollowVisitSlide(const Displayed& display) {
    auto* player = localPlayer(4, false);
    if (!player || (player[0x1a9] != 6 && player[0x1a9]))
        return;
    const auto& now = *reinterpret_cast<const Center*>(display.actor + 0x14);
    auto& body = *reinterpret_cast<Center*>(player + 0x14);
    if (display.move.dx)
        body.x = now.x + gripOrigin.x;
    if (display.move.dz)
        body.z = now.z + gripOrigin.z;
}
OF_COMPACT void StreamDisplays() {
    if (!RenderSession() || At<Gate>(saving)()) {
        pendingTap = nullptr;
        return;
    }
    const bool writable = Offline() && !guestScene;
    const bool host = VisitingHost();
    if (!writable && !host) {
        if (!guestScene)
            held = pendingTap = nullptr;
        if (pendingMenu) {
            pendingMenu = 0;
            status.store(Status::Refused);
        }
    }
    if (pickupPlayer && (pickupPlayer != localPlayer(4, true) || pickupPlayer[0x1a9] != 0x43)) {
        FinishLoosePickup();
        picking = nullptr;
        pickupPlayer = nullptr;
    }
    int px, pz;
    if (!At<bool (*)(int*, int*, u8, bool)>(playerTile)(&px, &pz, 4, true)) {
        pendingTap = nullptr;
        return;
    }
    const bool aHeld = At<bool (*)(u32)>(holdButton)(1);
    const bool pressed = At<bool (*)(u32)>(trigButton)(1);
    if ((pressed || aHeld) && pendingTap && !pendingTap->wakeTap)
        pendingTap = nullptr;
    if (held && held->releaseArmed && (pressed || aHeld) && held->actor &&
        (!writable || IsSpeaker(held->actor) || IsOrgel(held->actor))) {
        if (pressed)
            tapFrames = 0;
        if (++tapFrames > 6)
            held->releaseArmed = false;
    }
    const auto* talking = At<u8* (*)()>(talkActor)();
    if (held && !aHeld && !pressed && !VisitMoving()) {
        const auto* player = localPlayer(4, true);
        if (!player || player[0x1a9] < 0x62 || player[0x1a9] > 0x69) {
            auto& d = *held;
            held = nullptr;
            const bool tap = d.releaseArmed && !d.switchConsumed;
            d.releaseArmed = false;
            // The reach can finish several frames after the A-up edge.
            // Recheck the actor, facing and locks before initiating dialogue.
            if (tap && d.actor && !talking && !picking && ActiveDisplay(d.actor)) {
                d.wakeTap = false;
                pendingTap = &d;
                tapFrames = 0;
            }
        }
    }
    if (writable || host || guestScene)
        FinishInteraction(px, pz);
    // A confirmed display gets a slot through the same deferred pocket
    // return in every area. Browsing normally retains all resident actors.
    // The pattern menu has no deferred pocket return. Request a bank
    // only while its Display choice is offered.
    if (designSlot && PocketsClosed())
        designSlot = false;
    const bool request =
        (designSlot && writable) ||
        (pendingMenu && originalGate(4) && (writable || (host && FurnitureEditAllowed())));
    const auto* player = localPlayer(4, true);
    if (!player)
        return;
    int face = ((*reinterpret_cast<const u16*>(player + 0x2e) + 0x2000) >> 14) & 3;
    const int fx = (face == 1) - (face == 3), fz = (face == 0) - (face == 2);
    Displayed *waiting = nullptr, *far = nullptr, *preload = nullptr;
    PreviewQueue preview{};
    const auto* area = ShownArea();
    // Refresh immediately on movement or facing changes. Camera-only
    // changes and idle placements use one priority pass per six updates.
    auto& stats = streamStats;
    const bool turned = UpdateTravel(player);
    ++stats.ticks;
    const u32 key = (unsigned(px) << 16) | (unsigned(pz) << 8) | face;
    const bool refresh = turned || cache.lastView != key || stats.ticks % 6 == 0;
    cache.lastView = key;
    stats.live = stats.warm = stats.pending = 0;
    if (stats.ticks % 60 == 1) {
        auto largest = At<u32 (*)(void*, int)>(maxHeapAllocation);
        stats.stageFree = StageHeap() ? largest(StageHeap(), 128) : 0;
        stats.structureFree = StructureHeap() ? largest(StructureHeap(), 128) : 0;
    }
    bool retiring = false;
    unsigned loading = 0;
    for (auto it = displays.begin(); it != displays.end();) {
        auto& d = *it;
        if (d.removed && !d.actor) {
            Detach(d);
            cache = {};
            Unindex(d);
            it = displays.erase(it);
            continue;
        }
        ++it;
        retiring |= d.retiring;
        // AcFtr::CanCalc skips layer 1. Normally the table calls Calc
        // through +24, but it cannot do that after the parent slot is
        // cleared. Finish only the credited child's native pickup here.
        if (d.removed && d.retiring) {
            auto* a = d.actor; // Actorless removals were erased above.
            if (a[14] == 1 && !a[15] && a[0x5f8] == 6 && a[0x7b4] == 1 &&
                *reinterpret_cast<const s16*>(a + 0x60c) == -1 && (a[0x764] & 0x41) == 1) {
                const auto* vt = *reinterpret_cast<const u32* const*>(a);
                reinterpret_cast<int (*)(u8*)>(vt[0x24 / 4])(a);
            }
        }
        if (d.removed || d.retiring)
            continue;
        // Freeze residency during an accepted move. Rendering follows
        // the live base until all layer-one records are committed.
        if (d.placed.layer) {
            auto* secondDisplay = AtUnit(d.placed.x, d.placed.z, nullptr, 0);
            // Children can finish loading before the streamed base. Replay
            // the two native initialization calls only for a detached,
            // settled top when its real base has returned.
            if (refresh && secondDisplay && d.actor && d.actor[14] == 1 && !d.actor[15] &&
                d.actor[0x5f8] == 2 && *reinterpret_cast<s16*>(d.actor + 0x60c) == -1 &&
                secondDisplay->actor && !secondDisplay->retiring && Live(*secondDisplay) &&
                secondDisplay->actor[0x5f8] == 2 && At<bool (*)(u8*)>(bindTop)(d.actor))
                At<void (*)(u8*)>(registerTop)(d.actor);
            if (secondDisplay &&
                (secondDisplay->move.dx || secondDisplay->move.dz || secondDisplay->move.turn)) {
                if (!secondDisplay->move.turn && Loose(d.placed))
                    if (auto* obj = LooseObject(d.placed))
                        PositionLoose(obj, d);
                PinView(d);
                continue;
            }
        }
        if (Loose(d.placed)) {
            if (d.coldFrames) {
                if (!area || LooseInFlight(area, d.placed))
                    continue;
                d.coldFrames = 0;
                SyncLoose(d.placed, false);
            } else if (refresh && area)
                SyncLoose(d.placed, false);
            continue;
        }
        if (!pressed && !aHeld && held != &d && pendingTap != &d)
            d.switchConsumed = false;
        if (held != &d)
            d.releaseArmed = false;
        if (held == &d && visitGrip && (d.move.dx || d.move.dz) && Live(d) && host)
            FollowVisitSlide(d);
        bool settled = d.actor && d.actor[0xe] == 1 && !d.actor[0xf] && d.actor[0x5f8] == 2;
        if (settled) {
            d.anchored = true;
            // Process transforms are not placement records. Only commit
            // the specific native destination after returning to idle.
            const auto move = d.move;
            if (move.turn || move.dx || move.dz) {
                d.move = {};
                const auto& pos = *reinterpret_cast<const Center*>(d.actor + 0x14);
                const bool reached = move.turn ? *reinterpret_cast<const u16*>(d.actor + 0x2e) ==
                                                     u16(move.rotation << 14)
                                               : ReachedSlide(pos, move);
                if (reached && (writable || host)) {
                    const Placement old = d.placed;
                    Unindex(d);
                    d.placed.x += move.dx;
                    d.placed.z += move.dz;
                    if (move.turn)
                        d.placed.rotation = move.rotation;
                    Index(d);
                    d.ranked = false;
                    cache = {};
                    RecordPlacement(d);
                    const int turn =
                        move.turn ? (((move.rotation - old.rotation) & 3) == 1 ? 1 : -1) : 0;
                    CommitTops(old, move.dx, move.dz, turn);
                }
            }
            UpdatePower(d);
            if (!d.soundQueued)
                PrepareActorSound(d);
        }
        if (!area)
            continue;
        if (refresh || !d.ranked) {
            d.rank = ViewRank(d, px, pz, fx, fz, area);
            d.ranked = true;
        }
        if (d.previewRetry)
            --d.previewRetry;
        d.handoff = 0;
        // The first manager updates overlap the area fade-in. Prefetch
        // one distinct additional key when visible requests have drained.
        if (stats.ticks <= retention && !preload && !d.previewRetry && !d.previewRejected &&
            !LookupView(d) && PreviewName(d.placed.item))
            preload = &d;
        if (!d.actor || Distant(d))
            preview.Consider(d);
        if (!d.actor) {
            if (d.rank == outside) {
                d.firstAppearance = false;
                continue;
            }
            if (d.coldFrames)
                --d.coldFrames;
            else if ((d.firstAppearance || (d.rank < 4096 && (d.rank & 4095) <= nearScore) ||
                      d.previewRejected ||
                      (!ReadyView(d) && (d.previewRetry || !PreviewName(d.placed.item)))) &&
                     (!waiting || (d.firstAppearance != waiting->firstAppearance
                                       ? d.firstAppearance
                                       : d.priority < waiting->priority)))
                waiting = &d;
            continue;
        }
        if (!settled) {
            if (!d.anchored)
                ++loading;
            continue;
        }
        ++stats.live;
        const bool standby = (d.rank >= 4096 || (d.rank & 4095) > warmScore) && ReadyView(d);
        if (d.rank != outside && !standby) {
            if (d.coldFrames)
                ++stats.reused;
            d.coldFrames = 0;
        } else {
            ++stats.warm;
            if (d.coldFrames < retention)
                ++d.coldFrames;
        }
        if (&d == held || &d == picking || &d == pendingTap || &d == placing ||
            d.actor == talking || d.stereoMenuTarget || d.releaseArmed || !d.rank ||
            CurrentCell(d, px, pz)) {
            PinView(d);
            continue;
        }
        // A closer resident cannot replace the current retirement choice.
        // Skip its resource and native filename checks, keeping ties for
        // linked tabletop actors below.
        if (far && d.priority < far->priority)
            continue;
        if (d.rank != outside &&
            (d.previewRejected ||
             (!ReadyView(d) && (d.previewRetry || !PreviewName(d.placed.item)))))
            continue;
        // Both processes have passed the interaction and movement guards.
        // On a priority tie, prefer the attached child even in view.
        // Its bank returns next update. The parent's teardown can take
        // 61 updates. Both still require the normal safe model handoff.
        if (far && d.priority == far->priority && d.placed.layer != far->placed.layer) {
            auto* top = d.placed.layer ? &d : far;
            auto* base = d.placed.layer ? far : &d;
            if (*reinterpret_cast<s16*>(top->actor + 0x60c) >= 0 &&
                Covers(base->placed, top->placed.x, top->placed.z)) {
                far = top;
                continue;
            }
        }
        if (!far || d.priority > far->priority ||
            (d.priority == far->priority && d.coldFrames > far->coldFrames))
            far = &d;
    }
    if (displays.empty())
        status.store(Status::Ready);
    if (!area)
        return;
    // Keep the current actor on ties. Promote the facing tile immediately,
    // but require a larger distance difference beyond interaction range.
    if (pendingTap && !pendingTap->actor && !pendingTap->coldFrames)
        waiting = pendingTap;
    const auto free = (request || waiting) ? FreeBanks() : 0;
    const auto order = At<bool (*)(u32, bool)>(checkOrder);
    // The actor factory has a synchronous prefix and issues its own
    // native file requests. Permit one actor, one cached attachment
    // and one new preview request, with two pending loads per path.
    stats.pending = loading;
    // Reserve the last town lease for a close approach, an interaction,
    // display, or a piece without a usable preview. Never retire a live
    // actor just to keep the reserve empty. The stock three-bank path
    // needs all three for a table, its child and a nearby interaction.
    constexpr unsigned approachScore = 4 * 2 * 2 + 3;
    const bool standby = free == 1 && !managedStage && managerBanks > modelBudget && waiting &&
                         !waiting->firstAppearance && waiting != pendingTap &&
                         waiting->rank > approachScore && waiting->priority > approachScore &&
                         ReadyView(*waiting);
    if (free > unsigned(request) && waiting && !standby && loading < 2 && !retiring) {
        if (!Spawn(*waiting))
            waiting->coldFrames = retryTicks;
        else
            ++stats.pending;
    } else if (far && managerBanks && !retiring && loading < 2) {
        // Only a tile ahead of travel has an unpenalized priority beyond
        // contact. One walking step gives 8 updates for the observed 4-5
        // update handoff. Keep residents within that same two-tile band.
        // A stopped device outside reach can yield to an equally near
        // or closer powered one. Never swap them back just for facing.
        const bool promote =
            waiting &&
            (waiting == pendingTap || waiting->firstAppearance ||
             (far->power == 1 && waiting->power == 2 && far->rank > 4 && far->rank <= nearScore &&
              !travel.dx && !travel.dz && waiting->priority < far->priority) ||
             ((waiting->rank <= 4 || far->rank > nearScore ||
               (waiting->priority <= approachScore && far->rank > approachScore) ||
               !ReadyView(*waiting)) &&
              waiting->priority + (waiting->rank <= 4 ? 0 : 4) < far->priority));
        const bool needSlot = !free && (request || promote);
        if ((needSlot || far->coldFrames >= retention) &&
            (!order(14, false) || (request && !free && order(7, false)))) {
            // Do not time out a visible actor handoff. If the resource
            // fails or special materials need AcFtr, retain the live piece.
            far->handoff = 1;
            if (far->rank == outside)
                Retire(*far);
            else if (ReadyView(*far)) {
                // Wait for the attached GeneralObj's draw callback. A bound
                // archive alone does not imply a scheduled replacement.
                auto* i = far->visual;
                if (i->resource->proc[486] && (i->drawn || i->actorSubmitted)) {
                    if (Snapshot(*i, far->actor + 0x1b4))
                        Retire(*far);
                    else
                        far->previewRejected = true;
                }
            } else {
                // The replacement is a dependency of the requested actor.
                // Give it the next load instead of letting prefetch beat it.
                if (needSlot && (request || waiting == pendingTap || waiting->firstAppearance))
                    preview = {nullptr, nullptr, far};
                preview.Consider(*far);
            }
        }
    }
    StreamViews(preview, preload);
}

OF_COMPACT __attribute__((noinline)) u32 RunPocketReturnImpl(u32 context, u32 low, u32 high);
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
            // The indoor Display capture has SYS_Error "012" here.
            // Moving furniture uses the separate player action label 009.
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

OF_COMPACT __attribute__((noinline)) void* CreatePocketFurnitureImpl(const Placement* arg);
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

OF_COMPACT __attribute__((noinline)) u32 DebitPocketSlotImpl(u32 inventory, u32 slot,
                                                             const Item* value, u32 lock,
                                                             u32 update);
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

using StageTest = bool (*)(u32, u32);
StageTest stageTest{};
// ScStage::UpdateInitialize uses this result solely to decide whether
// its own LoadSplit reads Item/Param/ItemIndoor.bin into the stage heap.
bool LoadFurnitureItemTable(u32 mask, u32 stage) {
    return stageTest(mask, stage) || (OutdoorStage(stage) && RenderSession());
}
u32 contactTable{};
// static.crs links these member functions from ModuleIndoor. Check the
// live table before exposing a contact. On unload the SDK reinstates stubs.
OF_COMPACT bool GrabActionsLinked() {
    const auto* row = reinterpret_cast<const volatile u32*>(playerActions) + 7 * 0x62;
    const u32 base = row[0] - callbacks[0][0];
    if (!base || (base & 0xfff))
        return false;
    for (const auto& action : callbacks) {
        for (unsigned i = 0; i < 3; ++i)
            if (row[2 * i] != base + action[i] || row[2 * i + 1] != 0)
                return false;
        row += 7;
    }
    return true;
}
Gate nativeMotionGate{};
alignas(4) u8 gripRecord[64]{};

using SelectContact = u8* (*)(u32);
SelectContact selectContact{};
bool releasingContact{};
u8* SelectReleaseContact(u32 table) {
    if (!held || table != contactTable || !held->actor || held->removed || held->retiring ||
        !RenderSession() || CurrentStage() != managedStage || At<Gate>(saving)() ||
        !PocketsClosed() || At<bool (*)(u32, bool)>(checkOrder)(14, false))
        return selectContact(table);
    auto* record = reinterpret_cast<u32*>(table);
    const bool empty = *record == ~0u;
    releasingContact = true;
    auto* actor = selectContact(table);
    releasingContact = false;
    if (empty)
        *record = ~0u;
    return actor;
}

bool OwnContact(u32 table, u32 layer) {
    if (!managedScene || CurrentStage() != managedStage || table != contactTable || layer > 1 ||
        !GrabActionsLinked())
        return false;
    auto* record = reinterpret_cast<u32*>(table + 64 * layer);
    if (!layer && *record == ~0u && held && held->actor && !held->retiring &&
        OwnsTownSlot(*reinterpret_cast<const u32*>(gripRecord), &held->argument) &&
        (releasingContact || At<bool (*)(u32)>(holdButton)(1)) && RenderSession() &&
        !At<Gate>(saving)() && PocketsClosed()) {
        of_std::memcpy(record, gripRecord, sizeof(gripRecord));
        Center now;
        of_std::memcpy(&now, held->actor + 0x14, sizeof(now));
        const unsigned contactOffsets[] = {8u, 20u, 32u, 44u};
        for (unsigned offset : contactOffsets) {
            auto* point = reinterpret_cast<float*>(reinterpret_cast<u8*>(record) + offset);
            point[0] += now.x - gripOrigin.x;
            point[2] += now.z - gripOrigin.z;
        }
    }
    const auto index = *record;
    // AutoCamp rebuilds the contact every frame with both alignment heights
    // set to the indoor zero plane, even while action 0x63 owns the grip.
    if (!layer && held && held->actor && !held->removed && !held->retiring &&
        OwnsTownSlot(index, &held->argument) && RenderSession() && !At<Gate>(saving)() &&
        PocketsClosed()) {
        auto* points = reinterpret_cast<float*>(record);
        points[9] = points[12] = *reinterpret_cast<const float*>(held->actor + 0x18);
        return true;
    }
    for (const auto& display : displays)
        if (display.actor && !display.retiring && OwnsTownSlot(index, &display.argument))
            return RenderSession() && !At<Gate>(saving)() && PocketsClosed();
    return false;
}

extern "C" bool OutdoorContactStage(u32 mask, u32 stage, u32 table, u32 layer) {
    return (stage == managedStage && OwnContact(table, layer)) || stageTest(mask, stage);
}

bool GrabStage(u32 mask, u32 stage) {
    return OutdoorContactStage(mask, stage, contactTable, 0);
}

// The indoor grip update calls the room permission routine via a tail
// thunk. Result 1 (non-owner) plays the effort without the room error.
// Result 2 is the shared-house rejection, mapped to SYS_Error 9 by Indoor.
u32 GripPermission() {
    if (held && held->actor && !Offline() && ActiveDisplay(held->actor) && GrabActionsLinked()) {
        const u32 base = reinterpret_cast<const volatile u32*>(playerActions)[7 * 0x62] - OF_grab0;
        const u32 caller = reinterpret_cast<u32>(__builtin_return_address(0));
        if (caller == base + OF_grab4 + 0xec &&
            *reinterpret_cast<const u32*>(caller) == 0xe3500002)
            return guestScene ? 1 : FurnitureEditAllowed() ? 0 : 2;
    }
    return OF_ORIGINAL(gripPermission, u32);
}

// AcPlayer normally publishes immediately only for actions whose table
// flag 0x08 is set. Grip actions lack it. Send the native record once on
// each transition, including a return to locomotion or cancellation.
// The local action initializer already wrote X/Z, yaw and grip arguments.
void CommitAction(u8* player, unsigned previous, unsigned next) {
    reinterpret_cast<void (*)(u8*, unsigned, unsigned)>(OF_commitAction)(player, previous, next);
    if ((next - 0x62 > 7 && previous - 0x62 > 7) || !managedScene ||
        !(player[0x171] & 0x20) || !AssignedToVisit() || CurrentStage() != managedStage ||
        player != localPlayer(4, false) || player[0x8bd] != next || next >= 235 ||
        (reinterpret_cast<const u8*>(OF_actionTableFlags)[10 * next + 7] & 8))
        return;
    const unsigned me = At<unsigned (*)()>(localNumber)();
    if (held && next >= 0x64 && next <= 0x68)
        held->releaseArmed = false;
    if (me < 4 && player[0x1ac] == me)
        reinterpret_cast<void (*)(unsigned, const void*)>(OF_sendAction)(me, player + 0x8bc);
}

// Read only the current action table. No writable CRO alias is required.
extern "C" bool OutdoorBlockedRoom(u32 caller, u32 globals) {
    if (held && held->actor && !held->retiring && !held->removed && managedScene &&
        CurrentStage() == managedStage && FurnitureEditAllowed() && GrabActionsLinked()) {
        const u32 base = reinterpret_cast<const volatile u32*>(playerActions)[7 * 0x62] - OF_grab0;
        for (u32 call : blockedCalls) {
            if (caller != base + call + 4)
                continue;
            const auto* op = reinterpret_cast<const u32*>(caller - 4);
            if (op[0] >> 24 != 0xeb)
                continue;
            const u32 roomThunk = call + 8 + (static_cast<s32>(op[0] << 8) >> 6);
            if (roomThunk < 0x180 || roomThunk > workspaces[1].nameOffset - 8)
                continue;
            const auto* thunk = reinterpret_cast<const u32*>(base + roomThunk);
            if (op[0] == (0xeb000000u | (((roomThunk - call - 8) / 4) & 0xffffff)) &&
                op[1] == 0xe3500000 && op[2] == 0xe320f000 && thunk[0] == 0xe51ff004 &&
                thunk[1] == sites[blockedRoom])
                return true;
        }
    }
    return OF_ORIGINAL(blockedEntry, bool, globals);
}

OF_COMPACT bool MotionContact(const Displayed* display);
extern "C" bool OutdoorMotionFloor(int x, int z, const u8* actor) {
    if (OF_ORIGINAL(motionFloorCall, bool, x, z))
        return true;
    return managedStage == Street && held && held->actor == actor && Owner(actor) == held &&
           !held->removed && !held->retiring && FurnitureEditAllowed() && StreetPaving(x, z) &&
           !AtUnit(x, z, held, 0) && MotionContact(held);
}
bool AllowPush() {
    return insidePush || originalPushGate();
}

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
bool MotionFootprint(const Displayed& display, MotionTiles& tiles, const Center* shift, s16 angle) {
    At<void (*)(const u8*, MotionTiles*, const Center*, const s16*, void*)>(actorTiles)(
        display.actor, &tiles, shift, &angle, nullptr);
    return tiles.count && tiles.count <= maxFootprintUnits;
}
bool MotionFits(const Displayed& display, const MotionTiles& tiles, int px, int pz) {
    if (display.placed.layer)
        return false;
    for (unsigned i = 0; i < tiles.count; ++i) {
        const auto cell = tiles.cells[i];
        if (unsigned(cell.x) > 255 || unsigned(cell.z) > 255 || (cell.x == px && cell.z == pz) ||
            AtUnit(cell.x, cell.z, &display, 0))
            return false;
        // No new space is needed for a cell already under the moving actor.
        // Native validation still checks the field and actor state afterwards.
        if (CurrentCell(display, cell.x, cell.z))
            continue;
        if (!CanEnterAcre(AcreId(cell.x, cell.z), &display) ||
            !ClearFurnitureUnit(cell.x, cell.z, &display))
            return false;
        Center ground;
        At<void (*)(Center*, int, int)>(groundCenter)(&ground, cell.x, cell.z);
        if (ground.y != *reinterpret_cast<const float*>(display.actor + 0x18))  // No steps.
            return false;
    }
    return true;
}
OF_COMPACT bool TurnFits(const Displayed& display, s16 angle) {
    if (angle != 0x4000 && angle != -0x4000)
        return false;
    if (!CanCarry(display, 0, 0, angle > 0 ? 1 : -1))
        return false;
    int px, pz;
    if (!At<bool (*)(int*, int*, u8, bool)>(playerTile)(&px, &pz, 4, true))
        return false;
    const s16 rotationSteps[] = {static_cast<s16>(angle / 2), angle};
    for (s16 step : rotationSteps) {
        MotionTiles tiles{};
        if (!MotionFootprint(display, tiles, nullptr, step) || !MotionFits(display, tiles, px, pz))
            return false;
    }
    return true;
}

OF_COMPACT bool MotionContact(const Displayed* display) {
    // Only a local host grip may issue an AcFtr command
    // without an Indoor contact. Verify the actual manager registration.
    if (visitGrip == Tilted && held == display && !guestScene && VisitingHost()) {
        ofBoot[9] = 0x632;
        Scene scene{};
        return ReadScene(scene) && scene.stage == managedStage && scene.manager &&
               InFurnitureSlots(scene, display->actor);
    }
    return OwnContact(contactTable, 0) &&
           OwnsTownSlot(*reinterpret_cast<const u32*>(contactTable), &display->argument);
}

extern "C" bool OutdoorTurnGate(const u8* actor, const s16* angle) {
    auto* display = Owner(actor);
    if (!display || !IsTown())
        return nativeMotionGate();
    if (held == display)
        display->releaseArmed = false;
    if (!FurnitureEditAllowed() || !angle || !MotionContact(display) || !TurnFits(*display, *angle))
        return false;
    insidePush = true;
    const bool allowed = nativeMotionGate();
    insidePush = false;
    if (allowed) {
        display->releaseArmed = false;
    }
    return allowed;
}

extern "C" bool OutdoorMotionGate(const u8* actor, const Center* offset, const s16* angle) {
    Displayed* display = Owner(actor);
    if (!display || !IsTown())
        return nativeMotionGate();
    if (held == display)
        display->releaseArmed = false;
    if (!FurnitureEditAllowed() || CurrentStage() != managedStage)
        return false;
    if (!offset)
        return OutdoorTurnGate(actor, angle);
    if (!MotionContact(display))
        return false;
    const int dx = of_std::lround(offset->x / 32.f), dz = of_std::lround(offset->z / 32.f);
    if (of_std::abs(dx) + of_std::abs(dz) != 1 || of_std::fabs(offset->x - 32.f * dx) > 0.1f ||
        of_std::fabs(offset->z - 32.f * dz) > 0.1f)
        return false;
    int px, pz;
    if (!At<bool (*)(int*, int*, u8, bool)>(playerTile)(&px, &pz, 4, true))
        return false;
    MotionTiles target{};
    if (!MotionFootprint(*display, target, offset, 0))
        return false;
    // During a pull the object occupies the tile the player is vacating.
    if (target.contains(px, pz)) {
        const int rx = px + dx, rz = pz + dz;
        Center after{};
        if (!WalkStep(px, pz, rx, rz, after))
            return false;
        px = rx;
        pz = rz;
    }
    if (!MotionFits(*display, target, px, pz))
        return false;
    if (!CanCarry(*display, dx, dz))
        return false;
    insidePush = true;
    const bool result = nativeMotionGate();
    insidePush = false;
    if (result) {
        display->releaseArmed = false;
    }
    return result;
}

using AppearReady = bool (*)(const u8*);
using SlideSound = u32 (*)(const u8*);
AppearReady appearReady{};
SlideSound slideSound{};
u32 soundMgrSlot{};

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

void PlayWithoutEmitter(const u8* actor, u32 cue) {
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

using SetActorState = bool (*)(u8*, u32);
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

extern "C" void FurnitureSpeakerRequest();
extern "C" void FurnitureSpeakerRelease();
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
extern "C" void FurnitureShopForeground();
extern "C" u32 OutdoorShopWriter(u8* actor) {
    // 0x4E5FAC also writes AutoCamp FG, but its matching clear at
    // 0x4E75FC only clears indoor stages. Keep the separate grid registration
    // at 0x5765B4. Player furniture belongs to the area sidecar.
    if (managedScene && Campground(managedStage) && CurrentStage() == managedStage && actor) {
        const auto* arg = *reinterpret_cast<const Placement* const*>(actor + 8);
        for (const auto& display : displays)
            if (arg == &display.argument && (!display.actor || display.actor == actor))
                return 0;
    }
    return OriginalCall(shopForeground);
}
extern "C" void FurnitureRemovalShop();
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

using StartAction = bool (*)(u8*, u32, const void*, u32);
StartAction startAction{};
OF_COMPACT void PickUp(Displayed& display, u8* player, u8 hand = 0) {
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

// Latch the original target at the native A action. A flower has no
// furniture grab state to keep the walking controller facing the target.
struct FlowerTarget {
    int x, z;
    unsigned face;
};
const Item* GripTarget(u8* player, FlowerTarget t) {
    if (!FlowerModelsEnabled() || unsigned(t.x) > 255 || unsigned(t.z) > 255 || !storageReady ||
        !Offline() || !InteractionFree(player) || !getField())
        return nullptr;
    auto* item = At<const Item* (*)(void*, int, int, u8)>(fieldFg)(getField(), t.x, t.z, 0);
    if (!Flower(item) || DisplayAt(t.x, t.z, 0))
        return nullptr;
    const auto* object = FlowerObject(t.x, t.z);
    return object && UsesFlowerModel(object) ? item : nullptr;
}
constexpr u32 FlowerTurned = 1u << 31;
// Use the same bank, motion IDs and blend arguments as ModuleIndoor's
// 0x62 and 0x68 entries. Do not enter their AcFtr contact callbacks.
void GripMotion(u8* player, unsigned id) {
    if (!animationReady.load())
        return;
    using Motion = bool (*)(u8*, u32, u32, u32, float, float, float, float, float, u32);
    At<Motion>(playerMotion)(player, id, 0, 0, 0.f, 1.f, id == 159 ? 4.f : 8.f, 6.f, 6.f, 15);
}
void TurnFlower(u8* player, FlowerTarget t, const Item* item, const float* stick) {
    const auto [x, z, face] = t;
    const float side = stick[face & 1] * (face < 2 ? -1.f : 1.f);
    const float along = stick[1 - (face & 1)];
    // SEAD left-stick release and engage thresholds, as in the field capture.
    if (of_std::fabs(side) < 0.25f && of_std::fabs(along) < 0.25f)
        flowerGrip &= ~FlowerTurned;
    if (flowerTurn.ticks || (flowerGrip & FlowerTurned))
        return;
    unsigned i = FlowerSlot(x, z);
    if (of_std::fabs(side) < 0.5f || of_std::fabs(side) <= of_std::fabs(along))
        return;
    flowerGrip |= FlowerTurned;
    // Use the same signed quarter-turn as furniture for both the saved
    // orientation and the model's 16-tick movement.
    const s8 direction = side > 0 ? 1 : -1;
    unsigned previous = 0;
    if (i == storage::NoSlot) {
        i = storage::FreeSlot();
        // A pending furniture debit can reserve the first free record.
        if (i == recoveryRecord) {
            const auto& rows = storage::Rows();
            while (i < rows.size() &&
                   (i == recoveryRecord || rows[i].active || storage::FlowerRow(rows[i])))
                ++i;
        }
    } else {
        previous = storage::Rows()[i].rotation;
    }
    const unsigned turns = (previous + direction) & 3u;
    storage::Record row{};
    if (turns)
        row = {item->ID, u16(storage::FlowerTag + managedStage), u8(x), u8(z), u8(turns), 0};
    if (i != storage::NoSlot && i != recoveryRecord && storage::Set(i, row)) {
        if (turns)
            IndexFlower(i);
        flowerTurn = {u8(x), u8(z), 16, direction};
        RefreshFlower(x, z);
        GripMotion(player, side > 0 ? 164 : 165);
        if (*reinterpret_cast<void**>(soundMgrSlot))
            At<void (*)(u32, const void*, const void*, bool)>(sharedSound)(
                0x010007da, player + 0x14, player, false);
    }
}

// ModuleIndoor normally selects these three resident commands. Each
// validates the destination through OutdoorMotionGate, and reports its
// accepted state via the existing state 3/4/5 hooks. No CRO pointer is
// retained and the player never enters an unlinked Indoor action.
__attribute__((section(".text.visit"), noinline)) void MoveVisitGrip(u8* player,
                                                                     const float* stick) {
    auto* actor = held->actor;
    if (!actor || actor[0x5f8] != 2 || actor[0x7a4] || held->placed.layer ||
        *reinterpret_cast<const u16*>(player + 0x5ae) || !VisitingHost())
        return;
    const unsigned face = ((*reinterpret_cast<const u16*>(player + 0x2e) + 0x2000) >> 14) & 3;
    int x, z;
    if (!At<bool (*)(int*, int*, u8, bool)>(playerTile)(&x, &z, 4, true) ||
        DisplayAt(x + (face == 1) - (face == 3), z + (face == 0) - (face == 2), 0) != actor)
        return;
    const float side = stick[face & 1] * (face < 2 ? -1.f : 1.f);
    const float along = stick[1 - (face & 1)] * ((face == 1 || face == 2) ? 1.f : -1.f);
    const auto& body = *reinterpret_cast<const Center*>(player + 0x14);
    const auto& start = *reinterpret_cast<const Center*>(actor + 0x14);
    gripOrigin = {body.x - start.x, 0, body.z - start.z};
    ofBoot[9] = 0x631;
    const bool turn = of_std::fabs(side) > of_std::fabs(along);
    const bool push = along > 0;
    const u32 entry = turn ? OF_visitTurn : push ? OF_visitPush : OF_visitPull;
    const u32 call = entry + (turn ? 0x20 : push ? 0x4c : 0x50);
    const u32 validator = sites[motionGateCall] - 0x6c;
    if (*reinterpret_cast<const u32*>(entry) != (turn ? 0xe92d4070u : 0xe92d4030u) ||
        *reinterpret_cast<const u32*>(call) !=
            (0xeb000000u | (((validator - call - 8) >> 2) & 0xffffff)))
        return;
    if (turn) {
        const s16 angle = side > 0 ? 0x4000 : -0x4000;
        if (reinterpret_cast<bool (*)(u8*, const s16*, bool)>(entry)(actor, &angle, false))
            GripMotion(player, side > 0 ? 164 : 165);
    } else if (reinterpret_cast<bool (*)(u8*, s16)>(entry)(actor, s16(face << 14)))
        GripMotion(player, push ? 163 : 161);
}

// Only substitute the local walking vector. The shared controller and the
// native action buttons remain untouched, including Y pickup and tool use.
extern "C" void FlowerStick();
extern "C" const float* ReadFlowerStick(u8* player) {
    const auto* stick = OF_ORIGINAL(playerStickCall, const float*);
    if ((!flowerGrip && !visitGrip) || player != localPlayer(4, false))
        return stick;
    const auto motion = *reinterpret_cast<const u16*>(player + 0x224);
    const bool turning = motion == 164 || motion == 165;
    static constexpr float neutral[2] = {};
    if (visitGrip) {
        if (VisitMoving())
            return neutral;
        if (held && held->actor && ActiveDisplay(held->actor) && PocketsClosed() &&
            At<bool (*)(u32)>(holdButton)(1) && (player[0x1a9] == 6 || !player[0x1a9])) {
            const bool tilt = of_std::fabs(stick[0]) >= 0.5f || of_std::fabs(stick[1]) >= 0.5f;
            if (tilt)
                held->releaseArmed = false;
            bool company = false;
            if (!tilt)
                visitGrip = Holding;
            if (tilt && !guestScene && visitGrip == Holding && FurnitureEditAllowed(&company)) {
                ofBoot[9] = 0x630;
                visitGrip = Tilted;
                MoveVisitGrip(player, stick);
            }
            if (!company) {
                if (!VisitMoving() && motion != 159)
                    GripMotion(player, 159);
                return neutral;
            }
            At<void (*)(u8*, u32, u32, const void*)>(visitorRejection)(player, 9, 1,
                                                                       held->actor + 0x14);
        }
        visitGrip = Released;
        if (motion >= 159 && motion <= 165 && (player[0x1a9] == 6 || !player[0x1a9]))
            At<void (*)(u8*, float)>(flowerIdle)(player, 4.f);
        return neutral;
    }
    auto& turn = flowerTurn;
    if (turn.ticks) {
        const bool active =
            managedScene && !guestScene && CurrentStage() == managedStage && Offline();
        if (!active || !InteractionFree(player) || At<Gate>(saving)())
            turn.ticks = 0;
        else
            --turn.ticks;
        if (active)
            RefreshFlower(turn.x, turn.z);
        if (turn.ticks)
            return neutral;
        turn = {};
    }
    const FlowerTarget t{int((flowerGrip >> 8) & 255), int(flowerGrip & 255),
                         (flowerGrip >> 16) & 3};
    int px, pz;
    if (managedScene && !guestScene && CurrentStage() == managedStage &&
        At<bool (*)(u32)>(holdButton)(1) && !At<bool (*)(u32)>(trigButton)(1 | 16) &&
        !At<Gate>(saving)() && At<bool (*)(int*, int*, u8, bool)>(playerTile)(&px, &pz, 4, true) &&
        px + (t.face == 1) - (t.face == 3) == t.x && pz + (t.face == 0) - (t.face == 2) == t.z) {
        if (const auto* item = GripTarget(player, t)) {
            if (turning && At<bool (*)(u8*, unsigned)>(flowerMotionEnd)(player + 0x1b4, 0))
                GripMotion(player, 159);
            TurnFlower(player, t, item, stick);
            return neutral;
        }
    }
    if ((motion == 159 || turning) && (player[0x1a9] == 6 || !player[0x1a9])) {
        // Let a quick release finish the turn while stationary. Never
        // withhold walking input or replace another action's animation.
        if (turning && stick[0] == 0 && stick[1] == 0 && !At<bool (*)(u32)>(trigButton)(1 | 16) &&
            InteractionFree(player) &&
            !At<bool (*)(u8*, unsigned)>(flowerMotionEnd)(player + 0x1b4, 0))
            return stick;
        At<void (*)(u8*, float)>(flowerIdle)(player, 4.f);
    }
    flowerGrip = 0;
    return stick;
}

// Keep VFP contact math and the native hook entry in ARM. The action
// selection fits in Thumb alongside the other streaming callbacks.
__attribute__((noinline)) bool MakeGripContact(u8* actor, u8* player, int x, int z, int dx,
                                               int dz) {
    Center normal{-float(dx), 0, -float(dz)};
    Center tile, pos;
    At<void (*)(Center*, int, int)>(groundCenter)(&tile, x, z);
    of_std::memcpy(&pos, player + 0x14, sizeof(pos));
    const float gap = (tile.x - pos.x) * dx + (tile.z - pos.z) * dz - 16.f;
    if (gap > 16.f || of_std::fabs(tile.y - pos.y) > 1.f)
        return false;
    At<void (*)(u8*, const Center*, u8*, float)>(contactGeometry)(actor, &normal, player,
                                                                  of_std::max(0.f, gap));
    return true;
}
OF_COMPACT __attribute__((noinline)) bool HandlePlayerActionImpl(u8* player, bool probe) {
    struct RestoreProbe {
        bool previous;
        ~RestoreProbe() {
            actionProbe = previous;
        }
    } scope{actionProbe};
    actionProbe |= probe;
    if (VisitMoving() && player == localPlayer(4, false))
        return true;
    if (managedScene && !guestScene && Offline() && !storage::Ready())
        return playerAction(player, probe);
    if (!managedScene || CurrentStage() != managedStage || player != localPlayer(4, false) ||
        (player[0x8c7] & 1) || (player[0x8c5] & 0x20) ||
        At<bool (*)(u32, bool)>(checkOrder)(14, false))
        return playerAction(player, probe);
    const auto trigger = At<bool (*)(u32)>(trigButton);
    const bool pickup = trigger(16);
    int x, z;
    const bool press = trigger(1);
    if ((pickup || press || At<bool (*)(u32)>(holdButton)(1)) && PocketsClosed() &&
        !At<Gate>(saving)() && At<bool (*)(int*, int*, u8, bool)>(playerTile)(&x, &z, 4, true)) {
        const unsigned face = ((*reinterpret_cast<const u16*>(player + 0x2e) + 0x2000) >> 14) & 3;
        constexpr int dx[] = {0, 1, 0, -1}, dz[] = {1, 0, -1, 0};
        x += dx[face];
        z += dz[face];
        if (!probe && flowerTurn.ticks)
            return true;
        if (!probe && !pickup && !guestScene) {
            if (press) {
                flowerGrip = 0;
                const FlowerTarget target{x, z, face};
                if (const auto* item = GripTarget(player, target)) {
                    flowerGrip = (1u << 18) | (face << 16) | (x << 8) | z;
                    GripMotion(player, 159);
                    TurnFlower(player, target, item,
                               reinterpret_cast<const float*>(player + 0x90c));
                }
            }
            if (flowerGrip)
                return true;
        }
        if (pickup && !guestScene && FurnitureEditAllowed()) {
            SurfaceQuery q{};
            if (FindSurface(q, player)) {
                if (!probe && (!q.hit->actor || Live(*q.hit)))
                    PickUp(*q.hit, player, q.hand);
                return true;
            }
        }
        if (auto* found = AtUnit(x, z, nullptr, 0); found && !found->retiring) {
            auto& display = *found;
            if (!pickup && press && !Live(display) && ReadyView(display) &&
                !of_std::memcmp(display.visual->resource->path + 11, "int_hnw_", 8)) {
                if (probe)
                    return true;
                if (InteractionFree(player) && RenderSession()) {
                    display.wakeTap = true;
                    pendingTap = &display;
                    tapFrames = 0;
                    return true;
                }
            }
            if (display.actor &&
                (display.actor[0xe] != 1 || display.actor[0xf] || display.actor[0x5f8] != 2))
                return playerAction(player, probe);
            const bool online = !Offline() || guestScene;
            if (online) {
                // Visitor Y belongs to the native loose-item path. Never
                // turn it into an A grip or a furniture inventory credit.
                if (guestScene && pickup)
                    return playerAction(player, probe);
                if (!display.actor || !FriendVisit())
                    return true;
                // The grip belongs to the table. FinishInteraction resolves
                // its live upper target again on release.
                const bool usable =
                    !pickup &&
                    (display.actor[0x7a5] || GripInteraction(display.actor) || DisplayAt(x, z, 1));
                const bool lockedHost = !guestScene && !FurnitureEditAllowed();
                if (!guestScene && pickup && !lockedHost) {
                    if (!probe)
                        PickUp(display, player);
                    return true;
                }
                if (pickup) {
                    // ModuleIndoor+524F8 maps the shared-house result to SYS_Error 9.
                    if (!probe && !held)
                        At<void (*)(u8*, u32, u32, const void*)>(visitorRejection)(
                            player, 9, 1, display.actor + 0x14);
                    return true;
                }
                // A visitor goes through the same alignment, effort and release
                // actions as in a villager's house. Motion gates stay host-only.
                if (!GrabActionsLinked() || !animationReady.load()) {
                    if (press && !actionProbe && !display.switchConsumed &&
                        InteractionFree(player)) {
                        held = &display;
                        display.releaseArmed = usable;
                        tapFrames = 0;
                        ofBoot[9] = 0x600 | (guestScene ? 1u : lockedHost ? 2u : 3u);
                        visitGrip = Holding;
                        GripMotion(player, 159);
                    }
                    return true;
                }
            } else if (pickup) {
                if (!probe)
                    PickUp(display, player);
                return true;
            }
            if (!display.actor)
                return playerAction(player, probe);
            // A can be pressed just before the collision callback reports
            // contact. Retry alignment while held only for this owned actor.
            if (!press && !pickup && held != &display &&
                (display.switchConsumed ||
                 !OwnsTownSlot(*reinterpret_cast<const u32*>(contactTable), &display.argument) ||
                 *reinterpret_cast<const u16*>(player + 0x5ae) || !(player[0x171] & 0x20) ||
                 (player[0x1a9] != 6 && player[0x1a9] != 0)))
                return playerAction(player, probe);
            if (!GrabActionsLinked()) {
                if (!probe && trigger(1)) {
                    const char* reason = "Movement: Indoor load not observed";
                    switch (indoorLoad.load()) {
                    case IndoorLoad::FileRead:
                        reason = "Movement: Indoor image did not reach linker";
                        break;
                    case IndoorLoad::NoImageSpace:
                        reason = "Movement: insufficient Indoor image space";
                        break;
                    case IndoorLoad::SizeMismatch:
                        reason = "Movement: Indoor workspace size mismatch";
                        break;
                    case IndoorLoad::Busy:
                        reason = "Movement: Indoor workspace in use";
                        break;
                    case IndoorLoad::Rejected:
                        reason = "Movement: game loader refused Indoor";
                        break;
                    case IndoorLoad::Loaded:
                        reason = "Movement: Indoor callbacks unbound";
                        break;
                    case IndoorLoad::Requested:
                        break;
                    }
                    OSD::Notify(reason);
                }
                return playerAction(player, probe);
            }
            auto* record = reinterpret_cast<u32*>(contactTable);
            const bool newContact = *record == ~0u;
            if (newContact && !MakeGripContact(display.actor, player, x, z, dx[face], dz[face]))
                return playerAction(player, probe);
            if (!OwnsTownSlot(*record, &display.argument))
                return playerAction(player, probe);
            // The indoor contact geometry uses zero for its floor plane.
            // The player copies all three alignment coordinates at 0x6546AC.
            auto* points = reinterpret_cast<float*>(record);
            const float floor = *reinterpret_cast<const float*>(display.actor + 0x18);
            points[0x24 / 4] = floor;
            points[0x30 / 4] = floor;
            if (!probe) {
                held = &display;
                if (!pickup && press && !actionProbe && !display.switchConsumed) {
                    display.releaseArmed = true;
                    tapFrames = 0;
                }
                of_std::memcpy(gripRecord, record, sizeof(gripRecord));
                of_std::memcpy(&gripOrigin, display.actor + 0x14, sizeof(gripOrigin));
            }
            // Keep native A priorities (including ordinary interactions), then
            // ask the native grab predicate before supplying outdoor contact.
            const bool reach =
                GripInteraction(display.actor) && !*reinterpret_cast<const u16*>(player + 0x5ae) &&
                (player[0x171] & 0x20) && player[0x1a9] == 6 && !At<u8* (*)()>(talkActor)();
            bool accepted =
                !online && !reach &&
                (playerAction(player, probe) || At<PlayerAction>(playerGrab)(player, probe));
            // Outdoor free roam lacks the indoor input bit at player + 0x174.
            // Use native grip alignment only for an empty-handed contact.
            if (!accepted && !*reinterpret_cast<const u16*>(player + 0x5ae) &&
                (player[0x171] & 0x20) && (player[0x1a9] == 6 || player[0x1a9] == 0)) {
                accepted =
                    probe || At<bool (*)(u8*, const float*, const u16*)>(startGrip)(
                                 player, points + 8, reinterpret_cast<const u16*>(record + 14));
            }
            if (probe && newContact)
                *record = ~0u;
            if (!probe && !accepted) {
                held = nullptr;
                display.releaseArmed = false;
            }
            return accepted || online;
        }
    }
    return playerAction(player, probe);
}
bool HandlePlayerAction(u8* player, bool probe) {
    return HandlePlayerActionImpl(player, probe);
}
constexpr u32 displayAction = 0x40;

struct PocketRow {
    u8 active, pad[3];
    u32 zero, context, label, arg0, arg1, action;
    u8 style, reserved[3];
};
static_assert(sizeof(PocketRow) == 32);

// Only the host can display furniture. Visitor drops use LooseDrop.
OF_COMPACT bool ShowDisplay(bool pocketFurniture = false) {
    const auto state = status.load();
    return (state == Status::Ready || state == Status::Refused || state == Status::Created ||
            state == Status::Busy) &&
           !guestScene && managedScene && CurrentStage() == managedStage &&
           (Offline() || (pocketFurniture && VisitingHost())) && !At<bool (*)()>(saving)();
}
} // namespace

extern "C" void FurnitureContactStage();
extern "C" void FurnitureMotionGate();
extern "C" void FurnitureTurnGate();
extern "C" void FurnitureTurnSound();
extern "C" void FurnitureAppendPocketRow();
extern "C" void OF_AppendPocketInline();
extern "C" void FurniturePocketAction();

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

Hook groundHooks[visitMessage - pattern0 + 1];
extern "C" void FurnitureDesignRows();
extern "C" u32 OutdoorDesignRows(u8* menu, u32 count, PocketRow* rows, void* pattern) {
    if (count >= 2 && count <= 5 && ShowDisplay() && rows[count - 1].action == 7) {
        bool ground = managedStage != 0;
        bool display = !At<bool (*)(void*)>(designRestricted)(pattern);
        for (unsigned i = 0; i < count; ++i) {
            if (rows[i].action == 4)
                ground = false;
            if (rows[i].action == 2)
                display = false;
        }
        if (display)
            designSlot = true;
        auto& mask = *reinterpret_cast<u16*>(menu + 1474);
        const unsigned pocketActions[] = {4u, 2u};
        for (unsigned action : pocketActions) {
            if (count == 6 || !(action == 4 ? ground : display))
                continue;
            unsigned j = count - 2;
            rows[j + 2] = rows[j + 1];
            rows[j + 1] = rows[j];
            rows[j].label = action == 4 ? 0x13e : 0x13f;
            rows[j].action = action;
            rows[j].style = 7;
            const unsigned low = (1u << j) - 1;
            mask = (mask & low) | ((mask & ~low) << 1) | ((action == 2) << j);
            ++count;
        }
    }
    OF_ORIGINAL(designRows, void, menu, count, count - 1);
    return count;
}
bool DesignAccess(void* menu, u32 kind, u32 arg) {
    return ShowDisplay() || OF_ORIGINAL(designAccess, bool, menu, kind, arg);
}
int DesignCheck(Placement* out, u32 slot, u32 mode) {
    if (!ShowDisplay())
        return OF_ORIGINAL(designCheck, int, out, slot, mode);
    return storageReady && FreeBanks() && storage::FreeSlot() != storage::NoSlot ? 0 : 4;
}
int DesignPlace(Placement* out, const Item* item, const Center* pos, u32 yaw, u32 mode) {
    if (!managedScene || CurrentStage() != managedStage)
        return OF_ORIGINAL(designPlace, int, out, item, pos, yaw, mode);
    *out = {};
    if (!ShowDisplay() || !IsDesign(*item))
        return 4;
    insideDisplay = true;
    const int result = PrepareFurniture(*out, *item);
    insideDisplay = false;
    if (result)
        *out = {};
    return result;
}
void* DesignCreate(const Placement* arg) {
    if (!managedScene || CurrentStage() != managedStage)
        return OF_ORIGINAL(designCreate0, void*, arg);
    if (!ShowDisplay() || !IsDesign(arg->item) || !storageReady || displays.full())
        return nullptr;
    const auto slot = storage::FreeSlot();
    if (slot == storage::NoSlot || !FreeBanks())
        return nullptr;
    auto& display = displays.emplace_back();
    display.placed = *arg;
    display.recordSlot = slot;
    if (!storage::Set(slot, RowFor(display)) || !Spawn(display)) {
        storage::Set(slot, {});
        displays.pop_back();
        pendingStep = {};
        return nullptr;
    }
    Index(display);
    if (pendingStep.player)
        of_std::memcpy(pendingStep.player + 0x14, &pendingStep.end, sizeof(Center));
    pendingStep = {};
    return display.actor;
}

// The pocket row, drag highlight and release share this predicate.
// Preserve slot locks and native item exclusions on all three paths.
bool queryingDrop{};
OF_COMPACT bool LooseDrop(const Item* item) {
    if (!ExtraGround() || !item || At<Gate>(saving)())
        return false;
    if (!guestScene)
        return ShowDisplay(true);
    return !(item->ID >= 0x2000 && item->ID <= 0x372a) &&
           (powerPage || visitCursor == storage::Capacity) && LoadGround(getField()) &&
           GroundFree() != storage::NoSlot;
}
bool DropMenu(void* pockets, const Item* item, u32 lock) {
    const bool outdoor = LooseDrop(item);
    if (guestScene && ExtraGround() && !outdoor)
        return false;
    // The five native foreground rocks lack ordinary pocket item metadata.
    if (outdoor && !lock && item && item->ID >= 0x98 && item->ID <= 0x9c)
        return true;
    queryingDrop = outdoor;
    const bool result = OF_ORIGINAL(dropMenu, bool, pockets, item, lock);
    queryingDrop = false;
    return result;
}
bool DropArea() {
    return queryingDrop || OF_ORIGINAL(dropArea, bool);
}
// The Y handler tests the narrower village/island mask before 661524.
// Its native pickup still handles item class, animation, pockets and FG credit.
OF_COMPACT bool OwnedGround(const Item* cell) {
    if (!cell || !groundField || groundField != getField() || !ExtraGround() || !managedScene ||
        managedStage != CurrentStage())
        return false;
    // Match the exact live cell, including flags, on both consoles.
    const unsigned count = guestScene ? guestDropCount : storage::Capacity;
    for (unsigned i = 0; i < count; ++i) {
        const auto& row = GroundRow(i);
        if (row.active && row.rotation == managedStage && Item(row.id, row.flags) == *cell &&
            GroundCell(row.x, row.z) == cell)
            return true;
    }
    // A drop may be rendered synchronously inside the field writer before
    // the sidecar is updated. Only accept a validated empty-to-item change.
    for (const auto& watch : watches)
        if (watch.frames && watch.before.ID == 0x7ffe && cell->ID != 0x7ffe &&
            GroundCell(watch.x, watch.z) == cell)
            return true;
    return false;
}
bool CampFurniture(const Item* cell) {
    if (Campground(managedStage)) {
        // CreateFieldObject keeps the exact pointer returned by GroundLoad
        // for both shop probes. Never claim a shop copy of the same item.
        auto* top =
            displays.fromStart(reinterpret_cast<void*>(u32(cell) - offsetof(Displayed, placed)));
        if (top && !top->removed && Loose(top->placed) && CurrentStage() == managedStage)
            return false;
        if (OwnedGround(cell))
            return false;
    }
    return OF_ORIGINAL(campDropShop, bool, cell);
}
const Item* PickupCell(void* field, int x, int z, u8 layer) {
    const auto* cell = OF_ORIGINAL(pickupCell, const Item*, field, x, z, layer);
    if (!layer && managedScene && ExtraGround() && CurrentStage() == managedStage &&
        field == getField() && !OwnedGround(cell))
        return nullptr;
    return cell;
}
// The field mask is also called while the player is idle. At that BL,
// r4 is the player, sp[0..1] the tile, and sp+44 the initialized item.
// Result 2 rejoins the native balloon path after the two FG searches.
extern "C" __attribute__((naked)) void PickupArea() {
    asm volatile("mov r0,lr\nmov r1,r4\nmov r2,sp\npush {r4,lr}\n"
                 "bl OutdoorItemProbe\npop {r4,lr}\ncmp r0,#2\n"
                 "addeq lr,lr,#0x5c\nbx lr");
}
extern "C" OF_COMPACT unsigned OutdoorItemProbe(u32 caller, const u8* player, int* frame) {
    if (caller == OF_itemBalloon + 4) {
        if (!query && !displays.empty() && !held && !picking && ShowDisplay() &&
            player == localPlayer(4, false)) {
            SurfaceQuery q{};
            // Filter after targeting so a displayed object cannot reveal a drop behind it.
            if (FindSurface(q, player) && Loose(q.hit->placed)) {
                const auto& placement = q.hit->placed;
                frame[0] = placement.x;
                frame[1] = placement.z;
                *reinterpret_cast<Item*>(frame + 11) = placement.item;
                return 2;
            }
        }
        return OF_ORIGINAL(pickupArea, bool);
    }
    return OF_ORIGINAL(pickupArea, bool) ||
           (ExtraGround() &&
            (ShowDisplay() || (AssignedToVisit() && managedScene &&
                               CurrentStage() == managedStage && !At<Gate>(saving)())) &&
            groundField && groundField == getField());
}

extern "C" void FurnitureWriteCell();
// 2FCA24 converts world units into acre and cell coordinates. Its BL to
// 57C7C8 returns success only after the foreground item copy at 57C854.
extern "C" OF_COMPACT bool OutdoorWriteCell(void* acre, const Item* value, int ux, int uz,
                                            u32 layer, void* field, int ax, int az) {
    const unsigned x = unsigned(ax) * 16 + ux, z = unsigned(az) * 16 + uz;
    bool track = !layer && field && field == groundField && managedScene && ExtraGround() &&
                 unsigned(x) <= 255 && unsigned(z) <= 255 && CurrentStage() == managedStage &&
                 LoadGround(field) && !At<bool (*)()>(saving)();
    unsigned i = storage::NoSlot;
    if (track) {
        auto* cell = GroundCell(x, z);
        i = GroundIndex(x, z);
        // A shop restock or event spawn is not a player's dropped item.
        bool requested = false;
        for (const auto& watch : watches)
            if (watch.frames && watch.x == x && watch.z == z)
                requested = true;
        track = cell && (i == storage::NoSlot ? cell->ID == 0x7ffe && requested
                                              : Item(GroundRow(i).id, GroundRow(i).flags) == *cell);
    }
    if (!OF_ORIGINAL(writeCell, bool, acre, value, ux, uz, layer))
        return false;
    // Preserve orientation across watering and wilt/revival writes. A
    // successful removal clears it even if the same species is replanted.
    if (!layer && x < 256 && z < 256 && flowerIndex[FlowerBucket(x, z)] && storageReady &&
        managedScene && !guestScene && CurrentStage() == managedStage && field == getField() &&
        Offline()) {
        const auto slot = FlowerSlot(x, z);
        if (slot != storage::NoSlot && !Flower(value))
            storage::Set(slot, {});
    }
    if (track) {
        const auto* cell = GroundCell(x, z);
        if (cell && cell->ID != 0xffff)
            MirrorGround(i, x, z, *cell);
    }
    return true;
}
bool groundSearch{}, droppingRock{};
int DesignGround(u32 slot, u32 owner) {
    groundSearch = ShowDisplay() && managedStage != 0;
    const int result = OF_ORIGINAL(designGround, int, slot, owner);
    groundSearch = false;
    return result;
}
// Both pocket checks call 0026FE64. Only flower bags and wearable
// flowers get the extra area permission, never saplings or bush starts.
bool PlantMenu(void* pockets, const Item* item) {
    if (OF_ORIGINAL(plantMenu, bool, pockets, item))
        return true;
    if (!ExtraGround() || !ShowDisplay() || !item || At<bool (*)(const Item*)>(emptyFg)(item))
        return false;
    const auto kind = At<u32 (*)(const Item*)>(songKind)(item);
    return kind == 54 || kind == 64;
}
bool planting{};
int PlantGround(const Item* item) {
    planting = groundSearch = ExtraGround() && ShowDisplay();
    const int result = OF_ORIGINAL(plantGround, int, item);
    planting = groundSearch = false;
    return result;
}
extern "C" int PocketGround(const Item*);
extern "C" OF_COMPACT int OutdoorDrop(const Item* item, u32 menu) {
    if (item && ShowDisplay(true) && FurnitureEditAllowed() && storageReady && storage::Ready() &&
        !displays.full()) {
        int x, z;
        u8 layer = 0;
        probingDrop = true;
        bool found = At<bool (*)(int*, int*, u8*, u32, bool)>(findUnit)(&x, &z, &layer, 0, false);
        probingDrop = false;
        if (found && layer == 1) {
            const u32 slot = *reinterpret_cast<const u32*>(menu + 0xcc);
            const u32 save = At<u32 (*)()>(savePlayer)();
            const u32 pockets = save + 0x6bd0;
            const auto record = storage::FreeSlot();
            Placement placement{*item, u8(x), u8(z), 0, 1, 0xff, {}};
            if (!save || slot >= 16 || record == storage::NoSlot || !FurnitureEditAllowed() ||
                pocketLock(menu + 0x1ec0, slot) ||
                reinterpret_cast<Item*>(pockets)[slot] != placement.item ||
                reinterpret_cast<u8*>(pockets)[0x40 + slot] || !AcresHaveRoom(placement))
                return -1;
            auto& display = displays.emplace_back();
            display.placed = placement;
            display.recordSlot = record;
            if (!storage::Set(record, RowFor(display))) {
                displays.pop_back();
                return -1;
            }
            const Item empty(0x7ffe);
            debitSlot(pockets, slot, &empty, 0, 1);
            if (reinterpret_cast<Item*>(pockets)[slot] != empty) {
                storage::Set(record, {});
                displays.pop_back();
                return -1;
            }
            Index(display);
            if (VisitingHost())
                placementNotices = 14;
            // fgobj::PlaceAction::Update, PLACE_TYPE_THROW. The sidecar
            // owns the cell, so only dispatch the presentation phase.
            struct Throw {
                Item replace, fg1, fg2;
                u8 layer, player, x, z, type, state, offset[3], stage;
            };
            static_assert(sizeof(Throw) == 0x16);
            Throw action{empty,
                         placement.item,
                         placement.item,
                         1,
                         u8(At<u32 (*)()>(localNumber)()),
                         placement.x,
                         placement.z,
                         10,
                         1,
                         {},
                         u8(managedStage)};
            creatingLoose = &placement;
            At<void (*)(Throw*)>(throwSurface)(&action);
            creatingLoose = nullptr;
            display.coldFrames = action.state == 2;
            At<void (*)(u32, u32)>(reloadPocketIcon)(menu + 0x1ec0, slot);
            return -2;
        }
    }
    groundSearch = LooseDrop(item);
    if (guestScene && ExtraGround() && !groundSearch)
        return -1;
    droppingRock = groundSearch && item && item->ID >= 0x98 && item->ID <= 0x9c;
    const int result = OF_ORIGINAL(pocketGround, int, item);
    droppingRock = false;
    groundSearch = false;
    return result;
}
OF_COMPACT __attribute__((noinline)) bool GroundUnitImpl(int x, int z, u8 stage, u32 mode,
                                                         bool check);
bool GroundUnit(int x, int z, u8 stage, u32 mode, bool check) {
    return GroundUnitImpl(x, z, stage, mode, check);
}
OF_COMPACT bool GroundUnitImpl(int x, int z, u8 stage, u32 mode, bool check) {
    if (probingDrop && Occupied(x, z))
        return false;
    if (!groundSearch || (mode != 0 && mode != 2 && !(planting && mode == 1)))
        return OF_ORIGINAL(groundUnit, bool, x, z, stage, mode, check);
    if (!getField() || unsigned(x) > 255 || unsigned(z) > 255 || Occupied(x, z))
        return false;
    if (droppingRock) {
        int px, pz;
        if (!At<bool (*)(int*, int*, u8, bool)>(playerTile)(&px, &pz, 4, true) ||
            (x == px && z == pz))
            return false;
    }
    if (ExtraGround() && (!LoadGround(getField()) || GroundFree() == storage::NoSlot ||
                          GroundIndex(x, z) != storage::NoSlot))
        return false;
    const auto* cell = At<const Item* (*)(void*, int, int, u8)>(fieldFg)(getField(), x, z, 0);
    return cell && cell->ID == 0x7ffe && ClearFurnitureUnit(x, z);
}
Item* GroundLoad(void* field, int x, int z, u8 layer) {
    if (layer == 1 && managedScene && CurrentStage() == managedStage && field == getField()) {
        auto* display = AtUnit(x, z, nullptr, 1);
        if (display && Loose(display->placed))
            return &display->placed.item;
    }
    if (!layer && !groundField && managedScene && ExtraGround())
        LoadGround(field);
    return OF_ORIGINAL(groundLoad, Item*, field, x, z, layer);
}
bool GroundOp(const u8* op) {
    if (!OF_ORIGINAL(groundOp, bool, op))
        return false;
    if (!managedScene || !ExtraGround() || (op[14] & 1) ||
        (op[18] != 165 && op[18] != managedStage) || !LoadGround(getField()))
        return true;
    const u8 x = op[19], z = op[20];
    const auto* cell = GroundCell(x, z);
    if (!cell)
        return true;
    const unsigned index = GroundIndex(x, z);
    if (index == storage::NoSlot) {
        if (cell->ID != 0x7ffe)
            return true;
    } else {
        const auto& row = GroundRow(index);
        if (Item(row.id, row.flags) != *cell)
            return true;
    }
    GroundWatch* free = nullptr;
    for (auto& watch : watches) {
        if (watch.frames && watch.x == x && watch.z == z) {
            watch.frames = 180;
            return true;
        }
        if (!watch.frames)
            free = &watch;
    }
    if (!free || (cell->ID == 0x7ffe && GroundFree() == storage::NoSlot))
        return false;
    *free = {x, z, 180, *cell};
    return true;
}

struct InteractionCall {
    Site site;
    u32 callback;
    Hook hook;
};
InteractionCall interactions[] = {{previewBind, (u32)BindPreview, {}},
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
Hook stereoCommandHook, stereoRecordHook, transitionHook, commandHook, noteHook, tvUnloadHook;

static bool InstallFailure(unsigned line) {
    ofBoot[3] = line;
    OSD::Notify(Utils::Format("install refused at source line %u", line));
    return false;
}
OF_COMPACT bool PrepareInteractions() {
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

OF_COMPACT bool Install() {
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

OF_COMPACT void Remove() {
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
