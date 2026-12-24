// Resource keys contain the full item flags. Power selects the visual
// variant, while yaw, position, interaction and sound stay per placement.
OF_COMPACT bool Distant(const Displayed& display) {
    if (display.rank == outside)
        return false;
    unsigned distance = display.rank & 4095;
    if (distance <= nearScore)
        return false;
    // An incoming side tile can request LOD before it enters the screen.
    // Keep the current detail on the way out to avoid a one-tile reload.
    if (display.rank >= modelOnly && distance < 324)
        return display.visual ? display.visual->resource->low : !display.actor;
    return distance >= (display.visual && display.visual->resource->low ? warmScore : 324u);
}
// ViewRank clears pressure detail on entry to the near actor band.
// Keep the old visual attached until the replacement finishes binding.
OF_COMPACT bool PreviewLow(const Displayed& display) {
    return display.pressureLod || Distant(display);
}
OF_COMPACT ModelView* LookupView(const Displayed& display, bool returnLod = false) {
    const auto item = display.placed.item;
    // The camera can cross a detail boundary while the loader owns a
    // request. Give an uncovered placement its matching in-flight model
    // first. Once attached, only the preferred detail can replace it.
    ModelView* pending = nullptr;
    for (auto* modelView = ResourceBucket(item); modelView; modelView = modelView->next)
        if (!modelView->stopping && modelView->key == item && modelView->power == display.power) {
            if (modelView->low == (returnLod || PreviewLow(display)))
                return modelView;
            if (!display.visual)
                pending = modelView;
        }
    return pending;
}
// A matching item ID alone doesn't tell us the model finished loading or the lamp is on.
OF_COMPACT bool ReadyView(const Displayed& display) {
    if (!display.visual)
        return false;
    auto& modelView = *display.visual->resource;
    return !modelView.stopping && !modelView.proc[15] && modelView.lightingChecked &&
           modelView.power == display.power && modelView.key == display.placed.item;
}
// A completed resource and a new async read can progress together.
// Keep only the best candidate for each in the existing placement pass.
struct PreviewQueue {
    Displayed *ready{}, *load{}, *urgent{};
    OF_COMPACT void Consider(Displayed& display) {
        if (display.rank == outside || display.previewRetry || display.previewRejected)
            return;
        if (ready && load && display.priority >= ready->priority &&
            display.priority >= load->priority)
            return;
        if (ReadyView(display) && display.visual->resource->low == PreviewLow(display))
            return;
        auto* modelView = LookupView(display);
        auto*& best = modelView ? ready : load;
        if (best && best->priority <= display.priority)
            return;
        if (modelView ? (modelView->proc[14] == 1 && !modelView->proc[15])
                      : PreviewName(display.placed.item) != nullptr)
            best = &display;
    }
};
OF_COMPACT void* ModelMemory(u32 bytes) {
    const u32 required = bytes + sizeof(ModelView) + previewOverhead;
    EnsureModelRoot(modelRootSize);
    if (SpareBanks(modelRoot, 0, required))
        return modelRoot;
    auto* stage = StageHeap();
    const bool town = !managedStage && ShownArea();
    if (SpareBanks(stage, town ? 0x18000 : managedStage == Street ? 0x220000 : 0x200000, required))
        return stage;
    // Leave room for the smallest native wave heap plus its reserve
    // until the first sound request. Continue to prefetch on Old 3DS.
    const u32 reserve = instrumentBacking ? 0x18000 : 0x10000 + 0x20000;
    if (!newConsole && (town || managedStage == titleTown) &&
        SpareBanks(StructureHeap(), town ? reserve : 0x130000, required))
        return StructureHeap();
    return nullptr;
}
OF_COMPACT void PinView(Displayed& display) {
    if (display.visual)
        display.visual->resource->pinned = true;
}

