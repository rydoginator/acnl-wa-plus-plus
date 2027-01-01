#include "outdoor/internal.hpp"

namespace furniture {
LoadCro loadCro{};
UnloadCro unloadCro{};
u32 netHeapSlot{};
ModuleWorkspace workspaces[] = {
    {"ModuleFtr", 0x2c000, 0x48000, 0x80, 0xf34, ftrWorkspace, {0}},
    {"ModuleIndoor", 0x6b000, 0x8f000, 0x5b4, 0x1020, indoorWorkspace, {0}},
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
Hook blockedEntryHook, motionFloorHook, removalShopHook, shopForegroundHook, speakerRequestHook,
    speakerReleaseHook, fieldGainHook;
MusicStage isMusicStage{};
bool outdoorMusic{};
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

OF_COMPACT void BindGyroid(u32 handle, u32 offset, u32 size, u32 liveSetter) {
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

OF_COMPACT void UnbindGyroid() {
    gyroidModule = {};
}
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
// Save the RO result before 0x34CB08 converts all errors to a null handle.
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
} // namespace furniture
