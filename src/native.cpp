#include "native.hpp"
#include "outdoor.hpp"

namespace furniture {
namespace {
constexpr u32 Text = 0x100000;
constexpr u32 TextSize = OF_textSize;
constexpr u32 Capacities = OF_capacities;
constexpr u32 Imports = OF_imports;
struct Locations {
    u32 stage, manager, slots;
};
Locations locations{};
u32 factoryAddress{};

bool Mapped(u32 address, u32 length, u32 permissions) {
    return StockRange(address, length, permissions);
}

u32 Word(u32 address) {
    return *reinterpret_cast<const volatile u32*>(address);
}

u32 Checksum(u32 address, u32 bytes) {
    const auto* data = reinterpret_cast<const u8*>(address);
    u32 crc = ~0u;
    for (u32 i = 0; i < bytes; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

u32 BranchTarget(u32 instruction) {
    // Both instructions are ARM BLs inside the fingerprinted function.
    u32 offset = (Word(instruction) & 0xffffffu) << 2;
    if (offset & 0x2000000u)
        offset |= 0xfc000000u;
    return instruction + 8 + offset;
}
} // namespace

bool ModuleTextMatches(unsigned address, unsigned bytes, unsigned crc) {
    return Checksum(address, bytes) == crc;
}

bool Resolve(uint64_t title) {
    locations = {};
    factoryAddress = 0;
    if (title != OF_title || !Mapped(Text, TextSize, MEMPERM_READEXECUTE) ||
        !Mapped(Capacities, 165 * 4, MEMPERM_READ) || Checksum(Capacities, 165 * 4) != 0x547dad3d)
        return false;
    ofBoot[3] = 11;
    u32 factory = 0;
    for (u32 p = Text; p <= Text + TextSize - 0xb8; p += 4) {
        if (Word(p) == 0xe92d40f8 && Word(p + 4) == 0xe1a04000 &&
            Checksum(p, 0xb8) == OF_factoryCRC) {
            // If we found it twice we can't tell which one to call.
            if (factory)
                return false;
            factory = p;
        }
    }
    if (!factory)
        return false;
    ofBoot[3] = 12;
    const u32 stageGetter = BranchTarget(factory + 0x44);
    const u32 slotsGetter = BranchTarget(factory + 0x54);
    if (!Mapped(stageGetter, 16, MEMPERM_READEXECUTE) ||
        !Mapped(slotsGetter, 12, MEMPERM_READEXECUTE) || Word(stageGetter) != 0xe59f0004 ||  // ldr r0, [pc, #4]
        Word(stageGetter + 4) != 0xe5d00002 || Word(stageGetter + 8) != 0xe12fff1e ||  // ldrb r0, [r0, #2] then bx lr
        Word(slotsGetter) != 0xe59f0000 || Word(slotsGetter + 4) != 0xe12fff1e)  // ldr r0, [pc] then bx lr
        return false;
    ofBoot[3] = 13;
    Locations found{Word(stageGetter + 12) + 2, Word(factory + 0xb4) + 4, Word(slotsGetter + 8)};
    if (!Mapped(found.stage, 1, MEMPERM_READWRITE) ||
        !Mapped(found.manager, 4, MEMPERM_READWRITE) ||
        !Mapped(found.slots, 48 * 4, MEMPERM_READWRITE))
        return false;
    ofBoot[3] = 14;
    for (unsigned i = 0; i < 3; ++i)
        if (Word(Imports + i * 8) != 0xe51ff004)  // ldr pc, [pc, #-4] jumps through the next word.
            return false;
    locations = found;
    factoryAddress = factory;
    return true;
}

unsigned Factory() {
    return factoryAddress;
}

unsigned CurrentStage() {
    return locations.stage ? *reinterpret_cast<const volatile u8*>(locations.stage) : 165;
}

bool IsTown() {
    return OutdoorStage(CurrentStage());
}

bool IsTownManager(const void* manager) {
    return manager && IsTown() && Word(locations.manager) == reinterpret_cast<u32>(manager);
}

bool OwnsTownSlot(unsigned slot, const void* argument) {
    if (!IsTown() || !Word(locations.manager) || slot >= 48 ||
        slot >= FurnitureCapacity(CurrentStage(), Word(Capacities + 4 * CurrentStage())))
        return false;
    const u32 actor = Word(locations.slots + 4 * slot);
    return actor && Word(actor + 8) == reinterpret_cast<u32>(argument);
}

// Use the same active slots as BsFtrMgr's free count at 0x746234.
// Only compare pointers. The caller owns its actor until DestroyDisplay.
bool InFurnitureSlots(const Scene& scene, const void* actor) {
    for (unsigned i = 0; i < scene.capacity; ++i)
        if (Word(locations.slots + 4 * i) == reinterpret_cast<u32>(actor))
            return true;
    return false;
}

bool ReadScene(Scene& scene) {
    if (!locations.stage)
        return false;
    const auto* stage = reinterpret_cast<const volatile u8*>(locations.stage);
    Scene sample{};
    sample.stage = *stage;
    if (sample.stage >= 165)
        return false;
    sample.capacity = FurnitureCapacity(sample.stage, Word(Capacities + 4 * sample.stage));
    if (sample.capacity > 48)
        sample.capacity = 48;
    for (unsigned i = 0; i < sample.capacity; ++i)
        sample.occupied += Word(locations.slots + 4 * i) != 0;
    const u32 manager = Word(locations.manager);
    sample.manager = manager != 0;
    // BsFtrMgr + 20 owns a separate bank pool. Its low halfword at +8
    // counts claims, including GeneralObj previews borrowed by the mod.
    if (manager && OutdoorStage(sample.stage))
        sample.leased = Word(manager + 28) & 0xffff;
    // Loader-owned literals in the permanent image track module reloads.
    // Observe the bindings without following any pointer into CRO memory.
    const u32 registration = Word(Imports + 20);
    if (registration >= OF_registerFtr && ((registration - OF_registerFtr) & 0xfff) == 0) {
        const u32 base = registration - OF_registerFtr;
        sample.linked =
            Word(Imports + 4) == base + OF_initFtr && Word(Imports + 12) == base + OF_createFtr;
    }
    // Did the room change while we were counting? Throw this sample out if it did.
    if (*stage != sample.stage || Word(locations.manager) != manager ||
        Word(Imports + 20) != registration)
        return false;
    scene = sample;
    return true;
}
} // namespace furniture
