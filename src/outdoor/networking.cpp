#include "outdoor/internal.hpp"

namespace furniture {
bool Offline() {
    // Both wrappers use the same permanent singleton. Scene transitions may clear it.
    u32 slot, manager;
    return Process::Read32(sites[netType] + 20, slot) && Process::Read32(slot, manager) &&
           manager && At<unsigned (*)()>(netType)() == 0 && !At<bool (*)()>(multiPlayer)();
}

OF_COMPACT bool FriendVisit() {
    u32 slot, manager;
    if (!Process::Read32(sites[netType] + 20, slot) || !Process::Read32(slot, manager) || !manager)
        return false;
    const unsigned type = At<unsigned (*)()>(netType)();
    // CreateSession assigns player 0 before JoinMgr selects FRIEND_MATCH.
    // Never opt into random matchmaking, tours or dream sessions.
    if (type == 1)
        return true;
    if (type || !At<bool (*)()>(multiPlayer)())
        return false;
    const auto* m = reinterpret_cast<const u8*>(manager);
    return At<bool (*)()>(netHost)() || (m[0x132ac] && m[0x132ae] && m[0x13268] < 4);
}
bool RenderSession() {
    return Offline() || FriendVisit();
}
bool guestScene{};
VisitGrip visitGrip{};
OF_COMPACT bool VisitMoving() {
    return visitGrip && held && held->actor && !held->removed && !held->retiring &&
           (held->move.dx || held->move.dz || held->move.turn);
}
OF_COMPACT bool AssignedToVisit() {
    if (!FriendVisit() || !At<bool (*)()>(multiPlayer)())
        return false;
    // GetMyPlayerNo returns zero for an unassigned guest as well as the host.
    const auto* mgr = **reinterpret_cast<const u8* const* const*>(sites[netType] + 20);
    return mgr && mgr[0x132ac] && mgr[0x132ae] && mgr[0x13268] < 4;
}
OF_COMPACT bool VisitingHost() {
    return !guestScene && AssignedToVisit() && At<bool (*)()>(netHost)();
}
OF_COMPACT bool FurnitureEditAllowed(bool* company) {
    if (Offline())
        return !guestScene;
    if (!VisitingHost() || CurrentStage() != managedStage)
        return false;
    // NetGameMgr::StageMgr (+1C0), PlayerStages (+1), Transitions (+6).
    // Reject both a present guest and one already entering this stage.
    const auto* m = **reinterpret_cast<const u8* const* const*>(sites[netType] + 20);
    const auto* stages = m + 0x1c1;
    for (unsigned i = 1; i < 4; ++i)
        if (stages[i] == managedStage || stages[5 + i] == managedStage) {
            if (company)
                *company = true;
            return false;
        }
    return stages[0] == managedStage && (stages[4] & 1) && storageReady && storage::Ready() &&
           !At<bool (*)()>(saving)();
}
static VisitHeader requestsByGuest[4]{};
VisitPage received{};
u32 visitEpoch{}, visitCursor{}, visitRetry{};
// A move never carries an executable command. Invalidate only the matching
// snapshot, then fetch authoritative rows using a fresh epoch. A guest
// entering later requests the current positions without replaying moves.
static VisitHeader subscriptions[4]{};
bool pageReady{}, refreshVisit{}, groundPage{}, refreshPower{}, powerPage{};
VisitPage outgoingPower{};
static storage::Record requestedSwitch[4]{};
OF_COMPACT void PublishPower(const storage::Record& row) {
    auto& count = outgoingPower.header.count;
    if (!powerNotices)
        count = 0;
    // Zero rows with an outstanding notice requests a full state refresh.
    if (!powerNotices || count) {
        // A Stop followed by Play can arrive before the next packet flush.
        // Retain one authoritative value per tile and layer.
        for (unsigned i = 0; i < count; ++i) {
            auto& old = outgoingPower.rows[i];
            if (row.x == old.x && row.z == old.z &&
                !((row.rotation ^ old.rotation) & storage::Tabletop)) {
                old = row;
                powerNotices = 14;
                return;
            }
        }
        if (count < PageRows)
            outgoingPower.rows[count++] = row;
        else
            count = 0;
    }
    powerNotices = 14;
}
OF_COMPACT void CommitSwitch(Displayed& display) {
    if (!guestScene) {
        const bool transient = display.visitorPower;
        display.visitorPower = false;
        RecordPlacement(display);
        if (transient && VisitingHost())
            PublishPower(RowFor(display));
        return;
    }
    if (visitCursor != storage::Capacity || display.song || !display.power)
        return;
    outgoingPower.header = {VisitVersion, visitEpoch, 0, 0, u8(managedStage), 1, SwitchRequest, 0};
    outgoingPower.rows[0] = RowFor(display);
}
// If a reused save slot precedes its table on a different page, revisit
// that suffix once. No guest save slots or second placement array.
static u16 deferredPage{}; // first missing page cursor + 1, zero if none
static bool topsOnly{};
static void* guestDropHeap{};
extern "C" void OutdoorVisitMessage(u32 sender, const void* data, u32 bytes, u32 target,
                                    u32 stage) {
    ReceiveVisit(sender, data, bytes, target, stage);
}
OF_COMPACT void ReceiveVisit(u32 sender, const void* data, u32 bytes, u32 target, u32 stage) {
    // PacketQueue holds its receive lock here. Only copy bounded messages.
    if (!data || sender > 3 || target > 3 || bytes < sizeof(VisitHeader))
        return;
    VisitHeader h;
    of_std::memcpy(&h, data, sizeof(h));
    if (h.version != VisitVersion || !h.epoch || h.reserved || !OutdoorStage(h.stage) ||
        h.cursor >= storage::Capacity || h.count > PageRows ||
        bytes != sizeof(h) + sizeof(storage::Record) * h.count)
        return;
    if (sender && !target &&
        (!h.kind || (h.kind == 3 && (h.stage == Street || Campground(h.stage)))) && !h.count &&
        !h.next && h.stage == stage) {
        requestsByGuest[sender] = h;
    } else if (sender && !target && h.kind == SwitchRequest && h.count == 1 &&
               h.stage == stage && !h.cursor && !h.next && !requestsByGuest[sender].version) {
        of_std::memcpy(&requestedSwitch[sender], static_cast<const u8*>(data) + sizeof(h),
                       sizeof(storage::Record));
        requestsByGuest[sender] = h;
    } else if (!sender && target && (h.kind == PowerUpdate || (h.kind == 2 && !h.count)) &&
               guestScene && h.epoch == visitEpoch && h.stage == managedStage && !h.cursor &&
               !h.next) {
        if (h.kind == 2)
            refreshVisit = true;
        else if (!h.count || pageReady || visitCursor != storage::Capacity)
            refreshPower = true;
        else {
            of_std::memcpy(&received, data, bytes);
            received.header.next = storage::Capacity;
            groundPage = false;
            powerPage = pageReady = true;
        }
    } else if (!sender && target && h.kind == (groundPage ? 4 : 1) && guestScene &&
               h.epoch == visitEpoch && h.stage == managedStage && h.cursor == visitCursor &&
               h.next > h.cursor && h.next <= storage::Capacity && h.next - h.cursor >= h.count &&
               (h.count == PageRows || h.next == storage::Capacity) && !pageReady) {
        of_std::memcpy(&received, data, bytes);
        pageReady = true;
    }
}
OF_COMPACT bool QueueVisit(const u8* queue, u32 target, const VisitHeader* h) {
    const auto* ptr = reinterpret_cast<const u32*>(queue);
    // Never append inside a native packet or consume its last 4 KiB.
    if (queue[0x44] || !ptr[0] || ptr[1] != ptr[2] || ptr[2] - ptr[0] > 0x15800)
        return false;
    At<void (*)(u32, u32, const void*, u32)>(enqueueVisit)(
        0, target, h, sizeof(*h) + sizeof(storage::Record) * h->count);
    return true;
}
OF_COMPACT storage::Area VisitArea(u8 stage) {
    return !stage            ? storage::Area::Field
           : stage == Street ? storage::Area::MainStreet
           : stage == Island ? storage::Area::Island
                             : storage::Area::Camp;
}
OF_COMPACT void ApplyVisitPower(const storage::Record& row) {
    if (!storage::ActivePlacement(row) || storage::LooseRow(row))
        return;
    const bool layer = row.rotation & storage::Tabletop;
    auto* d = AtUnit(row.x, row.z, nullptr, layer);
    if (!d || Loose(d->placed) || d->placed.x != row.x || d->placed.z != row.z ||
        d->placed.item != Item(row.id, row.flags) || d->placed.rotation != (row.rotation & 3))
        return;
    const u8 power = storage::Power(row);
    if (!guestScene) {
        // Never accept a guest's track, transform or inventory change. Check
        // the host's live actor before allowing a switch request.
        auto* actor = DisplayAt(row.x, row.z, layer);
        if (!actor || !power || row.active != 1 || d->song || IsSpeaker(actor) || IsOrgelClass(actor) ||
            (!actor[0x7a5] && !At<bool (*)(u8*)>(gyroidKind)(actor)))
            return;
    }
    if (d->power == power && d->song == row.active - 1)
        return;
    d->power = power;
    d->song = row.active - 1;
    d->songStart = 0;
    d->restorePower = power != 0;
    d->gyroidLoadDelay = 0;
    if (!guestScene) {
        d->visitorPower = true;
        PublishPower(RowFor(*d));
    }
}
void ProcessVisits(u8* queue) {
    return ProcessVisitsImpl(queue);
}
OF_COMPACT void ProcessVisitsImpl(u8* queue) {
    OF_ORIGINAL(netProcess, void, queue);
    const bool assigned = AssignedToVisit();
    if (!assigned || At<bool (*)()>(saving)()) {
        if (!assigned) {
            placementNotices = powerNotices = 0;
            outgoingPower.header = {};
            for (auto& sub : subscriptions)
                sub = {};
        }
        for (auto& req : requestsByGuest)
            req = {};
        return;
    }
    const unsigned me = At<unsigned (*)()>(localNumber)();
    if (me) {
        if (me > 3 || !guestScene || !managedScene || CurrentStage() != managedStage ||
            refreshVisit)
            return;
        auto& change = outgoingPower.header;
        if (change.kind == SwitchRequest && (change.epoch != visitEpoch || QueueVisit(queue, 0, &change)))
            change = {};
        if (pageReady || visitCursor >= storage::Capacity)
            return;
        if (visitRetry) {
            --visitRetry;
            return;
        }
        VisitHeader req{VisitVersion,     visitEpoch, u16(visitCursor),       0,
                        u8(managedStage), 0,          u8(groundPage ? 3 : 0), 0};
        if (QueueVisit(queue, 0, &req))
            visitRetry = 45;
        return;
    }
    for (unsigned peer = 1; peer < 4; ++peer) {
        auto& sub = subscriptions[peer];
        const u32 bit = 1u << peer;
        if ((placementNotices | powerNotices) & bit) {
            auto* notice = &sub;
            if (!(placementNotices & bit)) {
                notice = &outgoingPower.header;
                notice->version = VisitVersion;
                notice->stage = sub.stage;
                notice->epoch = sub.epoch;
                notice->kind = PowerUpdate;
            }
            if (sub.epoch && sub.stage == managedStage && !QueueVisit(queue, peer, notice))
                continue;
            placementNotices &= ~bit;
            powerNotices &= ~bit;
        }
        auto& req = requestsByGuest[peer];
        if (!req.version)
            continue;
        VisitPage page{};
        auto& h = page.header;
        h = req;
        req = {};
        if (h.kind == SwitchRequest) {
            if (!guestScene && managedScene && sub.epoch == h.epoch && sub.stage == h.stage &&
                h.stage == managedStage && CurrentStage() == managedStage && VisitingHost())
                ApplyVisitPower(requestedSwitch[peer]);
            continue;
        }
        const auto* garden = At<const u64* (*)()>(gardenSave)();
        if (!garden)
            continue;
        const bool ground = h.kind == 3;
        const auto* saved = storage::VisitRows(
            ground ? (h.stage == Street ? storage::Area::StreetDrops : storage::Area::CampDrops)
                   : VisitArea(h.stage),
            *garden);
        if (!saved)
            continue;
        sub = {VisitVersion, h.epoch, 0, 0, h.stage, 0, 2, 0};
        h.kind = ground ? 4 : 1;
        h.next = h.cursor;
        while (h.next < storage::Capacity && h.count < PageRows) {
            const auto& row = (*saved)[h.next++];
            if (!row.active || (ground && row.rotation != h.stage))
                continue;
            auto& result = page.rows[h.count++];
            result = row;
            if (!ground && h.stage == managedStage && !storage::LooseRow(row)) {
                // A late visitor sees the current switch without a save write.
                auto* d = AtUnit(row.x, row.z, nullptr, row.rotation & storage::Tabletop ? 1 : 0);
                if (d && d->visitorPower && d->recordSlot == h.next - 1u)
                    result = RowFor(*d);
            }
        }
        QueueVisit(queue, peer, &h);
    }
}
OF_COMPACT void ResetVisit() {
    guestScene = pageReady = refreshVisit = groundPage = false;
    outgoingPower.header = {};
    placementNotices = powerNotices = guestDropCount = 0;
    refreshPower = powerPage = false;
    deferredPage = 0;
    topsOnly = false;
    if (guestDrops)
        At<void (*)(void*, void*)>(expFree)(guestDropHeap, guestDrops);
    guestDrops = nullptr;
    guestDropHeap = nullptr;
    // Subscriptions are session data. The host can leave and re-enter
    // town while a visitor stays there. ProcessVisits clears them on disconnect.
    visitRetry = visitCursor = 0;
    if (!++visitEpoch)
        ++visitEpoch;
    for (auto& req : requestsByGuest)
        req = {};
}
OF_COMPACT void UpdateVisitScene() {
    const bool local = Offline();
    if (!local && !AssignedToVisit())
        return;
    const bool guest = !local && !At<bool (*)()>(netHost)();
    if (guest != guestScene || refreshVisit) {
        // Keep each creation argument alive through the actor destructor.
        // A visiting player's displays never acquire local record slots.
        if (!displays.empty()) {
            for (auto& d : displays) {
                // Foreground icons have no AcFtr destructor. Remove their
                // matching native object before releasing the old cell.
                if (!d.removed && Loose(d.placed))
                    SyncLoose(d.placed, true);
                d.removed = true;
                Retire(d);
            }
            return;
        }
        ResetVisit();
        groundField = nullptr;
        for (auto& watch : watches)
            watch = {};
        guestScene = guest;
        restored = storageReady = false;
    }
    if (!guest) {
        if (ExtraGround() && !groundField)
            LoadGround(getField());
        if (!restored)
            RestorePlacements();
        return;
    }
    // Re-read power and songs without retiring seats, resetting player
    // contact or recreating props. Finish any initial ground pages first.
    if (refreshPower && !pageReady && visitCursor == storage::Capacity) {
        refreshPower = groundPage = false;
        powerPage = true;
        visitCursor = visitRetry = 0;
        if (!++visitEpoch)
            ++visitEpoch;
    }
    if (!pageReady || !getField() || !localPlayer(4, false))
        return;
    if (!visitCursor && !groundPage && !powerPage && !ArrivalReady())
        return;
    const auto& h = received.header;
    // Save slots can be reused. Resolve every base on this page before
    // testing its children, even if the child has the lower slot number.
    for (unsigned pass = topsOnly; pass < (groundPage ? 1u : 2u); ++pass)
        for (unsigned n = 0; n < h.count; ++n) {
            const auto& row = received.rows[n];
            if (groundPage) {
                // Authorize pickups only for matching native FG cells. Network
                // metadata alone never creates items or grants inventory credit.
                if (guestDrops && row.active == 1 && row.rotation == managedStage &&
                    guestDropCount < storage::Capacity)
                    guestDrops[guestDropCount++] = row;
                continue;
            }
            if (bool(row.rotation & storage::Tabletop) != pass || !storage::ActivePlacement(row))
                continue;
            if (powerPage) {
                ApplyVisitPower(row);
                continue;
            }
            if (displays.full() ||
                !At<const Item* (*)(void*, int, int, u8)>(fieldFg)(getField(), row.x, row.z, 0))
                continue;
            // Recheck only when a later page can still supply the base.
            if (pass && !topsOnly && !deferredPage && h.next < storage::Capacity &&
                !AtUnit(row.x, row.z, nullptr, 0))
                deferredPage = h.cursor + 1;
            RestoreRow(row, storage::NoSlot);
        }
    visitCursor = h.next;
    if (visitCursor == storage::Capacity) {
        topsOnly = deferredPage != 0;
        if (topsOnly) {
            // Use a fresh epoch so delayed packets cannot append duplicate
            // placements. FitsSurface rejects occupied and orphaned cells.
            visitCursor = deferredPage - 1;
            deferredPage = 0;
            if (!++visitEpoch)
                ++visitEpoch;
        }
    }
    if (powerPage && visitCursor == storage::Capacity)
        powerPage = false;
    else if (!groundPage && ExtraGround() && visitCursor == storage::Capacity) {
        guestDropHeap = SpareBanks(visitHeap, 0, sizeof(storage::Records))
                            ? visitHeap
                            : *reinterpret_cast<void**>(netHeapSlot);
        if (SpareBanks(guestDropHeap, 0, sizeof(storage::Records)))
            guestDrops = At<storage::Record* (*)(void*, u32, int)>(expAllocate)(
                guestDropHeap, sizeof(storage::Records), 8);
        if (guestDrops) {
            groundPage = true;
            groundField = getField();
            visitCursor = 0;
        }
    }
    visitRetry = 0;
    pageReady = false;
}
} // namespace furniture
