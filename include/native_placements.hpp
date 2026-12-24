#pragma once
#include <stdint.h>
namespace furniture::storage {
struct Record {
    uint16_t id, flags;
    uint8_t x, z, rotation, active;
};
static_assert(sizeof(Record) == 8);
// Active furniture rows only. Bits 0..1 are yaw, 2..3 are power and
// bit 4 selects the second (tabletop) layer. Drops and flowers are separate.
constexpr uint8_t Tabletop = 0x10;
constexpr uint8_t LooseTop = Tabletop | 0x20;
inline uint8_t LoosePose(uint8_t yaw) {
    return LooseTop | (yaw & 3);
}
// Bells on a table still go back in your pockets as Bells. Keep the original item ID.
inline bool LooseRow(const Record& r) {
    return (r.rotation & 0xfc) == LooseTop;
}
inline uint8_t Power(const Record& r) {
    return (r.rotation >> 2) & 3;
}
inline bool ValidPose(const Record& r) {
    return r.rotation < 0x20 && Power(r) <= 2;
}
// Network furniture pages carry the same active rows as the save.
inline bool ActivePlacement(const Record& r) {
    if (LooseRow(r))
        return r.active == 1 && (r.id & 0x7fff) < 0x7ffe;
    return r.active && (r.id & 0xe000) == 0x2000 && r.active <= 92 && ValidPose(r);
}
inline uint8_t Pose(uint8_t yaw, uint8_t power, uint8_t layer) {
    return (yaw & 3) | (power << 2) | (layer ? Tabletop : 0);
}
// Local-only flower metadata in an otherwise inactive eight-byte row.
// No game item flags are edited. Legacy readers skip inactive rows.
constexpr uint16_t FlowerTag = 0xf100;
// Earlier builds also set bit 2. Keep the low two angle bits and let
// zero-angle records be reused without rewriting existing saves.
inline bool FlowerRow(const Record& r) {
    return !r.active && (r.flags & 0xff00) == FlowerTag && (r.rotation & 3) && r.rotation <= 7;
}
// Native save archive names: at most 16 ASCII bytes per component.
enum class Area : unsigned { Field, MainStreet, Island, Camp, StreetDrops, CampDrops };
void Select(Area area);
inline constexpr char FieldFile[] = "/fg_furniture.dat";
inline constexpr char CampFile[] = "/cg_furniture.dat";
inline constexpr char IslandFile[] = "/is_furniture.dat";
inline constexpr char MainStreetFile[] = "/ms_furniture.dat";
static_assert(sizeof(CampFile) - 2 == 16 && sizeof(FieldFile) - 2 == 16 &&
                  sizeof(IslandFile) - 2 == 16 && sizeof(MainStreetFile) - 2 == 16,
              "Native save filename length");
constexpr unsigned Capacity = 2048;
// Slot 0 is a real placement. Use the first index past the array when there's no room.
constexpr unsigned NoSlot = Capacity;
struct Records {
    Record rows[Capacity];
    constexpr unsigned size() const {
        return Capacity;
    }
    Record& operator[](unsigned i) {
        return rows[i];
    }
    const Record& operator[](unsigned i) const {
        return rows[i];
    }
};
// Game-thread storage; native load and commit run at the game's save boundary.
// Read-only archive probes never mount or format the game's data: mount.
void Reset();
bool Open(uint64_t generation);
bool OpenGround(bool camp, uint64_t generation);
const Records& GroundRows();
bool SetGround(unsigned i, Record row);
unsigned GroundSlot();
bool CheckLegacy(const uint16_t* identity);
bool Ready();
const Records& Rows();
// Scratch rows consumed synchronously by the title field update.
const Records* TitleRows(uint64_t generation);
const Records* VisitRows(Area area, uint64_t generation);
unsigned FreeSlot();
bool Set(unsigned slot, Record row);
bool PrepareCommit(uint64_t previous, uint64_t next);
void FinishCommit(bool success, uint64_t actualGeneration);
bool FlushTemp();
void Tick();
uint32_t LastError();
uint32_t FreeBytesLow();
uint32_t Count();
constexpr unsigned ImageBytes = 32 + Capacity * 8;
constexpr unsigned PermanentBytes = 2 * ImageBytes;
} // namespace furniture::storage
