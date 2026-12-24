// SPDX-License-Identifier: GPL-2.0-or-later
#include "native_fs.hpp"
extern "C" {
#include "fps.inc"

bool trigButton(Word);
bool touchPane(Byte*);
void scrollStep(Byte*);
bool heapAlloc(void*, Word, void*, void*, Word, Word);
Word fgModel(const char*);
void FlowerModeChanged();

// Enable the menu item only when Flowers.bin is installed.
extern const volatile char flowerPack[] = "OF3DPK00";

static FrameState* flowerState() { return frameState(); }

// ResourceLoader::Read runs after LoadAsync and before any CGFX pointers
// are bound. Extend only the current outdoor season's LoadSplit allocation.
#define FLOWER_CODE __attribute__((section(".of_flowers"), noinline))
constexpr unsigned flowerPackSize = 0x6a228;
void splitInit(unsigned*);
bool splitLoad(unsigned*, const void*, void*, unsigned);
void splitDtor(unsigned*);
void gfxRead(unsigned*, unsigned, unsigned, unsigned);

FLOWER_CODE void* flowerAllocate(void* heap, unsigned size, int alignment, void* request) {
    using Alloc = void* (*)(void*, unsigned, int);
    auto allocate = reinterpret_cast<Alloc>((*static_cast<void***>(heap))[6]);
    if (alignment == 128 && size >= 0xc0000 && size <= 0xd0400) {
        auto* state = flowerState();
        if (state && state->flowerRequest == request) {
            state->flowerRequest = nullptr;
            // If the extra space isn't there, let the game load its regular flowers.
            void* data = allocate(heap, size + 0x4ec00, alignment);
            state->flowerBuffer = data;
            if (data) return data;
        }
    }
    return allocate(heap, size, alignment);
}

FLOWER_CODE static unsigned flowerHash(const unsigned* p, unsigned bytes) {
    unsigned h = 0;
    for (unsigned i = 0; i < bytes / 4; ++i) h = ((h << 5) | (h >> 27)) ^ p[i];
    return h;
}

// OFP1 holds a shared DATA insertion, additional IMAG bytes, then sparse
// word replacements keyed by the original, unbound seasonal file.
FLOWER_CODE static bool mergeFlowers(unsigned* src, unsigned size, const unsigned* pack) {
    constexpr unsigned data = 0x4ef78/4, extra = 0x14e80/4, growth = 0x4ec00/4;
    if (flowerHash(pack, flowerPackSize) != 0x535e8f7b || src[3] != size || size % 4) return false;
    unsigned key = flowerHash(src, size), words = size/4;
    auto* table = pack + 2 + growth;
    auto* end = pack + flowerPackSize/4;
    while (end - table >= 2) {
        unsigned count = table[1];
        if (count > unsigned(end - table - 2)/2) break;
        if (table[0] == key) {
            table += 2;
            for (unsigned j = 0; j < count; ++j)
                if (table[2*j] >= words + growth) return false;
            // Move the image data from the end so we don't overwrite the part we still need.
            for (unsigned i = words; i > data; --i) src[i-1+extra] = src[i-1];
            for (unsigned i = 0; i < extra; ++i) src[data+i] = pack[2+i];
            for (unsigned i = extra; i < growth; ++i) src[words+i] = pack[2+i];
            for (unsigned j = 0; j < count; ++j) src[table[2*j]] = table[2*j+1];
            return true;
        }
        table += 2 + 2*count;
    }
    return false;
}

// A file added to the title's override directory may be absent from the
// game's RomFS lookup. Try the installed copy directly on the SD archive.
static __attribute__((target("thumb"), noinline)) Word readFlowerSD(void* heap, Word* src, Word size) {
    using namespace furniture::fs;
    Archive archive;
    Result result = OpenArchive(9, archive);  // ARCHIVE_SDMC
    if (Failed(result))
        return result;
    Word handle;
    result = OpenFile(archive, OF_FLOWER_SD_PATH, 1, handle);
    if (!Failed(result)) {
        U64 bytes;
        result = FileSize(handle, bytes);
        if (!Failed(result) && bytes != flowerPackSize)
            result = BadFormat;
        if (!Failed(result)) {
            // Use the same allocator and release pair as the native split loader.
            auto** ops = *static_cast<void***>(heap);
            auto* pack = reinterpret_cast<Word* (*)(void*, Word, int)>(ops[6])(heap, flowerPackSize, 4);
            result = pack ? Read(handle, 0, pack, flowerPackSize) : Unavailable;
            if (pack) {
                if (!Failed(result) && !mergeFlowers(src, size, pack))
                    result = BadFormat;
                reinterpret_cast<void (*)(void*, void*)>(ops[7])(heap, pack);
            }
        }
        CloseFile(handle);
    }
    CloseArchive(archive);
    return result;
}

FLOWER_CODE void flowerRead(unsigned* loader, unsigned textures, unsigned vertices, unsigned indices) {
    auto* state = flowerState();
    auto* src = reinterpret_cast<unsigned*>(loader[1]);  // Field resource buffer
    if (state && src && src == state->flowerBuffer) {
        state->flowerBuffer = nullptr;
        alignas(8) unsigned file[0xec/4];
        splitInit(file);
        // FixedSafeString may enforce the trailing NUL through its vtable.
        char name[21];
        for (unsigned i = 0; i < sizeof(name); ++i) name[i] = "Fg/Bcres/Flowers.bin"[i];
        const void* path[] = {reinterpret_cast<void*>(file[0x40/4]), name, reinterpret_cast<void*>(21)};  // FixedSafeString vtable, text and capacity including the null
        // Use the field's heap for this read. The temporary file can go as soon as we've copied it.
        auto* heap = reinterpret_cast<void*>(loader[0xe8/4]);  // Field heap
        const bool complete = splitLoad(file, path, heap, 4);
        state->nativePackStatus = reinterpret_cast<Byte*>(file)[0xe8];  // Load status byte. 3 means done.
        state->nativePackSize = file[0xd4/4];  // Bytes loaded
        const bool loaded = complete && state->nativePackStatus == 3 && file[0xd0/4];  // The data pointer belongs to file until splitDtor.
        const bool merged = loaded && state->nativePackSize == flowerPackSize &&
                            mergeFlowers(src, loader[0xf0/4], reinterpret_cast<Word*>(file[0xd0/4]));
        splitDtor(file);
        // Keep the result in the capture even when the game falls back to flat flowers.
        state->flowerResult = loaded ? (merged ? 0 : furniture::fs::BadFormat)
                                     : readFlowerSD(heap, src, loader[0xf0/4]);
        if (!furniture::fs::Failed(state->flowerResult)) {
            loader[0xf0/4] += 0x4ec00;  // Include the extra flower data in the size gfxRead sees.
            state->flowersReady = true;
        }
    }
    gfxRead(loader, textures, vertices, indices);
}

static __attribute__((target("thumb"), noinline)) void config(bool save) {
    using namespace furniture::fs;
    FrameState* state = frameState();
    if (!save && state->settingsStatus)
        return;
    Archive archive;
    if (Failed(OpenArchive(9, archive))) {  // ARCHIVE_SDMC
        state->settingsStatus = 2;
        return;
    }
    Word file, value = 0x31464f00 | state->options;  // On disk we have the option bits followed by "OF1".
    Result result = OpenFile(archive, "/of_settings.bin", save ? 6 : 1, file);  // Write | create (2 | 4) or read (1)
    if (!Failed(result)) {
        if (save)
            result = Write(file, 0, &value, 4);
        else {
            result = Read(file, 0, &value, 4);
            if (!Failed(result) && (value & ~AllOptions) == 0x31464f00)
                state->options = value & AllOptions;
            else
                result = BadFormat;
        }
        CloseFile(file);
    } else if (!save && Missing(result))
        result = 0;
    CloseArchive(archive);
    state->settingsStatus = Failed(result) ? 2 : 1;
}

// RenderGarden::CommitText uses TextBox::SetString at vtable +0x7c.
static void text(Byte* render, const char16_t* labelText) {
    auto box = pointerAt(render + 0xb8);
    if (!box)
        return;
    Word length = 0;
    while (labelText[length])
        length++;
    using SetString = void (*)(Byte*, const char16_t*, Word, Word);
    reinterpret_cast<SetString>(pointerAt(pointerAt(box) + 0x7c))(box, labelText, 0, length);
}
void settingsTitle(Byte* list) {
    config(false);
    text(list + 0xd24, u"ACNL:WA++");
}
constexpr Byte optionForRow[] = {FrameRateOption, BottomFrameRateOption, FlowerOption};
void settingsRow(Byte* list, Word index, Word row) {
    if (row >= 7)
        return;
    Byte* rowBase = list + 0x1b0 + row * 0x198;
    const char16_t *label = u" ", *value = u" ";
    switch (index) {
    case 0:
        label = u"Version";
        value = ACNLWA_VERSION;
        break;
    case 1:
    case 2:
    case 3:
        label = index == 1 ? u"Top 60 FPS (beta)" : index == 2 ? u"Bottom 60 FPS (beta)"
                                                            : u"3D flowers (beta)";
        value = index == 3 && flowerPack[7] != '1' ? u"N/A"
                : frameState()->options & optionForRow[index - 1] ? u"[x]" : u"[ ]";
        break;
    case 4:
        label = frameState()->settingsStatus == 2 ? u"Session only"
                : flowerPack[7] == '1'            ? u"Tap to toggle"
                                                  : u"Install flower pack";
        break;
    }
    text(rowBase, label);
    text(rowBase + 0xc4, value);
}
// Version is row 1. Let people tap anywhere on the label or the box for rows 2 through 4.
void settingsTick(Byte* scroll) {
    scrollStep(scroll);
    Byte* list = scroll - 0xde8;
    if (!trigButton(1 << 15))
        return;
    for (Word row = 2; row <= 4; row++) {
        if (row == 4 && flowerPack[7] != '1')
            return;
        Byte* pane = pointerAt(list + 0x1b0 + row * 0x198 + 0xb8);
        Byte* value = pointerAt(list + 0x1b0 + row * 0x198 + 0xc4 + 0xb8);
        if ((value && touchPane(value)) || (pane && touchPane(pane))) {
            frameState()->options ^= optionForRow[row - 2];
            if (row == 4)
                FlowerModeChanged();
            config(true);
            settingsRow(list, row - 1, row);
            settingsRow(list, 4, 5);
            return;
        }
    }
}
bool fieldHeap(void* heap, Word size, void* parent, void* name, Word direction, Word lock) {
    config(false);
    auto* state = flowerState();
    state->flowerBuffer = state->flowerRequest = nullptr;
    state->flowersReady = false;
    state->flowerResult = 0;
    state->nativePackStatus = 0;
    state->nativePackSize = 0;
    if (size == 0x20e000 && flowerPack[7] == '1' && (state->options & FlowerOption)) {
        // Proc +0x1c is allocator 2. The season LoadSplit is at +0x2c+0x1c.
        state->flowerRequest = static_cast<unsigned char*>(heap) + 0x2c;
        state->flowerResult = furniture::fs::Unavailable;
        size += 0x15000;
    }
    return heapAlloc(heap, size, parent, name, direction, lock);
}
bool FlowerModelsEnabled() {
    const auto* state = flowerState();
    return state && state->flowersReady && (state->options & FlowerOption);
}
unsigned long long selectFlower(const char* name, Word key) {
    if (FlowerModelsEnabled() && name[0] == 'f' &&
        name[1] == 'l' && name[2] == 'w' && name[3] == '_') {
        char alias[17] = {'m'};
        for (Word index = 1; index < 16 && name[index]; index++)
            alias[index] = name[index];
        // All 135 native keys fit below 135. The generated flowers
        // occupy a subset, so remap them to unused byte keys.
        if (Word model = fgModel(alias))
            return (static_cast<unsigned long long>(key ? key + 100 : 240) << 32) | model;
    }
    return (static_cast<unsigned long long>(key) << 32) | fgModel(name);
}
}
