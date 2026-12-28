// SPDX-License-Identifier: GPL-2.0-or-later
// Adapted from VHBC's hfps.cpp. See notices/60fps.txt.
// Keep the interpolation state in the allocation after UlcdFramework.
using Word = unsigned;
using Byte = unsigned char;
using FrameCallback = void (*)(Byte*);

constexpr Word FrameworkBytes = 0x178;
constexpr Word AllocationBytes = 0x8000;
constexpr Word FrameRateOption = 1;
constexpr Word FlowerOption = 2;
constexpr Word BottomFrameRateOption = 4;
constexpr Word Screens = FrameRateOption | BottomFrameRateOption;
constexpr Word AllOptions = Screens | FlowerOption;
constexpr Word BucketBits = 5;
constexpr Word BucketCount = 1u << BucketBits;
constexpr Word Ways = 4;
constexpr Word MatrixFloats = 12;

struct Pose {
    Word key, tick;
    float previous[MatrixFloats], current[MatrixFloats];
    Byte previousAlpha, currentAlpha;
};
using PoseBucket = Pose[Ways];
enum PlayerPart : Word { Head, Accessory, Cap, Helmet, CustomCap, WornFlower, PartCount };

struct Layout {
    Byte* manager;
    Byte* item;
    Word screen;
};
struct FrameState {
    Word frames, tick;
    Byte skipped, previousSkip, drawing, redraw;
    Word midpoint, vblankPair, updating, layoutCount, showCount, flowerResult;
    Byte* camera;
    Byte* scene;
    float previous[6], current[6];
    Word validCamera, cameraTick, options, settingsStatus, originalInterval, active;
    Layout layouts[64];
    Byte* visible[8];
    Pose poses[BucketCount][Ways];
    void* volatile flowerRequest;
    void* volatile flowerBuffer;
    bool flowersReady;
    Byte nativePackStatus;
    Word nativePackSize;
    // Each player can submit a head, a hat and glasses in the same draw.
    // Give each part four slots so they never compete with each other or scenery.
    PoseBucket playerParts[PartCount];
    // The inventory and map must not evict a player's skeleton from the top screen.
    Pose bottomPoses[BucketCount][Ways];
};
// UlcdFramework offsets used by the draw and display shims in settings.S.
static_assert(FrameworkBytes + __builtin_offsetof(FrameState, skipped) == 0x180);
static_assert(FrameworkBytes + __builtin_offsetof(FrameState, active) == 0x1e8);
static_assert(sizeof(FrameState) + FrameworkBytes <= AllocationBytes);

static Byte* pointerAt(const void* address) {
    return *static_cast<Byte* const*>(address);
}
static FrameState* frameState() {
    auto* framework = pointerAt(reinterpret_cast<const void*>(OF_fwPointer));
    return framework ? reinterpret_cast<FrameState*>(framework + FrameworkBytes) : nullptr;
}

Byte* construct(Byte*, Byte*);
Word vsync(Word);
void input();
void view(Byte*, Byte*, Byte*, Byte*, Word);
void rawlayout(Byte*, Byte*, Word);
Word rawshow(Byte*);
void plain(Word*, const float*);
void header(Word*, const float*, Word);

Byte* init(Byte* framework, Byte* args) {
    auto* end = reinterpret_cast<volatile Word*>(framework + AllocationBytes);
    auto* begin = reinterpret_cast<volatile Word*>(framework + FrameworkBytes);
    while (end > begin)
        *--end = 0;
    return construct(framework, args);
}
void layout(Byte* manager, Byte* item, Word screen) {
    auto* state = frameState();
    if (state && state->active && screen < 2) {
        const Word target = screen ? BottomFrameRateOption : FrameRateOption;
        // A draw callback can enqueue UI for the other screen. Its list is
        // only cleared by that screen's final pass, which a midpoint may skip.
        if (state->skipped & target)
            return;
        if (state->updating && (state->active & target) && state->layoutCount < 64)
            state->layouts[state->layoutCount++] = {manager, item, screen};

        // LayoutList::InsertBefore can link an entry to itself on resubmission.
        // The two lists share each pane's links. A sole entry has both links
        // null, so also check the two list heads before inserting.
        if (pointerAt(item + 4) || pointerAt(item + 8) ||
            pointerAt(manager + 8) == item || pointerAt(manager + 20) == item)
            return;
    }
    rawlayout(manager, item, screen);
}
Word show(Byte* object) {
    auto* state = frameState();
    if (state && (state->active & FrameRateOption) && state->updating && state->showCount < 8)
        state->visible[state->showCount++] = object;
    return rawshow(object);
}