// As in ACCF, reclaim only unused resources. Protect a ready model
// awaiting its first attachment as well as every in-range dependent.
// An urgent actor request cannot spend another placement's only draw.
OF_COMPACT bool EvictUnused(const u8* area, u32 bytes = 0, void* parent = nullptr) {
    // StreamViews has already pinned every active owner. Only rescan
    // placements for pending attachments if there is a possible victim.
    bool candidate = false;
    for (auto* v : generalOwners)
        if (v && !v->stopping && v->lightingChecked && v->priority == outside) {
            candidate = true;
            break;
        }
    if (!candidate)
        return false;
    // Use the next tile of travel. The title and an invalidated player
    // cache use the field camera instead. No scoring on ordinary frames.
    const auto* rect = reinterpret_cast<const int*>(area);
    const u32 tile = managedStage == titleTown ? 0 : cache.lastView;
    const int x = tile ? int(tile >> 16) + travel.dx : (rect[0] + rect[2] + 1) / 2;
    const int z = tile ? int((tile >> 8) & 255) + travel.dz : (rect[1] + rect[3] + 1) / 2;
    for (auto& display : displays) {
        if (display.removed || Loose(display.placed) || display.previewRejected)
            continue;
        // On return, prefer the edge LOD if both details are cached.
        // LookupView still matches the full item, flags and power.
        auto* v = LookupView(display, display.rank == outside);
        if (!v || !v->priority)
            continue;
        if (display.rank != outside && (!display.actor || display.handoff || Distant(display))) {
            v->priority = 0;
            continue;
        }
        // A shared key inherits its nearest placement. Zero is pinned,
        // outside is an obsolete variant or an unneeded second detail.
        const int dx = display.placed.x - x, dz = display.placed.z - z;
        const unsigned distance = 1 + dx * dx + dz * dz;
        if (distance < v->priority)
            v->priority = distance;
    }
    ModelView* victim = nullptr;
    u32 best = 0;
    for (auto* v : generalOwners) {
        if (!v || v->stopping || !v->lightingChecked || !v->priority ||
            (parent && v->parent != parent))
            continue;
        // Preserve recent returns first. Prefer a single sufficient child
        // heap, then redundant or distant keys. Size is a hint only.
        // Native allocation rechecks contiguous space after teardown.
        const u32 score = (u32(v->idle >= retention) << 31) | (u32(v->heapSize >= bytes) << 30) |
                          (u32(v->priority) << 8) | v->idle;
        if (score > best) {
            best = score;
            victim = v;
        }
    }
    if (!victim)
        return false;
    HideView(*victim);
    ++streamStats.evictions;
    return true;
}
// Keep the existing async load budget for unknown files. The file
// starts at a 128-byte boundary, so a reload at a different heap base
// can shift the archive and everything after it by at most 127 bytes.
constexpr u32 gyroidWorkspace = 0xb000;
OF_COMPACT u32 InitialModelBytes(const char* name) {
    return of_std::memcmp(name, "int_hnw_", 8) == 0 ? gyroidWorkspace : previewWorkspace;
}
OF_COMPACT bool NeedsPreview(const Displayed& display) {
    return display.handoff ||
           (!display.actor &&
            (display.rank < 4096 || (display.rank >= modelOnly && display.rank != outside)));
}
OF_COMPACT bool StartResource(Displayed& display, bool demand, bool urgent = false) {
    const auto* name = PreviewName(display.placed.item);
    const auto* area = ShownArea();
    if (!name || !area)
        return false;
    auto* field = const_cast<u8*>(area) - 0x354c;
    if (field[14] != 1 || field[15])
        return false;
    auto* lighting = At<u8* (*)()>(itemLighting)();
    if (!lighting || !*reinterpret_cast<const u32*>(lighting + 8))
        return false;
    const auto len = of_std::strlen(name);
    if (len > sizeof(ModelView::path) - 18)
        return false;
    // Spawn can satisfy a preview request selected earlier in this tick.
    // A redundant backup or a speculative load cannot force an eviction.
    demand = demand && NeedsPreview(display);
    if (**reinterpret_cast<const u32* const*>(sites[generalArgs] - 4) == ~0u)
        return demand && EvictUnused(area); // native tag pressure
    const u32 initial = InitialModelBytes(name);
    u32 bytes = initial;
    bool low = PreviewLow(display);
    auto& hint = previewSizes[ResourceIndex(display.placed.item)];
    const bool measured = hint.words && hint.key == display.placed.item &&
                          hint.power == display.power && hint.low == low;
    if (measured)
        bytes = of_std::min(bytes, 4u * hint.words + 128u);
    auto* parent = ModelMemory(bytes);
    // On a tight heap, try one compact gyroid before evicting a visible
    // model. The USA files top out at 0x4280. The captured native model
    // and animation allocations used up to 0x13d4 beyond the file. Allow
    // for a different 128-byte alignment, then round the workspace up.
    if (!parent && demand && initial == gyroidWorkspace && !display.retryWide) {
        // The compact workspace holds the original archive plus binding
        // overhead. Only lower detail beyond the actor retention band.
        if (!low && (display.rank & 4095) > warmScore) {
            display.pressureLod = low = true;
            if (LookupView(display))
                return true;
        }
        constexpr u32 compact = (0x4280 + 0x13d4 + 127 + 127) & ~127u;
        if (bytes > compact) {
            bytes = compact;
            parent = ModelMemory(bytes);
        }
    }
    // During an explicit bank handoff, the outgoing AcFtr already has
    // this archive bound. LoadItemResource stores the allocator and file
    // at +2a8/+2ac. Use its occupied bytes plus the loader's alignment
    // only as a first sizing hint. The preview still owns its own heap.
    if (!parent && urgent && !display.retryWide && initial != gyroidWorkspace) {
        auto* heap = *reinterpret_cast<u8**>(display.actor + 0x2a8);
        auto* raw = *reinterpret_cast<u8**>(display.actor + 0x2ac);
        if (heap && u32(raw) - u32(heap) < 0x17700 &&
            raw == *reinterpret_cast<u8**>(display.actor + 0x1c4) &&
            *reinterpret_cast<u32*>(heap + 0x20) == 0x17700 && heap[0x50] == 1) {
            const auto spare = At<u32 (*)(void*, int)>(maxHeapAllocation)(heap, 128);
            bytes = of_std::min(bytes, 0x17700u - spare + 128);
            parent = ModelMemory(bytes);
        }
    }
    // Visible pieces displaced by a closer request can reclaim the
    // same heap after teardown. Keep preloads off the town reserve.
    if (!parent && demand) {
        const bool exact = measured && !low && !display.retryWide && initial == gyroidWorkspace &&
                           bytes == 4u * hint.words + 128u;
        parent = TownFallbackHeap(bytes + sizeof(ModelView), false, exact ? &bytes : nullptr);
    }
    if (!parent)
        return demand && EvictUnused(area, bytes);
    auto* memory = At<void* (*)(void*, u32, int)>(expAllocate)(parent, sizeof(ModelView), 8);
    if (!memory)
        return demand && EvictUnused(area, sizeof(ModelView), parent);
    auto& modelView = *new (memory) ModelView{};
    modelView.parent = parent;
    modelView.heapSize = bytes;
    modelView.key = display.placed.item;
    modelView.power = display.power;
    modelView.low = low;
    modelView.first.resource = &modelView;
    // Reinstate the hint only after a successful native bind. A failed
    // measured load gets the original workspace on its next attempt.
    if (measured)
        hint.words = 0;
    // If the native read or bind fails, the next attempt may use the
    // original workspace. Only a completed attachment clears the retry.
    if ((initial == gyroidWorkspace || urgent) && bytes < initial)
        display.retryWide = true;
    auto& head = ResourceBucket(modelView.key);
    modelView.next = head;
    head = &modelView;
    of_std::memcpy(modelView.path, "Item/Model/", 11);
    of_std::memcpy(modelView.path + 11, name, len);
    of_std::memcpy(modelView.path + 11 + len, ".bcres", 7);
    u32 args[5];
    At<void (*)(u32*, void*, const char*, void*, u32)>(generalArgs)(args, parent, modelView.path,
                                                                    lighting, 0);
    if (args[2] >= previewTags || generalOwners[args[2]]) {
        ReleaseView(modelView);
        return false;
    }
    generalOwners[args[2]] = &modelView;
    Center pos;
    ModelCenter(pos, display.placed);
    const Angles angle{0, s16(display.placed.rotation << 14), 0};
    auto* globals = *reinterpret_cast<u32**>(sites[generalCreate] + 0x3c);
    u32 saved[3];
    of_std::memcpy(saved, globals, sizeof(saved));
    creatingView = &modelView;
    auto* proc = At<u8* (*)(void*, u32*, const Center*, const Angles*)>(generalCreate)(
        field, args, &pos, &angle);
    of_std::memcpy(globals, saved, sizeof(saved));
    if (!creatingView)
        return false; // synchronous native teardown
    creatingView = nullptr;
    if (!proc) {
        if (!modelView.proc)
            ReleaseView(modelView);
        else
            modelView.stopping = true;
        return false;
    }
    modelView.proc = proc;
    proc[486] = 0;
    ++streamStats.requests;
    return true;
}
// The native loader needs workspace until the archive, materials, GPU
// data and optional animation are bound. Return only its free tail.
// ExpHeap::adjust does not relocate the live model or any inner heap.
OF_COMPACT u32 TrimPreview(u8* heap, u32 bytes, void* parent) {
    if (!heap || *reinterpret_cast<u32*>(heap + 0x20) != bytes ||
        *reinterpret_cast<void**>(heap + 0x24) != parent)
        return bytes;
    const auto* vt = *reinterpret_cast<const u32* const*>(heap);
    if (vt[6] != sites[expAllocate] || vt[7] != sites[expFree] || heap[0x50] != 1)
        return bytes;
    return reinterpret_cast<u32 (*)(void*)>(vt[5])(heap);
}

