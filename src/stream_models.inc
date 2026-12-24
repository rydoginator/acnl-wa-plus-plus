// Private GeneralObj resource. Never edit a game actor's graphics file.
// CGFX pointers are offsets relative to the pointer field itself.
u8* Relative(u8* field) {
    const auto rel = *reinterpret_cast<s32*>(field);
    return rel ? field + rel : nullptr;
}
u8* ModelData(u8* raw) {
    auto* dict = Relative(raw + 32);
    return dict ? Relative(dict + 40) : nullptr;
}
// The file is still private and unbound here. Keep DATA (materials,
// animation, mesh order and transforms) in place and compact only IMAG.
// A vertex with a rigid palette index is in that bone's local frame.
// Only corners in the same cell AND frame can collapse together.
// Match the native U8 palette and signed byte position layout. One
// quantization per vertex, even when many triangles share the corner.
struct LodCorner {
    s8 xyz[3];
    u8 bone;
};
constexpr float lodCell = 4.f;
bool SnapCorner(LodCorner& out, const u8* src) {
    const auto* v = reinterpret_cast<const float*>(src);
    for (unsigned axis = 0; axis < 3; ++axis) {
        const float value = v[axis] * (1.f / lodCell);
        if (!(value >= -128.f && value <= 127.f))
            return false;
        out.xyz[axis] = s8(of_std::lround(value));
    }
    return true;
}
OF_COMPACT bool Collapsed(const LodCorner& a, const LodCorner& b, const LodCorner& c) {
    if (!of_std::memcmp(&a, &b, 4) || !of_std::memcmp(&b, &c, 4) || !of_std::memcmp(&a, &c, 4))
        return true;
    // Rigid joints can separate in animation. Only eliminate collinear
    // points if all three share their local coordinate system.
    // Think of a cabinet door. It can line up with the frame until somebody opens it.
    if (a.bone != b.bone || b.bone != c.bone)
        return false;
    int x = b.xyz[0] - a.xyz[0], y = b.xyz[1] - a.xyz[1], z = b.xyz[2] - a.xyz[2];
    int u = c.xyz[0] - a.xyz[0], v = c.xyz[1] - a.xyz[1], w = c.xyz[2] - a.xyz[2];
    return x * v == y * u && y * w == z * v && z * u == x * w;
}
void ExpandCorner(u8* out, const LodCorner& c) {
    auto* pos = reinterpret_cast<float*>(out);
    for (unsigned i = 0; i < 3; ++i)
        pos[i] = lodCell * c.xyz[i];
}
OF_COMPACT u32 ReadIndex(u8* p, unsigned width) {
    return width == 1 ? *p : *reinterpret_cast<u16*>(p);
}
// All runs are word-aligned and move toward the beginning. A forward
// copy handles overlapping source and destination, including padding.
OF_COMPACT u8* PackRun(u8* out, u8* src, u32 size) {
    const u32 n = (size + 3) & ~3u;
    if (out != src)
        for (u32 i = 0; i < n; i += 4)
            *reinterpret_cast<u32*>(out + i) = *reinterpret_cast<u32*>(src + i);
    return out + n;
}
// Native compact interleave (e.g. int_hnw_bachinL) is UV float2,
// signed byte XYZ, signed byte normal, optional joint, then padding.
// Keep the slot order synchronized with the descriptors before binding.
struct LodChannels {
    u32 *pos, *uv, *normal, *joint;
    OF_COMPACT bool CanPack(const u32* vb) const {
        if (*vb != 0x40000002 || !uv || *pos != 0x40000001 || *uv != *pos || uv == pos ||
            uv[1] != 4 || uv[9] != 0x1406 || uv[10] != 2 || uv[11] != 0x3f800000 || uv[12] != 12)
            return false;
        if (!normal)
            return !joint && vb[10] == 2 && vb[9] == 20;
        return vb[9] == 24 && vb[10] == (joint ? 4u : 3u) && *normal == *pos && normal[1] == 1 &&
               normal[9] == 0x1400 && normal[10] == 3 && normal[12] == 20 &&
               (!joint || *joint == *pos);
    }
    OF_COMPACT void Pack() const {
        pos[1] = 4;
        pos[10] = 2;
        uv[1] = 0;
        uv[9] = 0x1400;
        uv[10] = 3;
        uv[11] = __builtin_bit_cast(u32, lodCell);
        uv[12] = 8;
        if (normal)
            normal[12] = 11;
        if (joint)
            joint[12] = 14;
    }
};
OF_COMPACT u32 ReduceShape(u32* idx, u32* vb, void* heap, u32 bones, const LodChannels& channels,
                           u16& packedVertices) {
    auto* data = Relative(reinterpret_cast<u8*>(vb + 6));
    auto* indices = Relative(reinterpret_cast<u8*>(idx + 3));
    const u32 stride = vb[9], size = idx[2], width = idx[0] == 0x1401 ? 1 : 2;
    if (stride < 12 || (stride & 3) || vb[5] % stride || !size || size % (3 * width))
        return 0;
    const u32 count = vb[5] / stride;
    for (u32 i = 0; i < size; i += width)
        if (ReadIndex(indices + i, width) >= count)
            return 0;
    auto* corners = static_cast<LodCorner*>(At<void* (*)(void*, u32, int)>(expAllocate)(
        heap, (sizeof(LodCorner) + sizeof(u16)) * count, 4));
    if (!corners)
        return 0;
    auto* map = reinterpret_cast<u16*>(corners + count);
    auto release = At<void (*)(void*, void*)>(expFree);
    for (u32 i = 0; i < count; ++i) {
        const auto* vertex = data + i * stride;
        corners[i].bone = bones ? vertex[stride - 1] : 0;
        if ((bones && corners[i].bone >= bones) || !SnapCorner(corners[i], vertex)) {
            release(heap, corners);
            return 0;
        }
        map[i] = 0;
    }
    u32 keep = 0;
    for (u32 i = 0; i < size; i += 3 * width) {
        const auto a = ReadIndex(indices + i, width), b = ReadIndex(indices + i + width, width),
                   c = ReadIndex(indices + i + 2 * width, width);
        if (Collapsed(corners[a], corners[b], corners[c]))
            continue;
        map[a] = map[b] = map[c] = 1;
        if (i != keep)
            of_std::memcpy(indices + keep, indices + i, 3 * width);
        keep += 3 * width;
    }
    // If the entire shape would vanish keep its original mesh. Never
    // weld UV seams, normals or different joints at coincident positions.
    const bool pack = channels.CanPack(vb);
    if (keep && (pack || keep < size)) {
        const u32 step = pack ? stride - 8 : stride;
        u32 used = 0;
        for (u32 n = 0; n < count; ++n)
            if (map[n]) {
                auto* out = data + used * step;
                auto* src = data + n * stride;
                if (pack) {
                    // Copy in source order. All reads precede any overlapping write.
                    PackRun(out, src + 12, 8);
                    of_std::memcpy(out + 8, corners[n].xyz, 3);
                    out[step - 1] = 0;
                    if (channels.normal) {
                        out[14] = 0;
                        of_std::memcpy(out + 11, src + 20, bones ? 4 : 3);
                    }
                } else {
                    PackRun(out, src, stride);
                    ExpandCorner(out, corners[n]);
                }
                map[n] = used++;
            }
        for (u32 i = 0; i < keep; i += width) {
            auto* p = indices + i;
            const auto id = map[ReadIndex(p, width)];
            if (width == 1)
                *p = id;
            else
                *reinterpret_cast<u16*>(p) = id;
        }
        if (pack) {
            channels.Pack();
            packedVertices += used;
        }
        idx[2] = keep;
        vb[9] = step;
        vb[5] = used * step;
    }
    release(heap, corners);
    return (size - idx[2]) / (3 * width);
}
struct LodFile {
    u8* raw;
    u32 dataEnd;
    // Descriptor offsets are relative to the offset word itself.
    OF_COMPACT u32* Link(u32* field, u32 bytes) const {
        u32 pos = u32(reinterpret_cast<u8*>(field) - raw) + *field;
        if (!*field || (pos & 3) || pos > dataEnd || bytes > dataEnd - pos)
            return nullptr;
        return reinterpret_cast<u32*>(raw + pos);
    }
    OF_COMPACT u32* Element(u32* array, u32 n, u32 bytes) const {
        if (n >= *array || *array > dataEnd / 4)
            return nullptr;
        auto* list = Link(array + 1, *array * 4);
        return list ? Link(list + n, bytes) : nullptr;
    }
    // Validate all spans before the first write. Any unfamiliar stream,
    // external texture, alias or gap retains the native file layout.
    OF_COMPACT u32 Pack(ModelView& view, void* heap, bool commit) const {
        auto* file = reinterpret_cast<u32*>(raw);
        auto* dict = Link(file + 8, 44);
        auto* model = dict ? Link(dict + 10, 204) : nullptr;
        if (!model || !model[49] || file[9] > dataEnd / 16)
            return 0;
        auto* textures = Link(file + 10, 28 + 16 * file[9]);
        if (!textures)
            return 0;
        auto* src = raw + dataEnd + 8;
        auto* out = src;
        auto* end = raw + file[3];
        for (u32 j = 0; j < model[49]; ++j) {
            auto* shape = Element(model + 49, j, 64);
            if (!shape || *shape != 0x10000001 || shape[11] != 1)
                return 0;
            auto* set = Element(shape + 11, 0, 20);
            if (!set || set[3] != 1)
                return 0;
            auto* prim = Element(set + 3, 0, 24);
            if (!prim || prim[0] != 1 || prim[4])
                return 0;
            auto* idx = Element(prim, 0, 40);
            auto* vb = Element(shape + 14, 0, 48);
            if (!idx || !vb || vb[2] != 2 || vb[3] || idx[6])
                return 0;
            for (u32 k = 1; k < shape[14]; ++k) {
                auto* fixed = Element(shape + 14, k, 4);
                if (!fixed || *fixed != 0x80000000)
                    return 0;
            }
            auto* indices = reinterpret_cast<u8*>(idx + 3);
            auto* data = reinterpret_cast<u8*>(vb + 6);
            if (Relative(indices) != src || idx[2] > u32(end - src))
                return 0;
            src += (idx[2] + 3) & ~3u;
            if (Relative(data) != src || (vb[5] & 3) || vb[5] > u32(end - src))
                return 0;
            src += vb[5];
            if (!commit)
                continue;
            auto* attr = Element(vb + 10, 0, 52);
            // CGFX rigid skinning uses one unscaled U8 palette index,
            // last in the interleaved record. Leave weighted meshes alone.
            auto* joint = set[2] == 1 ? Element(vb + 10, vb[10] - 1, 52) : nullptr;
            const bool rigid = joint && *set && vb[9] >= 16 && joint[1] == 7 &&
                               joint[9] == 0x1401 && joint[10] == 1 && joint[11] == 0x3f800000 &&
                               joint[12] + 1 == vb[9];
            if (((!set[2] && *set <= 1) || rigid) && (idx[0] == 0x1401 || idx[0] == 0x1403) &&
                idx[1] == 0x100 && attr && !attr[1] && attr[9] == 0x1406 && attr[10] == 3 &&
                attr[11] == 0x3f800000 && !attr[12])
                view.reduced +=
                    ReduceShape(idx, vb, heap, rigid ? *set : 0,
                                {attr, Element(vb + 10, 1, 52), Element(vb + 10, 2, 52), joint},
                                view.packedVertices);
            auto* from = Relative(indices);
            idx[3] = out - indices;
            out = PackRun(out, from, idx[2]);
            from = Relative(data);
            vb[6] = out - data;
            out = PackRun(out, from, vb[5]);
        }
        const u32 start = (u32(src - raw) + 127) & ~127u;
        const u32 saved = start - ((u32(out - raw) + 127) & ~127u);
        u32 pos = start;
        for (u32 j = 0; j < file[9]; ++j) {
            auto* tex = Link(textures + 10 + j * 4, 76);
            if (!tex || tex[0] != 0x20000011 || pos > file[3] || tex[17] > file[3] - pos ||
                Relative(reinterpret_cast<u8*>(tex + 18)) != raw + pos)
                return 0;
            pos = (pos + tex[17] + 127) & ~127u;
            if (commit)
                tex[18] -= saved;
        }
        if (pos != file[3])
            return 0;
        if (!commit)
            return 1;
        if (saved)
            PackRun(raw + start - saved, raw + start, file[3] - start);
        return saved;
    }
};
OF_COMPACT void Simplify(u8* loader, ModelView& view) {
    auto* fields = reinterpret_cast<u32*>(loader);
    auto* file = reinterpret_cast<u32*>(fields[2]);
    auto* heap = reinterpret_cast<u8*>(fields[58]);
    if (!file || fields[1] != fields[2] || fields[59] != fields[2] || !heap ||
        heap != *reinterpret_cast<u8**>(view.proc + 24) || *file != 0x58464743 ||
        file[3] != fields[60] || file[3] < 0x80 || file[3] > view.heapSize || (file[3] & 127) ||
        file[4] != 2 || file[5] != 0x41544144 || file[6] > file[3] - 28 || file[7] != 1)
        return;
    auto* vt = *reinterpret_cast<const u32* const*>(heap);
    if (vt[6] != sites[expAllocate] || vt[7] != sites[expFree] || heap[0x50] != 1)
        return;
    LodFile layout{reinterpret_cast<u8*>(file), 20 + file[6]};
    if ((layout.dataEnd + 8) & 127)
        return;
    auto* img = file + layout.dataEnd / 4;
    if (*img != 0x47414d49 || img[1] != file[3] - layout.dataEnd || !layout.Pack(view, heap, false))
        return;
    const auto saved = layout.Pack(view, heap, true);
    if (!saved)
        return;
    // Native ExpHeap::tryResizeBack keeps the original file address.
    // Sync the file reader length as well as both CGFX block lengths.
    file[3] -= saved;
    img[1] -= saved;
    fields[60] = file[3];
    if (reinterpret_cast<void* (*)(void*, void*, u32)>(vt[9])(heap, file, file[3]) == file)
        view.reclaimed = saved;
}
void BindPreview(u8* loader, void* alloc, void* lighting, bool shaders) {
    auto* modelView = ResourceFor(loader - 28);
    if (modelView && modelView->low)
        Simplify(loader, *modelView);
    OF_ORIGINAL(previewBind, void, loader, alloc, lighting, shaders);
}
// As in the native allocator finalizer, destroy the child through +10.
// The allocator itself lives inside this child so never write it after.
OF_COMPACT void FreeCopyHeap(u8* heap) {
    auto* table = *reinterpret_cast<const u32* const*>(heap);
    reinterpret_cast<void (*)(void*)>(table[4])(heap);
}
// As with DrawPreview, keep the hook in ARM and the private work in Thumb.
OF_COMPACT __attribute__((noinline)) void EndPreviewImpl(u8* model) {
    if (auto* modelView = ResourceFor(model - 292)) {
        // Copies share the primary's graphics archive. Release each
        // native model and its own heap before closing that archive.
        for (auto* visual = &modelView->first; visual;) {
            auto* next = visual->next;
            if (visual->owner)
                Detach(*visual->owner);
            if (visual != &modelView->first) {
                if (visual->model[1])
                    OF_ORIGINAL(previewEnd, void, visual->model);
                FreeCopyHeap(static_cast<PreviewCopy*>(visual)->allocator.heap);
            }
            visual = next;
        }
        modelView->first.next = nullptr;
        modelView->stopping = true;
    }
    OF_ORIGINAL(previewEnd, void, model);
}
void EndPreview(u8* model) {
    EndPreviewImpl(model);
}
OF_COMPACT bool Live(const Displayed& display) {
    return display.actor && !display.actor[15] && display.actor[14] == 1 &&
           (display.anchored ||
            (display.actor[0x5f8] == 2 && *reinterpret_cast<u32*>(display.actor + 0x1b8)));
}
u8* Node(Visual& visual) {
    return &visual == &visual.resource->first ? visual.resource->proc + 292
                                              : reinterpret_cast<u8*>(visual.model);
}
// Copy values only. Mesh offsets, material objects, animation targets and
// GPU command buffers may all refer into the actor's soon-to-be-freed bank.
OF_COMPACT bool Snapshot(Visual& target, u8* source) {
    auto* from = *reinterpret_cast<u8**>(source + 4);
    auto* to = *reinterpret_cast<u8**>(Node(target) + 4);
    if (!from || !to)
        return false;
    auto* a = *reinterpret_cast<u8**>(from + 8);
    auto* b = *reinterpret_cast<u8**>(to + 8);
    if (!a || !b || of_std::memcmp(a + 180, b + 180, 4) || of_std::memcmp(a + 188, b + 188, 4))
        return false;
    auto* src = *reinterpret_cast<u8**>(from + 0x170);
    auto* dst = *reinterpret_cast<u8**>(to + 0x170);
    const auto count = *reinterpret_cast<u32*>(b + 180);
    if (!src || !dst || src + count * 4 != *reinterpret_cast<u8**>(from + 0x174) ||
        dst + count * 4 != *reinterpret_cast<u8**>(to + 0x174))
        return false;
    for (u32 n = 0; n < count; ++n) {
        auto* mesh = Relative(dst + 4 * n);
        // AcFtr can sort the copies by render layer.
        u32 j = 0;
        while (j < count && of_std::memcmp(mesh + 24, Relative(src + 4 * j) + 24, 8))
            ++j;
        if (j == count)
            return false;
        mesh[36] = At<bool (*)(u8*, u8*)>(meshVisible)(from, Relative(src + 4 * j));
        *reinterpret_cast<s16*>(mesh + 38) = -1;
    }
    if (a != b)
        for (unsigned n = 0; n < *reinterpret_cast<u32*>(b + 188); ++n) {
            auto* in = Relative(Relative(a + 192) + 40 + 16 * n);
            auto* out = Relative(Relative(b + 192) + 40 + 16 * n);
            for (unsigned k = 0; k < 6; ++k) {
                const auto off = 0x74 + 16 * k;
                if (of_std::memcmp(in + off, out + off, 16))
                    At<void (*)(u8*, const u8*, int)>(setModelColor)(out, in + off, k);
            }
        }
    return true;
}
// Both Scene::Enter overloads append the model to the vector at +40
// (allocator, begin, end, capacity). Only skeletal models also enter
// the vector at +56. Checking that subset pins rigid actors forever.
// AcFtr submits before GeneralObj. Inspect only this pass's live range.
OF_COMPACT bool Submitted(const u8* model) {
    auto* scene = *At<const u8* const*>(drawScenes);
    if (!scene || !model)
        return false;
    auto* list = *reinterpret_cast<const u8* const*>(scene + 8);
    if (!list)
        return false;
    const auto* span = reinterpret_cast<const u32*>(list + 44);
    for (auto* p = reinterpret_cast<const u32*>(span[0]); u32(p) < span[1]; ++p)
        if (*p == u32(model))
            return true;
    return false;
}
// Keep the native entry in ARM and the internal loop in Thumb, as for
// BuildStage. Both loaders use the same fixed executable window.
OF_COMPACT __attribute__((noinline)) void DrawPreviewImpl(u8* model, int scene) {
    auto* modelView = ResourceFor(model - 292);
    if (!modelView)
        return OF_ORIGINAL(previewDraw, void, model, scene);
    if (modelView->stopping || !modelView->lightingChecked)
        return;
    for (auto* visual = &modelView->first; visual; visual = visual->next) {
        auto* display = visual->owner;
        visual->drawn = visual->actorSubmitted = false;
        if (!display || display->removed || display->rank == outside)
            continue;
        if (display->actor && Submitted(*reinterpret_cast<u8**>(display->actor + 0x1b8))) {
            visual->actorSubmitted = true;
            continue;
        }
        auto& placement = display->placed;
        auto* node = Node(*visual);
        if (!visual->placed || visual->x != placement.x || visual->z != placement.z ||
            visual->rotation != placement.rotation) {
            ModelCenter(visual->center, placement);
            visual->x = placement.x;
            visual->z = placement.z;
            visual->rotation = placement.rotation;
            visual->placed = true;
        }
        Center world = visual->center;
        const s16 delta = FollowTable(world, *display);
        Matrix34 frame;
        const Angles a{0, s16((placement.rotation << 14) + delta), 0};
        if (Campground(managedStage))
            At<void (*)(Matrix34*, const Center*, u16)>(campMatrix)(&frame, &world, a.y);
        else
            makeOutdoorMatrix(&frame, &world, &a);
        setMatrix(node, &frame);
        At<void (*)(void*)>(updateModel)(node);
        OF_ORIGINAL(previewDraw, void, node, scene);
        visual->drawn = Submitted(*reinterpret_cast<u8**>(node + 4));
    }
}
void DrawPreview(u8* model, int scene) {
    DrawPreviewImpl(model, scene);
}
