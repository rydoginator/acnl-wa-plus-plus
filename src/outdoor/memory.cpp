#include "outdoor/internal.hpp"

namespace furniture {
of_std::atomic<IndoorLoad> indoorLoad{IndoorLoad::Requested};
void* visitHeap{};
void* systemHeap{};
// The SDK sizes the normal heap from remaining commit at 11CD2C.
// Keep the large actor and stereo pools out of that startup calculation.
// They share the offline NoDevice parent already used by the CRO loader.
NativeBuffer displayMemory{}, stereoMemory{};
static u8* dedicatedPools{};
u32 visitExtra{};
bool newConsole{};
static u32 voiceReservation{};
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
OF_COMPACT bool AllocateScenePools(bool visiting, unsigned stage) {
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
OF_COMPACT void ReleaseScenePools() {
    displays.bind(nullptr);
    StereoPool::bind(nullptr, 0);
    stereoMemory.release();
    displayMemory.release();
}
void* tvBuffers[2]{};
void* tvParent{};
TvAllocator tvAllocator{};
bool (*hasTvHeaps)(){};
void* StructureHeap() {
    return *reinterpret_cast<void**>(netHeapSlot - 0x40);
}
// BsFtrMgr uses heapGlobals + 4, the parent of StrcHeap.
void* StageHeap() {
    return *reinterpret_cast<void**>(netHeapSlot - 0x60);
}
void* modelRoot{};
u32 modelRootSize{};
void* FurnitureAudioParent() {
    if (newConsole && (!managedStage || managedStage == titleTown))
        return modelRoot;
    return managedStage == Street ? StageHeap() : StructureHeap();
}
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
        auto* structure = StructureHeap();
        // Before structures load, a free-space sample includes future
        // houses and the town tree. Only the deferred offline village has
        // a post-load sample. Keep TV setup's contiguous budget if it fits,
        // otherwise preserve the town sound page and native reserve.
        u32 reserve = 0x130000;
        if (structuresFirst)
            reserve = SpareBanks(structure, 0, tvReserve) ? tvReserve : townAudioPage + 0x18000;
        u32 structureBanks = SpareBanks(structure, reserve, 0x1a000);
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
} // namespace furniture
