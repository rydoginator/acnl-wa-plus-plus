#include "native_fs.hpp"

// We use the game's FS session. Follow ControlArchive at 003461B0 -> 00348E0C on USA.
// Each request starts with (command ID << 16) | (normal words << 6) | translation words.
// Count the descriptor and its pointer as two translation words. The reply reuses
// the same buffer, so command[1] holds the FS result once SendSyncRequest returns.
namespace furniture::fs {
namespace {
// TLS is a CP15 access and must execute in ARM mode on ARM11.
__attribute__((target("arm"), noinline)) U32* Command() {
    // Each thread gets its own command buffer. Grab it on the thread doing the read or write.
    U32 tls;
    asm volatile("mrc p15, 0, %0, c13, c0, 3" : "=r"(tls));
    return reinterpret_cast<U32*>(tls + 0x80);
}
U32 Session() {
    // Native SDK getter: LDR r0, [PC,#4]; LDR r0,[r0,#0x10]; BX LR.
    // The returned word is the session HANDLE, not a pointer to one.
    return reinterpret_cast<U32 (*)()>(OF_fsSession)();
}
Result Send(U32 handle, U32* command) {
    if (!handle)
        return Unavailable;
    register U32 r0 asm("r0") = handle;
    // svcSendSyncRequest
    asm volatile("svc 0x32" : "+r"(r0)::"r1", "r2", "r3", "r12", "cc", "memory");
    // We can get a successful send and still have FS tell us the file's missing.
    // Only check the reply if the command actually made it there.
    return Failed(r0) ? r0 : command[1];
}
Result SendUser(U32* command) {
    return Send(Session(), command);
}
void CloseHandle(U32 handle) {
    register U32 r0 asm("r0") = handle;
    // svcCloseHandle
    asm volatile("svc 0x23" : "+r"(r0)::"r1", "r2", "r3", "r12", "cc", "memory");
}
U32 Ptr(const void* p) {
    return static_cast<U32>(reinterpret_cast<uintptr_t>(p));
}
U32 Length(const char* p) {
    // Start at 1 for the null at the end. FS counts that too.
    U32 n = 1;
    while (*p++)
        ++n;
    return n;
}
void Path(U32* command, unsigned type, unsigned desc, const char* name) {
    const U32 n = Length(name);
    command[type] = 3;          // PATH_ASCII
    command[type + 1] = n;      // Byte count including the null terminator
    command[desc] = (n << 14) | 2;  // Static buffer 0. The path length starts at bit 14.
    command[desc + 1] = Ptr(name);  // Address of the path string
}
// Offsets and file sizes take up two slots in the command buffer, low word first.
void Pair(U32* command, U64 n) {
    command[0] = static_cast<U32>(n);
    command[1] = static_cast<U32>(n >> 32);
}
U64 Pair(const U32* command) {
    return static_cast<U64>(command[0]) | (static_cast<U64>(command[1]) << 32);
}
} // namespace
// The game already opened data: for us. Borrow the archive and leave it open.
Result MountedSave(Archive& archive) {
    archive = {};
    const auto* flags = reinterpret_cast<const volatile unsigned char*>(OF_fsFlags);
    if (flags[0] != 1 || !flags[1])
        return MountInactive;
    if (!Session())
        return SessionUnavailable;
    const auto* mount = reinterpret_cast<const U32* (*)(const char*)>(OF_fsMount)("data:");
    if (!mount)
        return MountNotFound;
    // These two words are the archive handle. The mount itself stays with the game.
    archive = {mount[2], mount[3]};
    return 0;
}
Result OpenArchive(U32 id, Archive& archive) {
    archive = {};
    static const char empty[] = "";
    auto* command = Command();
    command[0] = 0x080c00c2;    // FSUSER_OpenArchive, 3 normal words + 2 translation words
    command[1] = id;            // Archive ID. We use 4 for the save and 9 for the SD card.
    command[2] = 1;             // PATH_EMPTY
    command[3] = 1;             // One byte for the null terminator
    command[4] = (1 << 14) | 2; // Static buffer 0, one byte (size << 14, type 2)
    command[5] = Ptr(empty);    // Address of that one byte
    auto result = SendUser(command);
    if (!Failed(result))
        archive = {command[2], command[3]};  // Reply gives us the low and high halves of the archive handle.
    return result;
}
Result CloseArchive(Archive archive) {
    auto* command = Command();
    command[0] = 0x080e0080;    // FSUSER_CloseArchive, 2 normal words
    command[1] = archive.lo;    // Archive handle, low half
    command[2] = archive.hi;    // Archive handle, high half
    return SendUser(command);
}
Result FreeBytes(Archive archive, U64& n) {
    n = 0;
    auto* command = Command();
    command[0] = 0x08120080;    // FSUSER_GetFreeBytes, 2 normal words
    command[1] = archive.lo;    // Archive handle, low half
    command[2] = archive.hi;    // Archive handle, high half
    auto result = SendUser(command);
    if (!Failed(result))
        n = Pair(command + 2);  // Reply [2..3] gives us free space in bytes.
    return result;
}
Result OpenFile(Archive archive, const char* path, U32 flags, U32& handle) {
    handle = 0;
    auto* command = Command();
    command[0] = 0x080201c2;    // FSUSER_OpenFile, 7 normal words + 2 translation words
    command[1] = 0;             // Transaction ID, left at 0
    command[2] = archive.lo;    // Archive handle, low half
    command[3] = archive.hi;    // Archive handle, high half
    Path(command, 4, 8, path);  // Type and length in [4..5], descriptor and pointer in [8..9]
    command[6] = flags;         // Read = 1, write = 2, create = 4. Combine as needed.
    command[7] = 0;             // No extra file attributes
    auto result = SendUser(command);
    if (!Failed(result))
        handle = command[3];    // [2] describes the returned handle. [3] is the handle itself.
    return result;
}
Result CreateFile(Archive archive, const char* path, U64 size) {
    auto* command = Command();
    command[0] = 0x08080202;    // FSUSER_CreateFile, 8 normal words + 2 translation words
    command[1] = 0;             // Transaction ID
    command[2] = archive.lo;    // Archive handle, low half
    command[3] = archive.hi;    // Archive handle, high half
    Path(command, 4, 9, path);  // Type and length in [4..5], descriptor and pointer in [9..10]
    command[6] = 0;             // No extra file attributes
    Pair(command + 7, size);    // Initial file size in [7..8], low word first
    return SendUser(command);
}
Result DeleteFile(Archive archive, const char* path) {
    auto* command = Command();
    command[0] = 0x08040142;    // FSUSER_DeleteFile, 5 normal words + 2 translation words
    command[1] = 0;             // Transaction ID
    command[2] = archive.lo;    // Archive handle, low half
    command[3] = archive.hi;    // Archive handle, high half
    Path(command, 4, 6, path);  // Type and length in [4..5], descriptor and pointer in [6..7]
    return SendUser(command);
}
Result FileSize(U32 handle, U64& n) {
    n = 0;
    auto* command = Command();
    command[0] = 0x08040000;    // FSFILE_GetSize. The file handle goes to Send directly.
    auto result = Send(handle, command);
    if (!Failed(result))
        n = Pair(command + 2);  // Reply [2..3] gives us the file size in bytes.
    return result;
}
// A short read can still come back successful. We need the whole record before we can use it.
Result Read(U32 handle, U64 off, void* p, U32 n) {
    auto* command = Command();
    command[0] = 0x080200c2;    // FSFILE_Read, 3 normal words + 2 translation words
    Pair(command + 1, off);     // File offset in [1..2], low word first
    command[3] = n;             // Bytes requested
    command[4] = (n << 4) | 0xc;  // Mapped buffer (8) that FS can write to (4)
    command[5] = Ptr(p);        // Where FS puts the bytes
    auto result = Send(handle, command);
    // Reply [2] is how many bytes FS actually read.
    return !Failed(result) && command[2] != n ? ShortIO : result;
}
Result Write(U32 handle, U64 off, const void* p, U32 n) {
    auto* command = Command();
    command[0] = 0x08030102;    // FSFILE_Write, 4 normal words + 2 translation words
    Pair(command + 1, off);     // File offset in [1..2], low word first
    command[3] = n;             // Bytes to write
    command[4] = 1;             // FS_WRITE_FLUSH. The game still commits the archive.
    command[5] = (n << 4) | 0xa;  // Mapped buffer (8) that FS can read from (2)
    command[6] = Ptr(p);        // Where FS gets the bytes
    auto result = Send(handle, command);
    // Reply [2] is how many bytes FS actually wrote.
    return !Failed(result) && command[2] != n ? ShortIO : result;
}
Result CloseFile(U32 handle) {
    auto* command = Command();
    command[0] = 0x08080000;    // FSFILE_Close. No arguments in the buffer.
    auto result = Send(handle, command);
    // Closing the file and releasing our handle are two separate calls.
    CloseHandle(handle);
    return result;
}
// This goes to the debug output, so we can use it before the save is mounted.
void Trace(const char* p, U32 n) {
    register const char* r0 asm("r0") = p;
    register U32 r1 asm("r1") = n;
    // svcOutputDebugString
    asm volatile("svc 0x3d" : "+r"(r0), "+r"(r1)::"r2", "r3", "r12", "cc", "memory");
}
} // namespace furniture::fs
