// Upper units belong to the logical placement, never to a model bank.
OF_COMPACT unsigned SurfaceKind(const Item& item) {
    auto* entry = At<const u8* (*)(const Item*)>(itemParam)(&item);
    return entry ? At<u8 (*)(const u8*)>(surfaceKind)(entry) : 0;
}
// Wait for the table to finish moving before putting anything else on it.
OF_COMPACT Displayed* Support(int x, int z) {
    auto* display = AtUnit(x, z, nullptr, 0);
    if (!display || display->move.turn || display->move.dx || display->move.dz ||
        SurfaceKind(display->placed.item) != 1)
        return nullptr;
    return display;
}
float SurfaceHeight(int x, int z) {
    if ((managedScene || managedStage == titleTown) && CurrentStage() == managedStage) {
        if (auto* display = AtUnit(x, z, nullptr, 0);
            display && SurfaceKind(display->placed.item) == 1) {
            auto* room = At<const s8* (*)(const Item*)>(collisionParam)(&display->placed.item);
            Center center;
            At<void (*)(Center*, int, int)>(groundCenter)(&center, x, z);
            if (room)
                // The table height is relative to the ground under it.
                return center.y + room[3];
        }
    }
    return OF_ORIGINAL(actorSurface, float, x, z);
}

// CheckPlace compares AcFtr group numbers. A stable saved placement has
// the same identity even while its native actor is being recycled.
OF_COMPACT bool FitsSurface(const Placement& placement) {
    auto* base = Support(placement.x, placement.z);
    if (!base)
        return false;
    if (Loose(placement))
        return !AtUnit(placement.x, placement.z, nullptr, 1);
    if (SurfaceKind(placement.item) - 2 > 1)
        return false;
    Footprint footprint{};
    At<void (*)(Footprint*, const Item*, u32)>(makeFootprint)(&footprint, &placement.item,
                                                              placement.rotation);
    auto n = At<u32 (*)(const Footprint*)>(unitCount)(&footprint);
    if (!n || n > maxFootprintUnits)
        return false;
    for (unsigned i = 0; i < n; ++i) {
        auto off = At<const int* (*)(const Footprint*, u32)>(unitOffset)(&footprint, i);
        int x = placement.x + off[0], z = placement.z + off[1];
        if (AtUnit(x, z, nullptr, 0) != base || AtUnit(x, z, nullptr, 1))
            return false;
    }
    return true;
}
OF_COMPACT bool LoadedTable(const Displayed& base) {
    if (base.placed.layer || SurfaceKind(base.placed.item) != 1)
        return false;
    for (auto& display : displays)
        if (!display.removed && display.placed.layer &&
            Covers(base.placed, display.placed.x, display.placed.z))
            return true;
    return false;
}

// Let FindPlace drive shape offsets, facing and rotation. Only its two
// indoor prerequisites and CheckPlace call are scoped to this search.
bool SurfaceManager(void* mgr) {
    return surfaceRequest || OF_ORIGINAL(surfaceManager, bool, mgr);
}
bool SurfaceStage() {
    return surfaceRequest || OF_ORIGINAL(surfaceStage, bool);
}
OF_COMPACT bool ReachAcross(int x, int z, int px, int pz) {
    auto* table = Support(x, z);
    return table && AtUnit((x + px) / 2, (z + pz) / 2, nullptr, 0) == table;
}
int SurfaceCheck(Placement* out, int x, int z, u8 yaw, const Item* item, u8 layer, int px, int pz,
                 u32 dir, u32 step) {
    using Check = int (*)(Placement*, int, int, u8, const Item*, u8, int, int, u32, u32);
    auto check = At<Check>(checkPlace);
    if (!surfaceRequest || out != surfaceRequest)
        return check(out, x, z, yaw, item, layer, px, pz, dir, step);
    // Field has no upper array outdoors. Ask CheckPlace to validate and
    // construct the native argument, then check the independent upper grid.
    if (layer != 1 || unsigned(x) > 255 || unsigned(z) > 255 || !Support(x, z) ||
        (step == 4 && !ReachAcross(x, z, px, pz)) ||
        check(out, x, z, yaw, item, 0, px, pz, dir, step))
        return 4;
    out->layer = 1;
    return FitsSurface(*out) && AcresHaveRoom(*out) ? 0 : 4;
}

// SearchFtr supplies the exact five indoor targets for the player's
// 16-sector angle. Its result buffer doubles as the scoped query token.
struct SurfaceQuery {
    u32 native[8];
    Displayed* hit;
    u8 hand;
};
SurfaceQuery* query{};
int SearchSurface(void* out, int x, int z, u8 layer, const Center* pos, u16 yaw, u32 step,
                  u8 mode) {
    if (!query || query != out)
        return OF_ORIGINAL(searchSurface, int, out, x, z, layer, pos, yaw, step, mode);
    if (layer != 1 || !Support(x, z))
        return -1;
    auto* top = AtUnit(x, z, nullptr, 1);
    if (!top)
        return -1;
    Center center;
    At<void (*)(Center*, int, int)>(groundCenter)(&center, x, z);
    float dx = center.x - pos->x, dz = center.z - pos->z;
    float reach = *At<const float*>(upperRange) + (step == 4 ? 32.f : 0.f);
    if (dx * dx + dz * dz > reach * reach)
        return -1;
    if (step == 4) {
        int px, pz;
        At<void (*)(int*, int*, const Center*)>(worldToUnit)(&px, &pz, pos);
        if (!ReachAcross(x, z, px, pz))
            return -1;
    }
    query->hand = step == 4 ? 2 : 1;
    query->hit = top;
    return -2;
}
OF_COMPACT __attribute__((noinline)) bool FindSurface(SurfaceQuery& q, const u8* player) {
    query = &q;
    At<int (*)(void*, const u8*, u16, u8)>(searchFurniture)(
        &q, player + 0x14, *reinterpret_cast<const u16*>(player + 0x2e), 0);
    query = nullptr;
    return q.hand != 0;
}

// Only the two indoor probes inside FindPlaceableUnitAroundPlayer are
// enabled. Its normal ground check still competes in native order.
bool probingDrop{};
bool DropSurfaceStage(u32 kind, u32 stage) {
    return probingDrop || OF_ORIGINAL(dropSurfaceStage, bool, kind, stage);
}
bool DropSurfaceUnit(int x, int z) {
    if (!probingDrop)
        return OF_ORIGINAL(dropSurfaceUnit, bool, x, z);
    return Support(x, z) && !AtUnit(x, z, nullptr, 1);
}