OF_COMPACT Visual* CopyPreview(ModelView& modelView, const Displayed& display) {
    auto* raw = *reinterpret_cast<u8**>(modelView.proc + 36);
    auto* resource = ModelData(raw);
    if (!resource)
        return nullptr;
    // The primary includes the archive and its allocation header.
    // Replace that block with the copy descriptor and allow for a
    // different base within the archive's native 128-byte alignment.
    const u32 bytes =
        modelView.heapSize - *reinterpret_cast<u32*>(raw + 12) + sizeof(PreviewCopy) + 128;
    auto* parent = ModelMemory(bytes);
    if (!parent && NeedsPreview(display))
        parent = TownFallbackHeap(bytes, false);
    if (!parent)
        return nullptr;
    const auto& original = *reinterpret_cast<const PreviewAllocator*>(modelView.proc + 20);
    PreviewAllocator alloc{original.methods, nullptr};
    if (!tvAllocator(&alloc, bytes, parent, original.heap + 16, 1, false))
        return nullptr;
    auto* mem = At<void* (*)(void*, u32, int)>(expAllocate)(alloc.heap, sizeof(PreviewCopy), 4);
    if (mem) {
        auto* copy = new (mem) PreviewCopy{};
        copy->allocator = alloc;
        At<void (*)(void*)>(initModel)(copy->model);
        if (At<bool (*)(void*, void*, void*, void*, u32, bool, int)>(createModel)(
                copy->model, resource, &copy->allocator, &copy->allocator, 0, true, 1) &&
            copy->model[1]) {
            TrimPreview(alloc.heap, bytes, parent);
            return copy;
        }
    }
    FreeCopyHeap(alloc.heap);
    return nullptr;
}
OF_COMPACT bool AttachView(ModelView& modelView, Displayed& d) {
    auto* i = &modelView.first;
    while (i && i->owner)
        i = i->next;
    if (!i) {
        i = CopyPreview(modelView, d);
        if (!i)
            return false;
        i->resource = &modelView;
        i->next = modelView.first.next;
        modelView.first.next = i;
    }
    if (ReadyView(d))
        Snapshot(*i, Node(*d.visual));
    Detach(d);
    i->placed = i->drawn = i->actorSubmitted = false;
    i->owner = &d;
    d.visual = i;
    d.retryWide = false;
    // A model attachment cannot consume the native display event.
    // Spawn consumes it once, or leaving the area expires it.
    modelView.idle = 0;
    ++streamStats.hits;
    return true;
}
// Prewarm unseen keys only while there is spare memory. A speculative
// load may never evict an active, pending or warm placement.
OF_COMPACT void StreamViews(const PreviewQueue& queue, Displayed* preload = nullptr) {
    bool draining = false;
    unsigned pending = 0;
    for (auto head : resources)
        for (auto* v = head; v; v = v->next) {
            if (v->stopping) {
                draining = true;
                continue;
            }
            if (v->proc[15]) {
                v->stopping = draining = true;
                continue;
            }
            if (!v->lightingChecked) {
                if (v->proc[14] != 1) {
                    ++pending;
                    continue;
                }
                const bool bound = *reinterpret_cast<u32*>(v->proc + 296) != 0;
                if (!bound || !LightingReady(*v)) {
                    if (bound || v->heapSize == InitialModelBytes(v->path + 11))
                        for (auto& d : displays)
                            if (LookupView(d) == v)
                                d.previewRejected = true;
                    HideView(*v);
                    draining = true;
                    continue;
                }
                v->heapSize =
                    TrimPreview(*reinterpret_cast<u8**>(v->proc + 24), v->heapSize, v->parent);
                // The loader reads the complete source file before shrinking
                // its private copy. A reload still needs the original space.
                const auto loadBytes = v->heapSize + v->reclaimed;
                previewSizes[ResourceIndex(v->key)] = {v->key, v->power, v->low,
                                                       u16(loadBytes / 4)};
                v->lightingChecked = true;
                v->proc[486] = 1;
            }
            v->priority = v->pinned ? 0 : outside;
            v->pinned = false;
            for (auto* visual = &v->first; visual; visual = visual->next)
                if (auto* d = visual->owner) {
                    if (d->removed || d->rank == outside)
                        Detach(*d);
                    else if (!visual->actorSubmitted || !d->actor || d->retiring || d->handoff ||
                             !Live(*d) || d->actor[0x5f8] != 2 || d->rank >= modelOnly)
                        v->priority = 0;
                }
            if (v->priority != outside)
                v->idle = 0;
            else if (v->idle < 255)
                ++v->idle;
        }
    streamStats.pending += pending;
    if (auto* ready = queue.ready) {
        auto* v = LookupView(*ready);
        if (v && v->lightingChecked) {
            if (AttachView(*v, *ready))
                v->priority = 0; // protect this frame's handoff
            else
                ready->previewRetry = retryTicks;
        }
    }
    // Stop requests are asynchronous. Never evict another model while
    // waiting for native teardown to return the previous allocation.
    if (draining || pending >= 2)
        return;
    if (!queue.load) {
        if (preload && !LookupView(*preload) && !StartResource(*preload, false))
            preload->previewRetry = retryTicks;
        return;
    }
    auto& d = *queue.load;
    // Spawn may have filled the same request since the selection pass.
    if (d.actor && !d.handoff && !Distant(d))
        return;
    ++streamStats.misses;
    if (!StartResource(d, true, queue.urgent == &d)) {
        d.previewRetry = retryTicks;
        // Suppress duplicate requests for a failed key for this cooldown.
        for (auto& peer : displays)
            if (peer.placed.item == d.placed.item && peer.power == d.power &&
                PreviewLow(peer) == PreviewLow(d) && !ReadyView(peer))
                peer.previewRetry = retryTicks;
    }
}