// Replay UI submission only. Simulation, audio and input keep their original cadence.
void frame(Byte* framework, FrameCallback run) {
    auto* state = frameState();
    auto& interval = *reinterpret_cast<Word*>(framework + 0x70);
    // Swap presents the previous draw. Keep its selection even across a menu toggle.
    ++state->frames;
    state->previousSkip = state->skipped;
    state->skipped = 0;
    const Word requested = state->options & Screens;
    if (!(requested | state->active)) {
        run(framework);
        return;
    }
    const Word pair = vsync(0x402) >> 1;
    state->midpoint = state->active && state->vblankPair == pair;
    if (!state->midpoint) {
        // Change modes at a simulation boundary. A tap in settings must not
        // turn an extra presentation into a second update of the same tick.
        if (state->active != requested) {
            if (!state->active)
                state->originalInterval = interval;
            interval = requested ? 1 : state->originalInterval;
            state->active = requested;
            state->validCamera = 0;
            ++state->tick; // Break history across changes of render mode.
        }
        state->vblankPair = pair;
        ++state->tick;
        state->layoutCount = state->showCount = 0;
        state->updating = requested;
        state->drawing = requested & FrameRateOption;
        run(framework);
        state->updating = 0;
        return;
    }
    state->skipped = Screens ^ state->active;
    state->drawing = state->active & FrameRateOption;
    for (Word i = 0; i < state->layoutCount; ++i) {
        const Layout& entry = state->layouts[i];
        layout(entry.manager, entry.item, entry.screen);
    }
    for (Word i = 0; i < state->showCount; ++i) {
        // The draw consumes the visible flag. Restore it without executing
        // the held-item update (motion, effects and sound) a second time.
        Byte* object = state->visible[i];
        object[0x249] = object[0x24a];
    }
}
// Holding A for a frame shouldn't give us a second press on the extra draw.
void system_step() {
    auto* state = frameState();
    if (!state || !state->midpoint)
        input();
}

void note(Byte* scene, Byte* camera, Byte* matrix, Byte* gameCamera, Word mainView) {
    auto* state = frameState();
    if (state && (state->active & FrameRateOption)) {
        state->validCamera = state->camera == gameCamera && state->scene == scene &&
                             state->cameraTick + 1 == state->tick;
        state->cameraTick = state->tick;
        state->camera = gameCamera;
        state->scene = scene;
        const auto* values = reinterpret_cast<const float*>(gameCamera + 0x24);
        for (int i = 0; i < 6; ++i) {
            if (__builtin_fabsf(values[i] - state->current[i]) >= 40)
                state->validCamera = 0;
            state->previous[i] = state->current[i];
            state->current[i] = values[i];
        }
    }
    view(scene, camera, matrix, gameCamera, mainView);
}
static __attribute__((noinline)) void updateCamera(Byte* scene, Byte* gameCamera) {
    Byte* camera = scene + 0x14;
    view(scene, camera, scene + 0x29c, gameCamera, 1);
    reinterpret_cast<FrameCallback>(pointerAt(pointerAt(camera) + 8))(camera);
}
void draw(Byte* framework, FrameCallback render) {
    auto* state = frameState();
    Byte* scene = state->scene;
    Byte* camera = state->camera;
    if (!state->validCamera || state->cameraTick != state->tick ||
        pointerAt(reinterpret_cast<const void*>(OF_scenePointer)) != scene ||
        pointerAt(scene + 0x1a4) != camera || pointerAt(scene + 0x1a8)) {
        render(framework);
        return;
    }
    auto* values = reinterpret_cast<float*>(camera + 0x24);
    for (int i = 0; i < 6; ++i) {
        if (values[i] != state->current[i]) {
            render(framework);
            return;
        }
    }
    for (int i = 0; i < 6; ++i)
        values[i] =
            state->midpoint ? (state->previous[i] + state->current[i]) * .5f : state->previous[i];
    updateCamera(scene, camera);
    for (int i = 0; i < 6; ++i)
        values[i] = state->current[i];
    render(framework);
    updateCamera(scene, camera);
}

