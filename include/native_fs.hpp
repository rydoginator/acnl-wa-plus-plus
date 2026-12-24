#pragma once
#include <stdint.h>
namespace furniture::fs {
using U32 = uint32_t;
using U64 = uint64_t;
using Result = uint32_t;
// Keep both halves together. A file handle fits in one word, an archive takes two.
struct Archive {
    U32 lo, hi;
};
// These are our own errors so we can tell how far we got before FS failed.
constexpr Result Unavailable = 0xffffffffu, ShortIO = 0xfffffffeu;
constexpr Result BadFormat = 0xfffffffdu;
constexpr Result MountInactive = 0xfffffffcu;
constexpr Result SessionUnavailable = 0xfffffffbu;
constexpr Result MountNotFound = 0xfffffffau;
constexpr Result LegacyPlacements = 0xfffffff9u;
inline bool Failed(Result r) {
    return (r & 0x80000000u) != 0;
}
// FS status/not-found
constexpr bool Missing(Result r) {
    return r == 0xc8804470u || r == 0xc8804478u;
}
Result MountedSave(Archive&);
Result OpenArchive(U32 id, Archive&);
Result CloseArchive(Archive);
Result FreeBytes(Archive, U64&);
Result OpenFile(Archive, const char*, U32 flags, U32& handle);
Result CreateFile(Archive, const char*, U64 size);
Result DeleteFile(Archive, const char*);
Result FileSize(U32 handle, U64&);
// Read and Write return ShortIO if FS transferred fewer bytes than we asked for.
Result Read(U32 handle, U64 offset, void*, U32 bytes);
Result Write(U32 handle, U64 offset, const void*, U32 bytes);
Result CloseFile(U32 handle);
void Trace(const char*, U32 size);
} // namespace furniture::fs
