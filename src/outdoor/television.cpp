#include "outdoor/internal.hpp"

namespace furniture {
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
} // namespace furniture
