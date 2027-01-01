#include "outdoor/internal.hpp"

namespace furniture {
// Hash chains grow with the resident set. IDs are allocated by the
// native GeneralObj tag bitmap. No furniture actor or bank is leased.
ModelView* resources[16]{};
ModelView* creatingView{};
ModelView* generalOwners[previewTags]{}; // native BsGeneralObj::Param::id bitmap
unsigned ResourceIndex(Item item) {
    return (item.ID ^ (item.ID >> 4) ^ item.Flags ^ (item.Flags >> 4)) & 15;
}
ModelView*& ResourceBucket(Item item) {
    return resources[ResourceIndex(item)];
}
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
} // namespace furniture
