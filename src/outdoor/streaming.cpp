#include "outdoor/internal.hpp"

namespace furniture {
u32 managerBanks{}, actorBlocks{};
StreamStats streamStats{};
StreamCache cache{};
Travel travel{};
OF_COMPACT Displayed* Owner(const u8* actor) {
    if (!managedScene || !actor)
        return nullptr;
    const auto* argument = *reinterpret_cast<const Placement* const*>(actor + 8);
    auto& hit = cache.actors[(reinterpret_cast<u32>(actor) >> 7) & 15];
    if (hit && hit->actor == actor && &hit->argument == argument) {
        ++streamStats.hits;
        return hit;
    }
    ++streamStats.misses;
    auto* start = reinterpret_cast<void*>(u32(argument) - offsetof(Displayed, argument));
    if (auto* display = displays.fromStart(start); display && display->actor == actor)
        return hit = display;
    return nullptr;
}

Item selectedItem{};
// Proc::Exists reads the field globals literal, then the live Proc at +0x14.
const u8* ShownArea() {
    auto globals = *reinterpret_cast<const u8* const*>(sites[fieldProcLiteral]);
    auto proc = *reinterpret_cast<const u8* const*>(globals + 0x14);
    return proc ? proc + 0x354c : nullptr;
}
// Read actual displacement, including diagonals. A facing change at
// rest must not tell the streamer to vacate the opposite side.
bool UpdateTravel(const u8* player) {
    const auto& p = *reinterpret_cast<const Center*>(player + 0x14);
    const float x = p.x - travel.x, z = p.z - travel.z;
    const int dx = of_std::fabs(x) * 2 > of_std::fabs(z) ? (x > 0 ? 1 : -1) : 0;
    const int dz = of_std::fabs(z) * 2 > of_std::fabs(x) ? (z > 0 ? 1 : -1) : 0;
    const bool changed = travel.dx != dx || travel.dz != dz;
    travel = {p.x, p.z, dx, dz};
    if (!streamStats.ticks)
        travel.dx = travel.dz = 0;
    return changed;
}
SetupActor setupActor{};

// One footprint traversal for culling, facing and distance. A chair and
// the near edge of a large table compete on equal terms.
OF_COMPACT u16 ViewRank(Displayed& display, int px, int pz, int fx, int fz, const u8* area) {
    const auto& placement = display.placed;
    int x = placement.x - px, z = placement.z - pz;
    const unsigned previous = display.priority;
    display.priority = outside;
    int along = 0;
    // Follow the camera's northern edge. Tall models can still be on
    // screen after their ground pivot has left the native FG trapezoid.
    constexpr int north = 4;
    const int fringe = !managedStage ? 4 : 2;
    const auto* bounds = reinterpret_cast<const int*>(area);
    if ((x < -9 || x > 8 || z < -9 || z > 8) &&
        (placement.x + 1 < bounds[0] || placement.z + 1 < bounds[1] - north - fringe ||
         placement.x - 1 > bounds[2] || placement.z - 1 > bounds[3]))
        return outside;
    Footprint footprint{};
    At<void (*)(Footprint*, const Item*, u32)>(makeFootprint)(&footprint, &placement.item,
                                                              placement.rotation);
    const auto count = At<u32 (*)(const Footprint*)>(unitCount)(&footprint);
    unsigned rank = outside;
    for (unsigned i = 0; i < count && i < maxFootprintUnits; ++i) {
        auto delta = At<const int* (*)(const Footprint*, u32)>(unitOffset)(&footprint, i);
        int dx = x + delta[0], dz = z + delta[1];
        const int row = pz + dz, col = px + dx;
        const bool inRows = row >= bounds[1] - north - fringe && row <= bounds[3];
        if (!inRows && (unsigned(dx + 8) >= 16 || unsigned(dz + 8) >= 16))
            continue;
        unsigned score = of_std::min(4u * (dx * dx + dz * dz), 4095u);
        if (dx == fx && dz == fz)
            score = 1;
        if (score > 4) {
            // The outermost column of each native FG row is the incoming
            // preview band. Test the outward neighbour first so interior
            // tiles need only one native call. Keep reach independent.
            const auto contains = At<bool (*)(const u8*, int, int)>(areaContains);
            const int sample = of_std::min(bounds[3], of_std::max(row, bounds[1]));
            const int cx = col - (bounds[0] + bounds[2]) / 2;
            const bool edge = !contains(area, col + (cx < 0 ? -1 : 1), sample);
            // The FG trapezoid excludes the near corners. At full speed the
            // camera trails the player and a queued row needs several ticks
            // to bind. Admit the incoming row as preview demand before the
            // pivot enters the field. Keep the native northern extent.
            // Retain a loaded side column through the return turn. As for
            // native actors, release one tile farther out than acquisition.
            const int side = display.visual || display.actor ? 7 : 6;
            const bool incoming =
                unsigned(dx + side) <= unsigned(2 * side) && unsigned(dz + 6) <= 11;
            if (edge && !incoming && !contains(area, col, sample))
                continue;
            if (!inRows)
                score += incoming ? modelOnly : 4096;
            else if (edge || (row < bounds[1] - north && dz < -8))
                score += modelOnly;
            else {
                // Camera center breaks distance ties without projecting a matrix.
                const int cz = row - (bounds[1] + bounds[3]) / 2;
                score += of_std::min(3u, unsigned(cx * cx + cz * cz) / 16);
            }
        }
        if (score < rank) {
            rank = score;
            along = dx * travel.dx + dz * travel.dz;
        }
    }
    if (rank == outside)
        return outside;
    // Two bits for proximity, two for travel direction, twelve for
    // distance. Preserve the original ordering within each band.
    unsigned order = rank;
    if (rank > 4) {
        const unsigned band = rank <= nearScore ? 0 : rank < 4096 ? 1 : rank >= modelOnly ? 2 : 3;
        order = (band << 14) | ((1 + (along < 0) - (along > 0)) << 12) | (rank & 4095);
        // At rest the camera tie-break can otherwise give a stopped
        // switch the last bank over an equally close playing device.
        // Change only scheduling order, never physical rank or reach.
        if (!band && !travel.dx && !travel.dz && display.power)
            order = (order & ~3u) + (display.power == 1 ? 3 : 0);
    }
    // Contact or a closer step can retry allocation.
    const bool contact = rank <= 4 && display.rank > 4;
    if (previous == outside)
        display.retryWide = false;
    if (previous == outside || (rank & 4095) <= nearScore)
        display.pressureLod = false;
    if (contact || (along > 0 && (order >> 2) < (previous >> 2)))
        display.previewRetry = 0;
    display.priority = order;
    return rank;
}
OF_COMPACT void StreamDisplays() {
    if (!RenderSession() || At<Gate>(saving)()) {
        pendingTap = nullptr;
        return;
    }
    const bool writable = Offline() && !guestScene;
    const bool host = VisitingHost();
    if (!writable && !host) {
        if (!guestScene)
            held = pendingTap = nullptr;
        if (pendingMenu) {
            pendingMenu = 0;
            status.store(Status::Refused);
        }
    }
    if (pickupPlayer && (pickupPlayer != localPlayer(4, true) || pickupPlayer[0x1a9] != 0x43)) {
        FinishLoosePickup();
        picking = nullptr;
        pickupPlayer = nullptr;
    }
    int px, pz;
    if (!At<bool (*)(int*, int*, u8, bool)>(playerTile)(&px, &pz, 4, true)) {
        pendingTap = nullptr;
        return;
    }
    const bool aHeld = At<bool (*)(u32)>(holdButton)(1);
    const bool pressed = At<bool (*)(u32)>(trigButton)(1);
    if ((pressed || aHeld) && pendingTap && !pendingTap->wakeTap)
        pendingTap = nullptr;
    if (held && held->releaseArmed && (pressed || aHeld) && held->actor &&
        (!writable || IsSpeaker(held->actor) || IsOrgel(held->actor))) {
        if (pressed)
            tapFrames = 0;
        if (++tapFrames > 6)
            held->releaseArmed = false;
    }
    const auto* talking = At<u8* (*)()>(talkActor)();
    if (held && !aHeld && !pressed && !VisitMoving()) {
        const auto* player = localPlayer(4, true);
        if (!player || player[0x1a9] < 0x62 || player[0x1a9] > 0x69) {
            auto& d = *held;
            held = nullptr;
            const bool tap = d.releaseArmed && !d.switchConsumed;
            d.releaseArmed = false;
            // The reach can finish several frames after the A-up edge.
            // Recheck the actor, facing and locks before initiating dialogue.
            if (tap && d.actor && !talking && !picking && ActiveDisplay(d.actor)) {
                d.wakeTap = false;
                pendingTap = &d;
                tapFrames = 0;
            }
        }
    }
    if (writable || host || guestScene)
        FinishInteraction(px, pz);
    // A confirmed display gets a slot through the same deferred pocket
    // return in every area. Browsing normally retains all resident actors.
    // The pattern menu has no deferred pocket return. Request a bank
    // only while its Display choice is offered.
    if (designSlot && PocketsClosed())
        designSlot = false;
    const bool request =
        (designSlot && writable) ||
        (pendingMenu && originalGate(4) && (writable || (host && FurnitureEditAllowed())));
    const auto* player = localPlayer(4, true);
    if (!player)
        return;
    int face = ((*reinterpret_cast<const u16*>(player + 0x2e) + 0x2000) >> 14) & 3;
    const int fx = (face == 1) - (face == 3), fz = (face == 0) - (face == 2);
    Displayed *waiting = nullptr, *far = nullptr, *preload = nullptr;
    PreviewQueue preview{};
    const auto* area = ShownArea();
    // Refresh immediately on movement or facing changes. Camera-only
    // changes and idle placements use one priority pass per six updates.
    auto& stats = streamStats;
    const bool turned = UpdateTravel(player);
    ++stats.ticks;
    const u32 key = (unsigned(px) << 16) | (unsigned(pz) << 8) | face;
    const bool refresh = turned || cache.lastView != key || stats.ticks % 6 == 0;
    cache.lastView = key;
    stats.live = stats.warm = stats.pending = 0;
    if (stats.ticks % 60 == 1) {
        auto largest = At<u32 (*)(void*, int)>(maxHeapAllocation);
        stats.stageFree = StageHeap() ? largest(StageHeap(), 128) : 0;
        stats.structureFree = StructureHeap() ? largest(StructureHeap(), 128) : 0;
    }
    bool retiring = false;
    unsigned loading = 0;
    for (auto it = displays.begin(); it != displays.end();) {
        auto& d = *it;
        if (d.removed && !d.actor) {
            Detach(d);
            cache = {};
            Unindex(d);
            it = displays.erase(it);
            continue;
        }
        ++it;
        retiring |= d.retiring;
        // AcFtr::CanCalc skips layer 1. Normally the table calls Calc
        // through +24, but it cannot do that after the parent slot is
        // cleared. Finish only the credited child's native pickup here.
        if (d.removed && d.retiring) {
            auto* a = d.actor; // Actorless removals were erased above.
            if (a[14] == 1 && !a[15] && a[0x5f8] == 6 && a[0x7b4] == 1 &&
                *reinterpret_cast<const s16*>(a + 0x60c) == -1 && (a[0x764] & 0x41) == 1) {
                const auto* vt = *reinterpret_cast<const u32* const*>(a);
                reinterpret_cast<int (*)(u8*)>(vt[0x24 / 4])(a);
            }
        }
        if (d.removed || d.retiring)
            continue;
        // The menu needs the speaker through its final native callbacks.
        // Once control returns, let the actor stream out or move again.
        if (d.stereoMenuTarget && !talking && InteractionFree(player) && freeRoamInputCheck())
            d.stereoMenuTarget = false;
        // Freeze residency during an accepted move. Rendering follows
        // the live base until all layer-one records are committed.
        if (d.placed.layer) {
            auto* secondDisplay = AtUnit(d.placed.x, d.placed.z, nullptr, 0);
            // Children can finish loading before the streamed base. Replay
            // the two native initialization calls only for a detached,
            // settled top when its real base has returned.
            if (refresh && secondDisplay && d.actor && d.actor[14] == 1 && !d.actor[15] &&
                d.actor[0x5f8] == 2 && *reinterpret_cast<s16*>(d.actor + 0x60c) == -1 &&
                secondDisplay->actor && !secondDisplay->retiring && Live(*secondDisplay) &&
                secondDisplay->actor[0x5f8] == 2 && At<bool (*)(u8*)>(bindTop)(d.actor))
                At<void (*)(u8*)>(registerTop)(d.actor);
            if (secondDisplay &&
                (secondDisplay->move.dx || secondDisplay->move.dz || secondDisplay->move.turn)) {
                if (!secondDisplay->move.turn && Loose(d.placed))
                    if (auto* obj = LooseObject(d.placed))
                        PositionLoose(obj, d);
                PinView(d);
                continue;
            }
        }
        if (Loose(d.placed)) {
            if (d.coldFrames) {
                if (!area || LooseInFlight(area, d.placed))
                    continue;
                d.coldFrames = 0;
                SyncLoose(d.placed, false);
            } else if (refresh && area)
                SyncLoose(d.placed, false);
            continue;
        }
        if (!pressed && !aHeld && held != &d && pendingTap != &d)
            d.switchConsumed = false;
        if (held != &d)
            d.releaseArmed = false;
        if (held == &d && visitGrip && (d.move.dx || d.move.dz) && Live(d) && host)
            FollowVisitSlide(d);
        bool settled = d.actor && d.actor[0xe] == 1 && !d.actor[0xf] && d.actor[0x5f8] == 2;
        if (settled) {
            d.anchored = true;
            // Process transforms are not placement records. Only commit
            // the specific native destination after returning to idle.
            const auto move = d.move;
            if (move.turn || move.dx || move.dz) {
                d.move = {};
                const auto& pos = *reinterpret_cast<const Center*>(d.actor + 0x14);
                const bool reached = move.turn ? *reinterpret_cast<const u16*>(d.actor + 0x2e) ==
                                                     u16(move.rotation << 14)
                                               : ReachedSlide(pos, move);
                if (reached && (writable || host)) {
                    const Placement old = d.placed;
                    Unindex(d);
                    d.placed.x += move.dx;
                    d.placed.z += move.dz;
                    if (move.turn)
                        d.placed.rotation = move.rotation;
                    Index(d);
                    d.ranked = false;
                    cache = {};
                    RecordPlacement(d);
                    const int turn =
                        move.turn ? (((move.rotation - old.rotation) & 3) == 1 ? 1 : -1) : 0;
                    CommitTops(old, move.dx, move.dz, turn);
                }
            }
            UpdatePower(d);
            if (!d.soundQueued)
                PrepareActorSound(d);
        }
        if (!area)
            continue;
        if (refresh || !d.ranked) {
            d.rank = ViewRank(d, px, pz, fx, fz, area);
            d.ranked = true;
        }
        if (d.previewRetry)
            --d.previewRetry;
        d.handoff = 0;
        // The first manager updates overlap the area fade-in. Prefetch
        // one distinct additional key when visible requests have drained.
        if (stats.ticks <= retention && !preload && !d.previewRetry && !d.previewRejected &&
            !LookupView(d) && PreviewName(d.placed.item))
            preload = &d;
        if (!d.actor || Distant(d))
            preview.Consider(d);
        if (!d.actor) {
            if (d.rank == outside) {
                d.firstAppearance = false;
                continue;
            }
            if (d.coldFrames)
                --d.coldFrames;
            else if ((d.firstAppearance || (d.rank < 4096 && (d.rank & 4095) <= nearScore) ||
                      d.previewRejected ||
                      (!ReadyView(d) && (d.previewRetry || !PreviewName(d.placed.item)))) &&
                     (!waiting || (d.firstAppearance != waiting->firstAppearance
                                       ? d.firstAppearance
                                       : d.priority < waiting->priority)))
                waiting = &d;
            continue;
        }
        if (!settled) {
            if (!d.anchored)
                ++loading;
            continue;
        }
        ++stats.live;
        const bool standby = (d.rank >= 4096 || (d.rank & 4095) > warmScore) && ReadyView(d);
        if (d.rank != outside && !standby) {
            if (d.coldFrames)
                ++stats.reused;
            d.coldFrames = 0;
        } else {
            ++stats.warm;
            if (d.coldFrames < retention)
                ++d.coldFrames;
        }
        if (&d == held || &d == picking || &d == pendingTap || &d == placing ||
            d.actor == talking || d.stereoMenuTarget || d.releaseArmed || !d.rank ||
            CurrentCell(d, px, pz)) {
            PinView(d);
            continue;
        }
        // A closer resident cannot replace the current retirement choice.
        // Skip its resource and native filename checks, keeping ties for
        // linked tabletop actors below.
        if (far && d.priority < far->priority)
            continue;
        if (d.rank != outside &&
            (d.previewRejected ||
             (!ReadyView(d) && (d.previewRetry || !PreviewName(d.placed.item)))))
            continue;
        // Both processes have passed the interaction and movement guards.
        // On a priority tie, prefer the attached child even in view.
        // Its bank returns next update. The parent's teardown can take
        // 61 updates. Both still require the normal safe model handoff.
        if (far && d.priority == far->priority && d.placed.layer != far->placed.layer) {
            auto* top = d.placed.layer ? &d : far;
            auto* base = d.placed.layer ? far : &d;
            if (*reinterpret_cast<s16*>(top->actor + 0x60c) >= 0 &&
                Covers(base->placed, top->placed.x, top->placed.z)) {
                far = top;
                continue;
            }
        }
        if (!far || d.priority > far->priority ||
            (d.priority == far->priority && d.coldFrames > far->coldFrames))
            far = &d;
    }
    if (displays.empty())
        status.store(Status::Ready);
    if (!area)
        return;
    // Keep the current actor on ties. Promote the facing tile immediately,
    // but require a larger distance difference beyond interaction range.
    if (pendingTap && !pendingTap->actor && !pendingTap->coldFrames)
        waiting = pendingTap;
    const auto free = (request || waiting) ? FreeBanks() : 0;
    const auto order = At<bool (*)(u32, bool)>(checkOrder);
    // The actor factory has a synchronous prefix and issues its own
    // native file requests. Permit one actor, one cached attachment
    // and one new preview request, with two pending loads per path.
    stats.pending = loading;
    // Reserve the last town lease for a close approach, an interaction,
    // display, or a piece without a usable preview. Never retire a live
    // actor just to keep the reserve empty. The stock three-bank path
    // needs all three for a table, its child and a nearby interaction.
    constexpr unsigned approachScore = 4 * 2 * 2 + 3;
    const bool standby = free == 1 && !managedStage && managerBanks > modelBudget && waiting &&
                         !waiting->firstAppearance && waiting != pendingTap &&
                         waiting->rank > approachScore && waiting->priority > approachScore &&
                         ReadyView(*waiting);
    if (free > unsigned(request) && waiting && !standby && loading < 2 && !retiring) {
        if (!Spawn(*waiting))
            waiting->coldFrames = retryTicks;
        else
            ++stats.pending;
    } else if (far && managerBanks && !retiring && loading < 2) {
        // Prioritize tiles ahead of travel so the next actor can load
        // while the current actor stays within the two-tile band.
        // A stopped device outside reach can yield to an equally near
        // or closer powered one. Never swap them back just for facing.
        const bool promote =
            waiting &&
            (waiting == pendingTap || waiting->firstAppearance ||
             (far->power == 1 && waiting->power == 2 && far->rank > 4 && far->rank <= nearScore &&
              !travel.dx && !travel.dz && waiting->priority < far->priority) ||
             ((waiting->rank <= 4 || far->rank > nearScore ||
               (waiting->priority <= approachScore && far->rank > approachScore) ||
               !ReadyView(*waiting)) &&
              waiting->priority + (waiting->rank <= 4 ? 0 : 4) < far->priority));
        const bool needSlot = !free && (request || promote);
        if ((needSlot || far->coldFrames >= retention) &&
            (!order(14, false) || (request && !free && order(7, false)))) {
            // Do not time out a visible actor handoff. If the resource
            // fails or special materials need AcFtr, retain the live piece.
            far->handoff = 1;
            if (far->rank == outside)
                Retire(*far);
            else if (ReadyView(*far)) {
                // Wait for the attached GeneralObj's draw callback. A bound
                // archive alone does not imply a scheduled replacement.
                auto* i = far->visual;
                if (i->resource->proc[486] && (i->drawn || i->actorSubmitted)) {
                    if (Snapshot(*i, far->actor + 0x1b4))
                        Retire(*far);
                    else
                        far->previewRejected = true;
                }
            } else {
                // The replacement is a dependency of the requested actor.
                // Give it the next load instead of letting prefetch beat it.
                if (needSlot && (request || waiting == pendingTap || waiting->firstAppearance))
                    preview = {nullptr, nullptr, far};
                preview.Consider(*far);
            }
        }
    }
    StreamViews(preview, preload);
}
} // namespace furniture