// The two low bits of aligned matrix addresses separate rigid, skeletal and
// UI transforms in the same interpolation routine.
// Keys are compared only. Model memory is never retained or written through.
constexpr Word Rigid = 0;
constexpr Word Skeleton = 1;
constexpr Word Pane = 2;
// CMDL names aren't necessarily word aligned. Read the prefix a byte at a time.
static constexpr Word tag(const char* s) {
    return Byte(s[0]) | (Byte(s[1]) << 8) | (Byte(s[2]) << 16) | (Word(Byte(s[3])) << 24);
}

// The rigid writer receives the live render object's matrix at +0x8c.
// Only read the current CMDL. Its name offset is relative to the field itself.
static __attribute__((section(".of_pose"), noinline, target("thumb")))
PoseBucket& playerBucket(FrameState& state, const float* matrix, PoseBucket& fallback) {
    const auto* object = reinterpret_cast<const Byte*>(matrix) - 0x8c;
    const auto* model = pointerAt(object + 8);
    if (!model || *reinterpret_cast<const Word*>(model + 4) != 0x4c444d43) // CMDL
        return fallback;
    const auto* field = model + 12;
    const auto* name = reinterpret_cast<const char*>(field + *reinterpret_cast<const int*>(field));
    auto& parts = state.playerParts;
    const Word prefix = tag(name);
    constexpr Word boy = tag("boy"), cap = tag("cap_"), flowerCap = tag("_cap");
    if ((prefix & 0xffffff) == boy)
        return parts[Head];
    switch (prefix) {
    case tag("bald"):
    case tag("girl"): return parts[Head];
    case tag("acc_"): return parts[Accessory];
    case cap: return parts[Cap];
    case tag("hlmt"): return parts[Helmet];
    case tag("myd_"):
        if (tag(name + 4) == cap)
            return parts[CustomCap];
        break;
    case tag("flw_"):
        // Ground flowers share the prefix. Only the wearable model ends in _cap.
        if (tag(name + __builtin_strlen(name) - 4) == flowerCap)
            return parts[WornFlower];
        break;
    }
    return fallback;
}
static Word priority(const Pose& pose, Word tick) {
    if (tick - pose.tick > 1)
        return 0;
    return 1 + (pose.key & Skeleton) * 2 + (pose.tick == tick);
}
static const float* sample(FrameState& state, const float* source, float* output, Word kind,
                           Byte* alpha = nullptr) {
    const Word address = reinterpret_cast<Word>(source);
    const Word key = address | kind;
    // Each 3x4 palette matrix advances by three 16-byte rows, visiting every
    // bucket before wrapping. Hashing raw byte addresses clustered adjacent bones.
    // Rigid objects have varying strides and often share low address bits.
    const Word hashed = (address * 2654435769u) >> (32 - BucketBits);
    const Word bucketIndex = kind == Skeleton ? (address >> 4) % BucketCount : hashed;
    // Use the same previous and midpoint samples for the head and its attachments.
    auto& poses = state.drawing == BottomFrameRateOption ? state.bottomPoses : state.poses;
    auto& bucket = kind == Rigid && state.drawing == FrameRateOption
                       ? playerBucket(state, source, poses[bucketIndex]) : poses[bucketIndex];
    Pose* entry = &bucket[0];
    const Word tick = state.tick;
    // Different skeletons can line up on the same four slots. On a miss
    // check one independent bucket, including on the next tick so a bone
    // keeps its history when its primary bucket becomes available again.
    for (Word pass = 0; ; ++pass) {
        for (Pose& candidate : pass ? poses[hashed] : bucket) {
            if (candidate.key == key) {
                entry = &candidate;
                break;
            }
            if (priority(candidate, tick) < priority(*entry, tick))
                entry = &candidate;
        }
        if (entry->key == key || kind != Skeleton || pass || hashed == bucketIndex)
            break;
    }
    if (entry->key != key || entry->tick != tick) {
        // A previously submitted rigid model can yield to a bone. Protect the
        // bone through the following tick, even when scenery is drawn first.
        const Word incomingPriority = kind == Skeleton ? 4 : 2;
        if (state.midpoint || (entry->key != key && priority(*entry, tick) >= incomingPriority))
            return source;
        bool consecutive = entry->key == key && entry->tick + 1 == tick;
        for (Word i = 0; i < MatrixFloats; ++i) {
            const float limit = (i & 3) == 3 ? 40.f : .7f;
            if (__builtin_fabsf(source[i] - entry->current[i]) >= limit)
                consecutive = false;
        }
        for (Word i = 0; i < MatrixFloats; ++i) {
            entry->previous[i] = consecutive ? entry->current[i] : source[i];
            entry->current[i] = source[i];
        }
        if (alpha) {
            entry->previousAlpha = consecutive ? entry->currentAlpha : *alpha;
            entry->currentAlpha = *alpha;
        }
        entry->key = key;
        entry->tick = tick;
    }
    if (alpha)
        *alpha = state.midpoint ? (entry->previousAlpha + entry->currentAlpha) / 2
                                : entry->previousAlpha;
    if (!state.midpoint)
        return entry->previous;
    for (Word i = 0; i < MatrixFloats; ++i)
        output[i] = (entry->previous[i] + entry->current[i]) * .5f;
    return output;
}
static __attribute__((noinline)) void emitMatrix(Word* destination, const float* source,
                                                 Word command, Word kind) {
    float buffer[MatrixFloats];
    auto* state = frameState();
    const float* pose = state && state->drawing ? sample(*state, source, buffer, kind) : source;
    if (command)
        header(destination, pose, command);
    else
        plain(destination, pose);
}
// The bare palette writer enters through the assembly shim with command zero.
void paletteMatrix(Word* destination, const float* source, Word command) {
    emitMatrix(destination, source, command, Skeleton);
}
void rigidMatrix(Word* destination, const float* source, Word command) {
    emitMatrix(destination, source, command, Rigid);
}

