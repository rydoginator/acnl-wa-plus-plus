#ifdef OF_TREE_HEAP
#include "outdoor/internal.hpp"
#ifdef OF_TRACE_TREE
#include "native_fs.hpp"
#endif

namespace furniture {
namespace {
#ifdef OF_TRACE_TREE
struct Request {
    u32 address, caller, submitted, processed, bytes, alignment, buffer;
    char path[72];
};
struct Report {
    u32 magic, caller, allocator, structure, stage, original, result;
    u32 structureFree, structureMax, stageFree, stageMax, banks, tv, stageAfter;
    Request nodes[2];
};
of_std::atomic<u32> watched{};
of_std::atomic<u32> finished{};
#else
// tree.S records non-owning request addresses before queue publication.
struct Submission {
    u32 request, heap, caller;
};
struct Report {
    u32 next;
    Submission recent[16];
    u32 magic, caller, allocator, requested, name, structure, structureFree, structureMax;
    u32 stage, stageFree, stageMax, banks, tv, structureState, deferred;
};
static_assert(offsetof(Report, recent) == 4 && sizeof(Submission) == 12);
#endif
static_assert(sizeof(Report) == 256);

u32 FreeBytes(void* heap) {
    const auto methods = *static_cast<const u32* const*>(heap);
    return reinterpret_cast<u32 (*)(void*)>(methods[0x3c / 4])(heap);
}
} // namespace

extern "C" {
Report treeReport{};
}

// The native allocator retains ownership of both heaps.
extern "C" OF_COMPACT void* treeResourceHeap(void* child, u32 caller, void* allocator,
                                             void* parent, u32 size, const u32* name) {
    if (!structuresFirst || !parent || parent != StructureHeap())
        return child;
    auto* stage = StageHeap();
    if (!stage)
        return child;

    const auto largest = At<u32 (*)(void*, int)>(maxHeapAllocation);
    auto& r = treeReport;
#ifdef OF_TRACE_TREE
    (void)size;
    (void)name;
    r = {0x30315457, caller, u32(allocator), u32(parent), u32(stage), u32(child), u32(child),
         FreeBytes(parent), largest(parent, 4), FreeBytes(stage), largest(stage, 4),
         managerBanks, u32(tvParent), 0, {}};
    finished.store(0);
    watched.store(u32(allocator));
#else
    r.caller = caller;
    r.allocator = u32(allocator);
    r.requested = size;
    r.name = name ? name[1] : 0;
    r.structure = u32(parent);
    r.structureFree = FreeBytes(parent);
    r.structureMax = largest(parent, 4);
    r.stage = u32(stage);
    r.stageFree = FreeBytes(stage);
    r.stageMax = largest(stage, 4);
    r.banks = managerBanks;
    r.tv = u32(tvParent);
    r.structureState = *reinterpret_cast<const volatile u8*>(OF_structureInitState);
    r.deferred = structuresFirst;
    r.magic = 0x31325357; // WS21
#endif
    return child;
}

#ifdef OF_TRACE_TREE
// ResourceMgr +8, ResourceNode +14, ResourceLoader +1c. Compare addresses
// only. Never dereference an earlier request after its actor has gone away.
extern "C" OF_COMPACT void observeTree(const u32* request, unsigned event, u32 caller) {
    const u32 offset = u32(request) - watched.load() - 0x38;
    if (offset != 0 && offset != 0x11c)
        return;
    const unsigned index = offset != 0;
    auto& node = treeReport.nodes[index];
    if (!event) {
        node.address = u32(request);
        node.caller = caller;
        node.submitted = request[0xcc / 4];
    } else if (event == 1) {
        node.processed = request[0xcc / 4];
        node.bytes = request[0xd4 / 4];
        node.alignment = request[0xe4 / 4];
        const auto* path = reinterpret_cast<const char*>(request) + 0x4c;
        for (unsigned i = 0; i < sizeof(node.path) - 1 && path[i]; ++i)
            node.path[i] = path[i];
    } else {
        node.buffer = request[0xd0 / 4];
        finished.fetch_add(1);
    }
}

OF_COMPACT void FlushTreeReport() {
    if (finished.load() != 2)
        return;
    watched.store(0);
    finished.store(0);
    fs::Archive sd;
    if (fs::Failed(fs::OpenArchive(9, sd)))
        return;
    u32 file;
    if (!fs::Failed(fs::OpenFile(sd, "/WA10-tree.bin", 6, file))) {
        fs::Write(file, 0, &treeReport, sizeof(treeReport));
        fs::CloseFile(file);
    }
    fs::CloseArchive(sd);
}

OF_COMPACT void StopTreeTrace() {
    watched.store(0);
    finished.store(0);
}
#else
OF_COMPACT void StopTreeTrace() {
    treeReport = {};
}
#endif
} // namespace furniture
#endif
