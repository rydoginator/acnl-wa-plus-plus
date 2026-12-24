#include "native_placements.hpp"
#include "native_fs.hpp"

// No framework filesystem, C++ heap, or dresser references in this unit.
// Bank selection is bound to the game's actual secure-save generation.
namespace furniture::storage {
namespace {
using namespace fs;
constexpr U32 Magic = 0x33464746, Version = 3, TempMagic = 0x54464746;
constexpr const char* Files[] = {FieldFile, MainStreetFile,  IslandFile,
                                 CampFile,  "/ms_items.dat", "/cg_items.dat"};
constexpr char PreviousPermanent[] = "/furniture.dat",
               Temps[][17] = {"/of_temp.dat",    "/of_ms_temp.dat", "/of_is_temp.dat",
                              "/of_cg_temp.dat", "/of_msi_tmp.dat", "/of_cgi_tmp.dat"};
// Legacy journal layout from src/placements.cpp. Only intact, empty journals
// may be ignored automatically; nonempty/corrupt journals are never changed.
struct alignas(8) LegacyImage {
    U32 magic, version, owner, checksum;
    U64 generation;
    Record rows[180];
};
static_assert(sizeof(LegacyImage) == 1464);
struct alignas(8) Image {
    U32 magic, version, count, checksum;
    U64 generation;
    U32 sequence, reserved;
    Records records;
};
static_assert(sizeof(Image) == ImageBytes);
// Legacy inspection and journal reads are synchronous, mutually exclusive.
union JournalScratch {
    Image image;
    LegacyImage old;
};
JournalScratch scratch{};
Image& candidate = scratch.image;
struct Store {
    Image working{};
    unsigned index{};
    U32 lastError{}, freeBytes{}, count{};
    bool opened{}, writable{}, dirty{}, tempDirty{}, hasFile{}, staged{}, needsBaseline{},
        tempCreated{}, room{};
    unsigned committedBank{}, stagedBank{}, tick{};
    U64 expectedGeneration{};
    U32 stagedSequence{};
    void PublishCount();
    bool Error(Result result);
    void PublishFree(U64 bytes);
    Result OwnTemp(Archive archive, bool& exists);
    void ClearTemp();
    void Empty(U64 generation);
    void Reset();
    bool Open(U64 generation);
    bool CheckLegacy(const uint16_t* identity);
    bool Ready();
    const Records& Rows();
    unsigned FreeSlot();
    bool Set(unsigned i, Record record);
    bool PrepareCommit(U64 previous, U64 next);
    void FinishCommit(bool success, U64 actual);
    bool FlushTemp();
    void Tick();
    U32 LastError();
    U32 FreeBytesLow();
    U32 Count();
};
Store stores[sizeof(Files) / sizeof(*Files)]{};
static_assert(sizeof(Temps) / sizeof(*Temps) == sizeof(stores) / sizeof(*stores));
Store* active = stores;
void InitIndices() {
    unsigned i = 0;
    for (auto& store : stores)
        store.index = i++;
}

void Zero(void* p, unsigned n) {
    auto* b = static_cast<uint8_t*>(p);
    while (n--)
        *b++ = 0;
}
void Copy(void* dst, const void* src, unsigned n) {
    auto* d = static_cast<uint8_t*>(dst);
    auto* s = static_cast<const uint8_t*>(src);
    while (n--)
        *d++ = *s++;
}
U32 Hash(const void* p, unsigned n) {
    auto* b = static_cast<const uint8_t*>(p);
    U32 handle = 2166136261u;
    while (n--)
        handle = (handle ^ *b++) * 16777619u;
    return handle;
}
bool Blank(const Image& image) {
    auto* b = reinterpret_cast<const uint8_t*>(&image);
    for (unsigned n = 0; n < sizeof(image); ++n)
        if (b[n])
            return false;
    return true;
}
bool ValidRecord(const Record& record, unsigned index) {
    if (index >= 4)
        return !record.active ||
               (record.active == 1 && record.id != 0xffff && (record.id & 0x7fff) != 0x7ffe &&
                (index == 4 ? record.rotation == 1
                            : record.rotation == 159 || record.rotation == 160));
    return !record.active || ActivePlacement(record);
}
void Store::PublishCount() {
    U32 n = 0;
    for (unsigned i = 0; i < Capacity; ++i)
        n += working.records[i].active != 0;
    __atomic_store_n(&count, n, __ATOMIC_RELAXED);
}
bool Store::Error(Result result) {
    __atomic_store_n(&lastError, result, __ATOMIC_RELAXED);
    return false;
}
void Store::PublishFree(U64 bytes) {
    __atomic_store_n(&freeBytes, bytes > 0xffffffffull ? 0xffffffffu : U32(bytes),
                     __ATOMIC_RELAXED);
}
void Seal(Image& image, U32 magic, U64 generation, U32 sequence) {
    image.magic = magic;
    image.version = Version;
    image.count = Capacity;
    image.generation = generation;
    image.sequence = sequence;
    image.reserved = 0;
    image.checksum = 0;
    image.checksum = Hash(&image, sizeof(image));
}
bool Valid(Image& image, U32 magic, unsigned index) {
    if (image.magic != magic || image.version != Version || image.count != Capacity ||
        image.reserved)
        return false;
    U32 sum = image.checksum;
    image.checksum = 0;
    const bool ok = Hash(&image, sizeof(image)) == sum;
    image.checksum = sum;
    if (!ok)
        return false;
    for (unsigned n = 0; n < Capacity; ++n)
        if (!ValidRecord(image.records[n], index))
            return false;
    return true;
}
struct ArchiveScope {
    Archive a{};
    bool own{};
    Result ReadSave() {
        auto result = MountedSave(a);
        if (!Failed(result))
            return result;
        result = OpenArchive(4, a);  // ARCHIVE_SAVEDATA
        own = !Failed(result);
        return result;
    }
    Result SD() {
        auto result = OpenArchive(9, a);  // ARCHIVE_SDMC
        own = !Failed(result);
        return result;
    }
    ~ArchiveScope() {
        if (own)
            CloseArchive(a);
    }
};
struct FileScope {
    U32 h{};
    Result Open(Archive archive, const char* p, U32 flags) {
        return OpenFile(archive, p, flags, h);
    }
    Result Close() {
        if (!h)
            return 0;
        auto f = h;
        h = 0;
        return CloseFile(f);
    }
    ~FileScope() {
        Close();
    }
};
Result Sized(FileScope& file, U64 size) {
    U64 n;
    auto result = FileSize(file.h, n);
    return Failed(result) ? result : n != size ? BadFormat : 0;
}
Result WriteBank(FileScope& file, unsigned bank, const Image& img) {
    return Write(file.h, U64(bank) * sizeof(Image), &img, sizeof(img));
}
// Only our own checksummed temp file can be overwritten/deleted. Never import
// it on a cold boot: quitting without saving discards uncommitted placements.
Result Store::OwnTemp(Archive archive, bool& exists) {
    exists = false;
    FileScope file;
    auto result = file.Open(archive, Temps[index], 1);  // FS_OPEN_READ
    if (Missing(result))
        return 0;
    if (Failed(result))
        return result;
    exists = true;
    if (Failed(result = Sized(file, sizeof(Image))))
        return result;
    if (Failed(result = Read(file.h, 0, &candidate, sizeof(candidate))))
        return result;
    return Valid(candidate, TempMagic, index) || tempCreated ? 0 : BadFormat;
}
void Store::ClearTemp() {
    ArchiveScope archive;
    bool exists = false;
    if (!Failed(archive.SD()) && !Failed(OwnTemp(archive.a, exists)) && exists)
        DeleteFile(archive.a, Temps[index]);
}
void Store::Empty(U64 generation) {
    Zero(&working, sizeof(working));
    Seal(working, Magic, generation, 0);
    PublishCount();
}

void Store::Reset() {
    // A full garden reload is the session boundary, not a room transition.
    ClearTemp();
    opened = writable = dirty = tempDirty = hasFile = staged = needsBaseline = tempCreated = room =
        false;
    committedBank = stagedBank = tick = 0;
    expectedGeneration = 0;
    stagedSequence = 0;
    Empty(0);
    Error(0);
    PublishFree(0);
}
bool Store::Open(U64 generation) {
    if (opened)
        return writable && working.generation == generation;
    Empty(generation);
    ArchiveScope archive;
    auto r = archive.ReadSave();
    if (Failed(r))
        return Error(r);
    U64 free = 0;
    r = FreeBytes(archive.a, free);
    if (!Failed(r))
        PublishFree(free);
    FileScope f;
    r = f.Open(archive.a, Files[index], 1);
    if (Missing(r)) {
        // Check for legacy records before creating a new placement file.
        if (index == 0) {
            FileScope old;
            const auto oldResult = old.Open(archive.a, PreviousPermanent, 1);
            if (!Failed(oldResult)) {
                constexpr char message[] =
                    "OF SAVE rename furniture.dat to fg_furniture.dat offline\n";
                Trace(message, sizeof(message) - 1);
                return Error(BadFormat);
            }
            if (!Missing(oldResult))
                return Error(oldResult);
        }
        // Do not create an empty permanent file until the first real save.
        opened = true;
        hasFile = false;
        writable = true;
        room = free >= PermanentBytes;
        if (!room)
            Error(Unavailable);
        else
            Error(0);
        return true;
    }
    if (Failed(r))
        return Error(r);
    hasFile = true;
    if (Failed(r = Sized(f, PermanentBytes)))
        return Error(r);
    bool found = false, allBlank = true;
    for (unsigned bank = 0; bank < 2; ++bank) {
        if (Failed(r = Read(f.h, U64(bank) * sizeof(Image), &candidate, sizeof(candidate))))
            return Error(r);
        allBlank &= Blank(candidate);
        if (!Valid(candidate, Magic, index) || candidate.generation != generation)
            continue;
        // The sequence can wrap. A bank numbered 0 can be newer than one numbered 0xffffffff.
        if (!found || static_cast<int32_t>(candidate.sequence - working.sequence) > 0) {
            Copy(&working, &candidate, sizeof(working));
            committedBank = bank;
            found = true;
        }
    }
    // A blank image can result from interrupted initial creation. Other invalid
    // or generation-mismatched images must never be silently replaced.
    if (!found && !allBlank)
        return Error(BadFormat);
    if (!found) {
        Empty(generation);
        committedBank = 0;
    }
    opened = writable = room = true;
    dirty = tempDirty = false;
    PublishCount();
    Error(0);
    return true;
}
bool Store::CheckLegacy(const uint16_t* identity) {
    auto& legacy = scratch.old;
    if (!identity)
        return Error(Unavailable);
    ArchiveScope archive;
    auto result = archive.SD();
    if (Failed(result))
        return Error(result);
    char path[] = "/luma/plugins/" OF_titlePath "/00000000/fgfurn.dat.bak";
    constexpr char hex[] = "0123456789ABCDEF";
    const U32 owner = Hash(identity, 44);
    constexpr unsigned at = sizeof("/luma/plugins/" OF_titlePath "/") - 1;
    constexpr unsigned end = sizeof("/luma/plugins/" OF_titlePath "/00000000/fgfurn.dat") - 1;
    for (unsigned i = 0; i < 8; ++i)
        path[at + i] = hex[(owner >> (28 - 4 * i)) & 15];
    const char* endings[] = {"", ".bak", ".new"};
    for (auto* ext : endings) {
        unsigned i = 0;
        do {
            path[end + i] = ext[i];
        } while (ext[i++]);
        FileScope file;
        result = file.Open(archive.a, path, 1);
        if (Missing(result))
            continue;
        if (Failed(result))
            return Error(result);
        result = Sized(file, sizeof(legacy));
        if (!Failed(result))
            result = Read(file.h, 0, &legacy, sizeof(legacy));
        if (!Failed(result)) {
            const U32 checksum = legacy.checksum;
            legacy.checksum = 0;
            const bool valid = legacy.magic == 0x52464746u &&
                               (legacy.version == 1 || legacy.version == 2) &&
                               legacy.owner == owner && Hash(&legacy, sizeof(legacy)) == checksum;
            legacy.checksum = checksum;
            if (!valid)
                result = BadFormat;
            else {
                bool active = false;
                for (const auto& row : legacy.rows)
                    if (row.active) {
                        active = true;
                        break;
                    }
                if (active)
                    result = LegacyPlacements;
            }
        }
        if (Failed(result)) {
            constexpr char msg[] = "OF SAVE legacy journal blocks placement: ";
            char line[sizeof(msg) + sizeof(path)];
            Copy(line, msg, sizeof(msg) - 1);
            Copy(line + sizeof(msg) - 1, path, end + i - 1);
            line[sizeof(msg) - 1 + end + i - 1] = '\n';
            Trace(line, sizeof(msg) - 1 + end + i);
            return Error(result);
        }
        constexpr char msg[] = "OF SAVE empty legacy journal ignored\n";
        Trace(msg, sizeof(msg) - 1);
    }
    Error(0);
    return true;
}
bool Store::Ready() {
    return opened && writable && room && !staged;
}
const Records& Store::Rows() {
    return working.records;
}
// An inactive row can still be holding the angle of a flower somebody turned.
unsigned Store::FreeSlot() {
    if (!Ready())
        return NoSlot;
    for (unsigned i = 0; i < Capacity; ++i)
        if (!working.records[i].active && !FlowerRow(working.records[i]))
            return i;
    return NoSlot;
}
bool Store::Set(unsigned i, Record record) {
    if (!Ready() || i >= Capacity || !ValidRecord(record, index))
        return false;
    const auto& old = working.records[i];
    if (old.id == record.id && old.flags == record.flags && old.x == record.x &&
        old.z == record.z && old.rotation == record.rotation && old.active == record.active)
        return true;
    const U32 n = Count() + (record.active != 0) - (old.active != 0);
    working.records[i] = record;
    dirty = tempDirty = true;
    __atomic_store_n(&count, n, __ATOMIC_RELAXED);
    return true;
}
bool Store::PrepareCommit(U64 previous, U64 next) {
    staged = false;
    if (!Open(previous))
        return false;
    if (!dirty && !hasFile)
        return true;
    // Save and continue can advance the town save even if nobody moved any furniture.
    if (!dirty && previous == next)
        return true;
    Archive archive;
    auto result = MountedSave(archive);
    if (Failed(result))
        return Error(result);
    FileScope file;
    if (!hasFile) {
        U64 free = 0;
        result = FreeBytes(archive, free);
        if (Failed(result))
            return Error(result);
        PublishFree(free);
        if (free < PermanentBytes)
            return Error(Unavailable);
        if (Failed(result = CreateFile(archive, Files[index], PermanentBytes)))
            return Error(result);
        needsBaseline = true;
        hasFile = true;
    }
    if (Failed(result = file.Open(archive, Files[index], 3)))  // Read | write. We already created the file at its full size.
        return Error(result);
    if (Failed(result = Sized(file, PermanentBytes)))
        return Error(result);
    if (needsBaseline) {
        // Initial bank holds the pre-placement state. This preserves a valid
        // previous generation even on a filesystem without transactional IO.
        Zero(&candidate, sizeof(candidate));
        Seal(candidate, Magic, previous, 0);
        if (Failed(result = WriteBank(file, 0, candidate)))
            return Error(result);
        committedBank = 0;
        needsBaseline = false;
    }
    stagedBank = 1 - committedBank;
    stagedSequence = working.sequence + 1;
    expectedGeneration = next;
    Copy(&candidate, &working, sizeof(candidate));
    Seal(candidate, Magic, next, stagedSequence);
    if (Failed(result = WriteBank(file, stagedBank, candidate)))
        return Error(result);
    if (Failed(result = file.Close()))
        return Error(result);
    staged = true;
    Error(0);
    return true;
}
void Store::FinishCommit(bool success, U64 actual) {
    if (!staged) {
        if (success && opened && !hasFile)
            working.generation = actual;
        return;
    }
    // Only switch banks once the game confirms it saved the same generation we wrote.
    if (success && actual == expectedGeneration) {
        Seal(working, Magic, actual, stagedSequence);
        committedBank = stagedBank;
        dirty = tempDirty = false;
        staged = false;
        ClearTemp();
        tempCreated = false;
        Error(0);
        return;
    }
    // Native save failed. Never promote the staged bank. Prevent additional
    // mutations until a full reload, particularly if the counter advanced.
    // On real hardware the uncommitted archive transaction should roll back.
    staged = false;
    writable = false;
    Error(Unavailable);
}
// This copy lives on the SD card. We only switch save banks when the game saves.
bool Store::FlushTemp() {
    if (!tempDirty)
        return true;
    if (!Ready())
        return false;
    ArchiveScope archive;
    auto result = archive.SD();
    if (Failed(result))
        return Error(result);
    bool exists = false;
    if (Failed(result = OwnTemp(archive.a, exists)))
        return Error(result);
    if (!exists) {
        if (Failed(result = CreateFile(archive.a, Temps[index], sizeof(Image))))
            return Error(result);
        tempCreated = true;
    }
    FileScope file;
    if (Failed(result = file.Open(archive.a, Temps[index], 3)))  // Read | write, no create
        return Error(result);
    if (Failed(result = Sized(file, sizeof(Image))))
        return Error(result);
    Copy(&candidate, &working, sizeof(candidate));
    Seal(candidate, TempMagic, working.generation, working.sequence);
    if (Failed(result = Write(file.h, 0, &candidate, sizeof(candidate))))
        return Error(result);
    if (Failed(result = file.Close()))
        return Error(result);
    tempDirty = false;
    Error(0);
    return true;
}
void Store::Tick() {
    if (++tick >= 120) {
        tick = 0;
        if (tempDirty)
            FlushTemp();
    }
}
U32 Store::LastError() {
    return __atomic_load_n(&lastError, __ATOMIC_RELAXED);
}
U32 Store::FreeBytesLow() {
    return __atomic_load_n(&freeBytes, __ATOMIC_RELAXED);
}
U32 Store::Count() {
    return __atomic_load_n(&count, __ATOMIC_RELAXED);
}
} // namespace
Store* ground = stores + 4;
bool OpenGround(bool camp, uint64_t generation) {
    InitIndices();
    ground = stores + (camp ? 5 : 4);
    return ground->Open(generation) && ground->Ready();
}
const Records& GroundRows() {
    return ground->Rows();
}
bool SetGround(unsigned i, Record row) {
    return ground->Set(i, row);
}
unsigned GroundSlot() {
    return ground->FreeSlot();
}
void Select(Area area) {
    InitIndices();
    active = &stores[static_cast<unsigned>(area)];
}
void Reset() {
    InitIndices();
    for (auto& store : stores)
        store.Reset();
}
bool Open(uint64_t g) {
    return active->Open(g);
}
bool Ready() {
    return active->Ready();
}
bool CheckLegacy(const uint16_t* id) {
    return active->CheckLegacy(id);
}
const Records& Rows() {
    return active->Rows();
}
// Read only the committed town matching the title's loaded garden. Never
// open a writable session, change the active store or touch temp files.
// The title screen needs to draw the town before anyone picks a player.
const Records* TitleRows(uint64_t generation) {
    ArchiveScope archive;
    FileScope file;
    if (!generation || Failed(archive.ReadSave()) || Failed(file.Open(archive.a, FieldFile, 1)) ||
        Failed(Sized(file, PermanentBytes)))
        return nullptr;
    unsigned best = 2;
    U32 sequence = 0;
    for (unsigned bank = 0; bank < 2; ++bank) {
        if (Failed(Read(file.h, U64(bank) * sizeof(Image), &candidate, sizeof(candidate))))
            return nullptr;
        if (candidate.generation == generation && Valid(candidate, Magic, 0) &&
            (best == 2 || static_cast<int32_t>(candidate.sequence - sequence) > 0)) {
            best = bank;
            sequence = candidate.sequence;
        }
    }
    if (best == 2)
        return nullptr;
    if (best == 0 && (Failed(Read(file.h, 0, &candidate, sizeof(candidate))) ||
                      candidate.generation != generation || !Valid(candidate, Magic, 0)))
        return nullptr;
    return &candidate.records;
}
// Serve the host's committed or live area without switching the local manager.
const Records* VisitRows(Area area, uint64_t generation) {
    InitIndices();
    auto& store = stores[static_cast<unsigned>(area)];
    return store.Open(generation) && store.Ready() ? &store.Rows() : nullptr;
}
unsigned FreeSlot() {
    return active->FreeSlot();
}
bool Set(unsigned slot, Record row) {
    return active->Set(slot, row);
}
bool FlushTemp() {
    return active->FlushTemp() && ground->FlushTemp();
}
void Tick() {
    active->Tick();
    ground->Tick();
}
uint32_t LastError() {
    return active->LastError();
}
uint32_t FreeBytesLow() {
    return active->FreeBytesLow();
}
uint32_t Count() {
    return active->Count();
}

// Even unvisited files must follow the native secure generation. Do not
// change which store the current scene's actors use while staging.
bool PrepareCommit(uint64_t previous, uint64_t next) {
    InitIndices();
    for (auto& s : stores)
        if (!s.Open(previous))
            return false;
    for (auto& s : stores)
        if (!s.PrepareCommit(previous, next)) {
            for (auto& pending : stores)
                pending.staged = false;
            return false;
        }
    return true;
}
void FinishCommit(bool success, uint64_t actual) {
    for (auto& store : stores)
        store.FinishCommit(success, actual);
}
} // namespace furniture::storage