// Pane::MakeUniformDataSelf receives a command cursor, DrawInfo and Drawer.
// Sample the final global transform only during submission. Layout animation,
// hit testing, children and the next tick all see the unmodified native matrix.
using PaneUniforms = Word (*)(Byte*, Word, Byte*, Byte*);
Word empty_uniform(Byte*, Word, Byte*, Byte*);
Word drawPane(Byte* pane, Word cursor, Byte* info, Byte* drawer) {
    auto uniforms = reinterpret_cast<PaneUniforms>(pointerAt(pointerAt(pane) + 0x68));
    if (uniforms == empty_uniform) // A container pane has no GPU commands.
        return cursor;
    auto* state = frameState();
    if (!state || state->drawing != BottomFrameRateOption)
        return uniforms(pane, cursor, info, drawer);
    float saved[MatrixFloats], half[MatrixFloats];
    auto* matrix = reinterpret_cast<float*>(pane + 0x80);
    Byte& alpha = pane[0xb5];
    const Byte savedAlpha = alpha;
    const float* pose = sample(*state, matrix, half, Pane, &alpha);
    if (alpha != savedAlpha)
        state->redraw = 1;
    for (Word i = 0; i < MatrixFloats; ++i) {
        saved[i] = matrix[i];
        if (pose[i] != saved[i])
            state->redraw = 1;
        matrix[i] = pose[i];
    }
    Word next = uniforms(pane, cursor, info, drawer);
    alpha = savedAlpha;
    for (Word i = 0; i < MatrixFloats; ++i)
        matrix[i] = saved[i];
    return next;
}

// Layout::DrawSave normally clears m_AnimateDone after recording GPU commands.
// An interpolated layout needs another recording until it reaches its final pose.
Word finishLayout() {
    auto* state = frameState();
    if (!state)
        return 0;
    Word redraw = state->redraw;
    state->redraw = 0;
    return redraw;
}
