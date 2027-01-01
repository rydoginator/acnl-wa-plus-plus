#include "outdoor/internal.hpp"

namespace furniture {
of_std::atomic<Status> status{Status::Idle};
bool restored{}, storageReady{};
u32 pendingMenu{};
u8 bankWait{};
bool designSlot{};
unsigned managedStage = 165;
bool managedScene = false; // game thread
bool structuresFirst{};
of_support::StableList<Displayed, storage::Capacity + 48> displays;

// ProcessManager keeps visiting sibling processes on RESULT_RETRY. Wait
// before StartInitialize claims banks or submits FtrCommon and TV requests.
// Once started, leave the native asynchronous state machine in control.
extern "C" u32 initializeTownFurniture(u8* manager) {
    if (structuresFirst && !(manager[0x13] & 1) &&
        *reinterpret_cast<const volatile u8*>(OF_structureInitState) != 0xff) {
        // UpdateInitialize normally sets this before EndFinalize tests it.
        // A cancelled stage can finalize us without ever reaching Update.
        manager[0x861] = 0;
        return 3; // oml::framework::RESULT_RETRY
    }
    return reinterpret_cast<u32 (*)(u8*)>(OF_furnitureInitialize)(manager);
}

bool BuildStage(const StageInfo* info, const void* functions, bool* ran) {
    return BuildStageImpl(info, functions, ran);
}
OF_COMPACT bool BuildStageImpl(const StageInfo* info, const void* functions, bool* ran) {
    modulePlan = ModulePlan::Native;
    Scene scene{};
    const auto infoFor = At<GetInfo>(getInfo);
    const bool town =
        info && ReadScene(scene) && OutdoorStage(scene.stage) && info == infoFor(scene.stage);
    // Save and Continue can rebuild stage commands while the manager still
    // owns live pointers into displays. Retain those nodes in that case.
    if (town && managedScene && managedStage == scene.stage && scene.manager) {
        if (status.load() == Status::Idle || status.load() == Status::Loading)
            status.store(Status::Ready);
        return runCommands(info, functions, ran);
    }
    if (storage::Ready())
        storage::FlushTemp();
    ForgetOutdoorScene();
    ofBoot[16] = town | (scene.linked << 1) | (scene.manager << 2);
    ofBoot[17] = scene.stage;
    // Stage 94 has only a field list, led by the title camera process.
    // Leave its commands and all gameplay gates untouched.
    if (scene.stage == titleTown && info && info == infoFor(titleTown) && info->count == 1 &&
        info->commands && !info->commands->kind && info->commands->count == 15 &&
        info->commands->data) {
        const auto* field = static_cast<const Entry*>(info->commands->data);
        if (field[0].process == 530 && field[1].process == 87 && field[9].process == 623)
            managedStage = titleTown;
    }
    if (!town)
        return runCommands(info, functions, ran);
    // A refused transition must leave the town's native command list intact.
    status.store(Status::Unavailable);
    // Both AutoCamp layouts already own BsFtrMgr. Preserve all three
    // commands, including their shop/NPC setup and native furniture.
    if (Campground(scene.stage)) {
        if (scene.manager || !scene.linked || !RenderSession() || info->count != 3 ||
            !info->commands || info->commands[1].kind || info->commands[1].count != 9 ||
            info->commands[2].kind != 3)
            return runCommands(info, functions, ran);
        const auto* entries = static_cast<const Entry*>(info->commands[1].data);
        if (!entries || entries[2].process != 238 || entries[2].arg)
            return runCommands(info, functions, ran);
        if (!AllocateScenePools(FriendVisit(), scene.stage))
            return runCommands(info, functions, ran);
        storage::Select(storage::Area::Camp);
        managedStage = scene.stage;
        managedScene = true;
        status.store(Status::Loading);
        return runCommands(info, functions, ran);
    }
    const unsigned list = scene.stage == Island ? 0 : 1;
    const unsigned count = scene.stage == Island ? 11 : scene.stage == Street ? 7 : 15;
    const unsigned insert = scene.stage == Street ? 2 : 1;
    if (scene.manager || !scene.linked || !RenderSession() || info->count != 2 || !info->commands ||
        info->commands[list].kind != 0 || info->commands[list].count != count ||
        info->commands[1 - list].kind != 2)
        return runCommands(info, functions, ran);
    const StageInfo* camp = infoFor(159);
    if (!camp || camp->count != 3 || camp->commands[1].kind != 0 || camp->commands[1].count != 9)
        return runCommands(info, functions, ran);
    const auto* field = static_cast<const Entry*>(info->commands[list].data);
    const auto* campsite = static_cast<const Entry*>(camp->commands[1].data);
    if (!field || !campsite || field[insert - 1].process != 87 || field[insert].process != 108 ||
        campsite[1].process != 87 || campsite[2].process != 238 || campsite[2].arg ||
        campsite[3].process != 108)
        return runCommands(info, functions, ran);
    Entry entries[16];
    for (unsigned i = 0; i < count; ++i) {
        if (field[i].process == 238)
            return runCommands(info, functions, ran);
        entries[i + (i >= insert)] = field[i];
    }
    entries[insert] = campsite[2];
    Command commands[] = {info->commands[0], info->commands[1]};
    commands[list] = {0, static_cast<u16>(count + 1), entries};
    const bool visiting = FriendVisit();
    if (!AllocateScenePools(visiting, scene.stage))
        return runCommands(info, functions, ran);
    // The verified village list contains BsStrcMgr (108) even without
    // BsFtrMgr. It publishes 0xff after every native structure is ready.
    structuresFirst = !scene.stage && !newConsole && !visiting;
    storage::Select(scene.stage == Island   ? storage::Area::Island
                    : scene.stage == Street ? storage::Area::MainStreet
                                            : storage::Area::Field);
    // ModuleFtr can be supplied by the original loader with a workspace.
    // Bind after linking even if this load skipped our workspace allocation.
    if (chest.handle && !gyroidModule.handle)
        BindGyroid(chest.handle, 0x180, 0x2be80);
    managerBanks = 0;
    managedStage = scene.stage;
    StageInfo extended = *info;
    extended.commands = commands;
    status.store(Status::Loading);
    managedScene = true;
    return runCommands(&extended, functions, ran);
}

void* FieldForRoomReconstruction() {
    // This call belongs exclusively to EndInitialize's saved-room item scan.
    // Outdoor dropped leaves belong to the town foreground manager.
    if (managedScene && IsTown() && !Campground(managedStage))
        return nullptr;
    return getField();
}
OF_COMPACT void ForgetOutdoorScene() {
#ifdef OF_TREE_HEAP
    StopTreeTrace();
#endif
    ResetVisit();
    groundField = nullptr;
    for (auto& watch : watches)
        watch = {};
    visitGrip = Released;
    pendingLoose.layer = 0;
    flowerGrip = 0;
    flowerTurn = {};
    flowerRefreshPending = false;
    placing = held = picking = pendingTap = nullptr;
    pickupPlayer = nullptr;
    // Called after the native process tree has shut down.
    // Native child finalizers have already unbound all scene nodes.
    for (auto& head : resources)
        head = nullptr;
    for (auto& hint : previewSizes)
        hint = {};
    for (auto& slot : generalOwners)
        slot = nullptr;
    for (auto& bucket : tiles)
        bucket = nullptr;
    designSlot = false;
    cache = {};
    streamStats = {};
    travel = {};
    displays.clear();
    ReleaseScenePools();
    restored = storageReady = false;
    managedScene = false;
    structuresFirst = false;
    managedStage = 165;
    pendingMenu = 0;
    commandStereo = nullptr;
    ResetOutdoorStereo();
    gyroidTarget = {};
    pendingStep = {};
    pickupCredited = false;
    managerBanks = bankNumber = townBanksRemaining = firstRootBank = actorBlocks = 0;
    recoveryRecord = storage::NoSlot;
}

// Bs field process 623 computes the camera's ground rectangle at +354C
// before it scans the field. Stage 94 has neither a player nor BsFtrMgr.
// Keep the field hook in ARM and its preview scheduling in Thumb,
// like the GeneralObj draw and teardown helpers.
OF_COMPACT __attribute__((noinline)) u32 UpdateFieldAreaImpl(u8* field) {
    const u32 result = OF_ORIGINAL(fieldAreaCall, u32, field);
    if (managedStage != titleTown || managedScene || CurrentStage() != titleTown || !field ||
        field + 0x354c != ShownArea() || field[14] != 1 || field[15])
        return result;
    const auto* rect = reinterpret_cast<const int*>(field + 0x354c);
    if (rect[0] >= rect[2] || rect[1] >= rect[3] || rect[0] < 0 || rect[1] < 0 || rect[2] > 255 ||
        rect[3] > 255)
        return result;
    const int x = (rect[0] + rect[2] + 1) / 2, z = (rect[1] + rect[3] + 1) / 2;
    const u32 view = (x << 16) | z;
    ++streamStats.ticks;
    const bool refresh = ofBoot[11] != view || streamStats.ticks % 6 == 0;
    ofBoot[11] = view;
    if (!restored) {
        if (!displays.empty())
            return result;
        const auto* garden = At<const u64* (*)()>(gardenSave)();
        if (!garden || !*garden || At<bool (*)()>(saving)())
            return result;
        const auto* rows = storage::TitleRows(*garden);
        restored = true;
        ofBoot[12] = rows ? 1 : 0;
        if (!rows || !AllocateScenePools(true))
            return result;
        for (unsigned layer = 0; layer < 2; ++layer)
            for (unsigned i = 0; i < rows->size() && !displays.full(); ++i) {
                const auto& row = (*rows)[i];
                if (!row.active || storage::LooseRow(row) ||
                    bool(row.rotation & storage::Tabletop) != layer)
                    continue;
                const Item item(row.id, row.flags);
                if (!PreviewName(item) || (layer && !Support(row.x, row.z)))
                    continue;
                auto& d = displays.emplace_back();
                d.placed = {item, row.x, row.z, u8(row.rotation & 3), u8(layer), 0, {}};
                Index(d);
                d.power = storage::Power(row);
                ofBoot[12] = ofBoot[12] + 1;
            }
    }
    PreviewQueue next{};
    unsigned visible = 0;
    for (auto& d : displays) {
        if (d.previewRetry)
            --d.previewRetry;
        if (d.previewRejected)
            continue;
        if (refresh || !d.ranked) {
            d.rank = ViewRank(d, x, z, 0, 0, field + 0x354c);
            d.ranked = true;
        }
        if (d.rank == outside)
            continue;
        ++visible;
        next.Consider(d);
    }
    ofBoot[13] = visible;
    streamStats.pending = 0;
    StreamViews(next);
    return result;
}
} // namespace furniture
