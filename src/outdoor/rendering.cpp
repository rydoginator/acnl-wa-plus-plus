#include "outdoor/internal.hpp"

namespace furniture {
int ManagerCalc(void* manager) {
    const int result = OF_ORIGINAL(managerCalc, int, manager);
    if (!managedScene || CurrentStage() != managedStage)
        return result;
#ifdef OF_TRACE_TREE
    FlushTreeReport();
#endif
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
SetMatrix setMatrix{};
SetScale setScale{};
MakeOutdoorMatrix makeOutdoorMatrix{};

// Both hook sites receive the primary TransformNode embedded at AcFtr + 0x1b4.
const u8* OwnedActor(void* model) {
    const auto* actor = static_cast<const u8*>(model) - 0x1b4;
    if (Owner(actor) && IsTown())
        return actor;
    return nullptr;
}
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
ActionGate originalGate{};
PocketItem pocketItem{};
PocketLock pocketLock{};

MenuReturn menuReturn{};

DebitSlot debitSlot{};
PlayerAction playerAction{};
Gate originalPushGate{};

// The pocket update revalidates this slot on every deferred return.
u32 selectedSlot{};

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
} // namespace furniture
