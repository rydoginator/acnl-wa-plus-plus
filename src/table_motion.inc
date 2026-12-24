// Source setting for loose tabletop icons only. Furniture uses its own yaw.
constexpr bool rotateLooseIcons = false;
inline u16 LooseYaw(const Placement& placement, s16 turnDelta = 0) {
    return rotateLooseIcons ? u16((placement.rotation << 14) + turnDelta) : 0;
}

// GetMatrix already composes attached children through +60C. For a
// detached child or a field model, apply only the table's live delta.
s16 FollowTable(Center& pos, const Displayed& top, bool live = false) {
    if (!top.placed.layer)
        return 0;
    auto* base = AtUnit(top.placed.x, top.placed.z, nullptr, 0);
    if (!base || !base->actor || base->retiring)
        return 0;
    const auto& m = base->move;
    if (!m.dx && !m.dz && !m.turn)
        return 0;
    const s16 yaw =
        m.turn
            ? s16(*reinterpret_cast<const u16*>(base->actor + 0x2e) - (base->placed.rotation << 14))
            : 0;
    if (live) {
        // If the game's moving the item with the table already, adding the offset again makes it jump.
        const int slot = *reinterpret_cast<const s16*>(top.actor + 0x60c);
        if (slot >= 0 && OwnsTownSlot(slot, &base->argument))
            return Campground(managedStage) ? yaw : 0;
    }
    const auto& here = *reinterpret_cast<const Center*>(base->actor + 0x14);
    float dx, dz;
    if (m.turn) {
        Center relative{pos.x - here.x, 0, pos.z - here.z};
        At<void (*)(Center*, u16)>(rotateOffset)(&relative, yaw);
        dx = here.x + relative.x - pos.x;
        dz = here.z + relative.z - pos.z;
    } else {
        dx = here.x - (m.x - 32.f * m.dx);
        dz = here.z - (m.z - 32.f * m.dz);
    }
    pos.x += dx;
    pos.z += dz;
    if (live) {
        *reinterpret_cast<float*>(top.actor + 0x554) += dx;
        *reinterpret_cast<float*>(top.actor + 0x574) += dz;
    }
    return yaw;
}

// The native 2x2 footprint keeps its north-west anchor for all four
// yaws. Other shapes turn about the anchor itself (unitOffset table).
OF_COMPACT int CornerPivot(const Placement& placement) {
    if (Loose(placement))
        return 0;
    Footprint footprint{};
    At<void (*)(Footprint*, const Item*, u32)>(makeFootprint)(&footprint, &placement.item,
                                                              placement.rotation);
    return footprint.shape == 2;
}
OF_COMPACT void CarryPose(Placement& placement, const Placement& base, int dx, int dz, int turn) {
    if (turn) {
        const int offset = CornerPivot(base) - CornerPivot(placement);
        const int x = placement.x - base.x, z = placement.z - base.z;
        placement.x = base.x + turn * z + (turn < 0 ? offset : 0);
        placement.z = base.z - turn * x + (turn > 0 ? offset : 0);
        if (rotateLooseIcons || !Loose(placement))
            placement.rotation = (placement.rotation + turn) & 3;
    } else {
        placement.x += dx;
        placement.z += dz;
    }
    // Preserve legacy bits for pickup comparisons until the first move.
    if (!rotateLooseIcons && Loose(placement))
        placement.rotation = 0;
}

OF_COMPACT bool CarriedBy(const Displayed& top, const Displayed& base) {
    const auto& placement = top.placed;
    return placement.layer && !top.removed && AtUnit(placement.x, placement.z, nullptr, 0) == &base;
}

// Check the final acre totals together, including multi-tile objects.
// The preflight and the eventual commit use exactly the same pose.
OF_COMPACT bool CanCarry(const Displayed& base, int dx, int dz, int turn = 0) {
    if (!LoadedTable(base))
        return true;
    Placement next = base.placed;
    next.x += dx;
    next.z += dz;
    next.rotation = (next.rotation + turn) & 3;
    const auto areas = CoveredAcres(next);
    for (unsigned i = 0; i < areas.size; ++i) {
        unsigned count = 0;
        for (const auto& display : displays) {
            if (display.removed)
                continue;
            auto placement = display.placed;
            if (&display == &base || CarriedBy(display, base)) {
                if (display.retiring || &display == picking || display.stereoMenuTarget ||
                    (Loose(placement) && display.coldFrames) ||
                    (&display != &base && display.actor &&
                     (!Live(display) || display.actor[0x5f8] != 2)) ||
                    display.recordSlot >= storage::Capacity || !storage::Ready())
                    return false;
                if (&display == &base)
                    placement = next;
                else {
                    // Count the stuff on top in the acre it'll land in.
                    CarryPose(placement, base.placed, dx, dz, turn);
                    if (!Covers(next, placement.x, placement.z))
                        return false;
                }
            }
            if (CoveredAcres(placement).contains(areas.ids[i]) && ++count > acreLimit)
                return false;
        }
    }
    return areas.size != 0;
}
