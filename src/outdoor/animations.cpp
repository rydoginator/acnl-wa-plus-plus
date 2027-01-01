#include "outdoor/internal.hpp"

namespace furniture {
ReadStageFile readStageFile{};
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
} // namespace furniture
