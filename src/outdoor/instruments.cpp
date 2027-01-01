#include "outdoor/internal.hpp"

namespace furniture {
static SoundRequest instrumentRequest{};
alignas(8) u8 instrumentHeap[0x20]{};
void* instrumentBacking{};
static void* instrumentParent{};
alignas(8) u8 extraInstrumentHeap[0x20]{};
static void* extraInstrumentBacking{};
// A stock-memory session can identify as New 3DS without either extra
// arena. Only borrow from StrcHeap once the town field is running.
OF_COMPACT void* TownFallbackHeap(u32 bytes, bool sound, u32* measured) {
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
OF_COMPACT void* InitInstrumentHeap(void* heap, void* parent, u32 size, void* backing) {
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
} // namespace furniture
