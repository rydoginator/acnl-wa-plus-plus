"""Build personal LayeredFS flower meshes from the user's extracted RomFS."""
from pathlib import Path
import struct
import argparse

ROOT = Path(__file__).resolve().parents[1]
MAX_FILE_GROWTH = 0x50000
RESIDENT_GROWTH = 0x15000


class Cgfx:
    def __init__(self, path):
        self.data = bytearray(path.read_bytes())
        if self.data[:4] != b'CGFX' or self.word(12) != len(self.data):
            raise ValueError(f'Unexpected CGFX {path}')
        self.models = self.dictionary(32)
        self.textures = self.dictionary(40)

    def word(self, i):
        return struct.unpack_from('<I', self.data, i)[0]

    def ptr(self, i):
        return i + struct.unpack_from('<i', self.data, i)[0]

    def put(self, i, n):
        struct.pack_into('<I', self.data, i, n & 0xffffffff)

    def link(self, i, target):
        self.put(i, target - i)

    def string(self, i):
        a = self.ptr(i)
        return bytes(self.data[a:self.data.index(0, a)])

    def dictionary(self, i):
        d = self.ptr(i)
        if self.data[d:d + 4] != b'DICT' or self.word(d + 8) != self.word(i - 4):
            raise ValueError('Bad CGFX dictionary')
        return {self.string(j + 8): self.ptr(j + 12) for j in range(d + 28, d + self.word(d + 4), 16)}

    def array(self, i):
        return [self.ptr(self.ptr(i + 4) + j * 4) for j in range(self.word(i))]

    def shape(self, model, material):
        materials = list(self.dictionary(model + 0xc0))
        mesh, = [q for q in self.array(model + 0xb4) if materials[self.word(q + 28)] == material]
        s = self.array(model + 0xc4)[self.word(mesh + 24)]
        sm, = self.array(s + 44)
        face, = self.array(sm + 12)
        desc, = self.array(face)
        v, = [v for v in self.array(s + 56) if self.word(v) == 0x40000002]
        attrs = {self.word(a + 4): a for a in self.array(v + 40)}
        mat = self.dictionary(model + 0xc0)[material]
        # One texture mapper, followed by its TXOB reference and sampler.
        ref = self.data.index(b'TXOB', mat, mat + 0x480) - 4
        if self.word(ref) != 0x20000004 or self.word(v) != 0x40000002:
            raise ValueError('Unsupported material or interleave')
        return s, desc, v, attrs, ref

    def block(self, i):
        a = self.ptr(i)
        return bytes(self.data[a:a + self.word(i - 4)])

    def mesh(self, model, material):
        s, idx, v, attrs, _ = self.shape(model, material)
        stride = self.word(v + 36)
        def read(attr, off):
            a = attrs[attr]
            fmt = {0x1400:'b', 0x1406:'f'}[self.word(a + 36)]
            scale, = struct.unpack_from('<f', self.data, a + 44)
            return tuple(x * scale for x in struct.unpack_from('<' + fmt * self.word(a + 40), self.data, off + self.word(a + 48)))
        pos = []
        verts = []
        for i in range(self.ptr(v + 24), self.ptr(v + 24) + self.word(v + 20), stride):
            pos.append(read(0, i))
            verts.append((read(4, i), read(1, i)))
        # Isolate the exhibit's planting from room coordinates. For a pot
        # model the separate df_m pot stays behind. Ground the cut stems.
        lo = list(map(min, zip(*pos)))
        hi = list(map(max, zip(*pos)))
        mid = [(a + b) * 0.5 for a, b in zip(lo, hi)]
        scale = min(26 / (hi[0] - lo[0]), 26 / (hi[2] - lo[2]), 21 / (hi[1] - lo[1]))
        height = (hi[1] - lo[1]) * scale
        step = max(b - a for a, b in zip(lo, hi)) * scale / 252
        vb = bytearray()
        for p, (uv, normal) in zip(pos, verts):
            xyz = [round((c - o) * scale / step) for c, o in zip(p, mid)]
            nrm = [max(-127, min(127, round(n * 127))) for n in normal]
            vb += struct.pack('<2f6b2x', *uv, *xyz, *nrm)
        kind = self.word(idx)
        indices = self.block(idx + 12)
        fmt = {0x1401:'<B', 0x1403:'<H'}[kind]
        if max(i for i, in struct.iter_unpack(fmt, indices)) >= len(pos):
            raise ValueError('Invalid flower triangle index')
        return step, height, bytes(vb), kind, indices


def write_dictionary(c, d, mapping, field=40):
    # CGFX Patricia nodes use the highest differing bit of zero-padded
    # little-endian keys. Keep the original texture order for index users.
    nodes = [[0xffffffff, 0, 0]]
    keys = [0]
    for name in mapping:
        key = int.from_bytes(name, 'little')
        def child(i):
            return 1 if not i else 1 + ((key >> nodes[i][0]) & 1)
        def walk(limit):
            parent, leaf = 0, nodes[0][1]
            while nodes[parent][0] > nodes[leaf][0] > limit:
                parent, leaf = leaf, nodes[leaf][child(leaf)]
            return parent, leaf
        _, other = walk(-1)
        bit = (key ^ keys[other]).bit_length() - 1
        if bit < 0:
            raise ValueError('Duplicate texture')
        parent, leaf = walk(bit)
        i = len(nodes)
        nodes.append([bit, leaf, leaf])
        keys.append(key)
        nodes[i][child(i)] = i
        nodes[parent][child(parent)] = i
    struct.pack_into('<4sII', c.data, d, b'DICT', 12 + 16 * len(nodes), len(mapping))
    for i, node in enumerate(nodes):
        struct.pack_into('<IHH', c.data, d + 12 + i * 16, *node)
    for i, (name, tex) in enumerate(mapping.items()):
        n = d + 28 + i * 16
        c.link(n + 8, c.ptr(tex + 12))
        c.link(n + 12, tex)
        j = nodes[0][1]
        while True:
            k = nodes[j][1 + ((keys[i + 1] >> nodes[j][0]) & 1)]
            if nodes[k][0] >= nodes[j][0]:
                if k != i + 1 or c.string(n + 8) != name:
                    raise ValueError('Unreachable CGFX texture')
                break
            j = k
    c.put(field - 4, len(mapping))
    c.link(field, d)


def season(c, flowers):
    before = len(c.data)
    image = 20 + c.word(24)
    if c.data[image:image + 4] != b'IMAG' or image + c.word(image + 4) != before:
        raise ValueError('Unexpected CGFX section layout')
    # Insert a larger texture dictionary and texture headers before IMAG.
    # Shift the original GPU payload intact, relocating its typed pointers.
    d = image
    headers = d + 28 + 16 * (len(c.textures) + len(flowers))
    # Preserve the original models and add independent material/mesh
    # records for Put on Ground. Colors of a species share one shape.
    models = headers + 92 * len(flowers)
    clones = models + 28 + 16 * (len(c.models) + len(flowers))
    shape_at = clones + len(flowers) * (0x664 + 20)
    species = sorted({k.split(b'_')[1] for k in flowers})
    delta = (shape_at - d + 0x1cc * len(species) + 127) & ~127
    template = c.models[b'flw_rose_rd']
    template_shape, _, _, _, _ = c.shape(template, b'm_flower')
    if template_shape != template + 0x664 or c.word(template_shape + 64) != 0x188:
        raise ValueError('Unexpected flower mesh layout')
    for m in c.models.values():
        for s in c.array(m + 0xc4):
            for v in c.array(s + 56):
                if c.word(v) == 0x40000002 and c.word(v + 20):
                    c.link(v + 24, c.ptr(v + 24) + delta)
            for sm in c.array(s + 44):
                for face in c.array(sm + 12):
                    for desc in c.array(face):
                        c.link(desc + 12, c.ptr(desc + 12) + delta)
    for q in c.textures.values():
        c.link(q + 72, c.ptr(q + 72) + delta)
    c.data[image:image] = bytes(delta)
    c.put(24, c.word(24) + delta)
    image += delta
    cache = {}
    def append(data, align):
        if data not in cache:
            c.data.extend(bytes(-len(c.data) % align))
            cache[data] = len(c.data)
            c.data.extend(data)
        return cache[data]
    for i, (key, (shape, header, pixels)) in enumerate(flowers.items()):
        # The native direct lookup uses the same name with the first
        # character changed. Keep separate sort keys at runtime as well.
        alias = b'm' + key[1:]
        m = clones + i * (0x664 + 20)
        text = m + 0x664
        c.data[m:text] = c.data[template:template_shape]
        c.data[text:text + len(alias)] = alias
        for offset in (0x10c, 0x124, 0x1a8, 0x4cc, 0x4d8, 0x50c, 0x518, 0x63c, 0x640, 0x658, 0x65c):
            c.link(m + offset, c.ptr(template + offset))
        c.link(m + 12, text)
        c.link(m + 0x188, text)
        c.models[alias] = m
        s = shape_at + 0x1cc * species.index(key.split(b'_')[1])
        c.data[s:s + 0x1cc] = c.data[template_shape:template_shape + 0x1cc]
        c.link(s + 12, c.ptr(template_shape + 12))
        c.link(m + 0xe4, s)
        s, idx, v, a, ref = c.shape(m, b'm_flower')
        if (c.string(ref + 24) != b't_flower' or c.word(v + 36) != 16 or
            [(c.word(a[k] + 36), c.word(a[k] + 48)) for k in (4, 0, 1)] != [(0x1406, 0), (0x1400, 8), (0x1400, 11)]):
            raise ValueError('Unexpected seasonal flower layout')
        t = headers + 92 * i
        c.data[t:t + 92] = header
        c.textures[key] = t
        c.link(t + 12, c.ptr(c.models[key] + 12))
        c.link(t + 72, append(pixels, 128))
        c.link(ref + 24, c.ptr(t + 12))
        c.put(ref + 40, 1)  # native non-mipmapped sampler
        step, height, vb, kind, ib = shape
        struct.pack_into('<3f', c.data, s + 32, 0, height / 2, 0)
        struct.pack_into('<15f', c.data, c.ptr(s + 28) + 4, 0, height / 2, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 26, height, 26)
        struct.pack_into('<f', c.data, a[0] + 44, step)
        struct.pack_into('<f', c.data, a[1] + 44, 1 / 127)
        c.put(idx, kind)
        for at, data in ((v + 24, vb), (idx + 12, ib)):
            c.put(at - 4, len(data))
            c.link(at, append(data, 16))
    write_dictionary(c, d, c.textures)
    write_dictionary(c, models, c.models, 32)
    c.data.extend(bytes(-len(c.data) % 128))
    c.put(12, len(c.data))
    c.put(image + 4, len(c.data) - image)
    if delta > RESIDENT_GROWTH:
        raise ValueError(f"Seasonal DATA growth exceeds the field heap allowance: {delta}")
    if len(c.data) - before > MAX_FILE_GROWTH:
        raise ValueError(f'Unexpected seasonal file growth: {len(c.data)-before}')
    return c.data


def build(root, out):
    def asset(path):
        for base in ('1.5', 'Base'):
            p = root / base / 'romfs' / path
            if p.is_file():
                return Cgfx(p)
        raise FileNotFoundError(path)
    museum = asset('Bg/Indoor/Models/idr_museum_insect_0.bcres')
    flowers, shapes = {}, {}
    for key in asset('Fg/Bcres/Season00.bcres').models:
        if not key.startswith(b'flw_') or key.endswith(b'_x'):
            continue
        item = asset('Item/Model/' + key.decode() + '.bcres')
        species = key.split(b'_')[1]
        if species not in shapes:
            exhibit = b'flw_' + species + b'_rd_m_flower'
            room = museum.models[b'idr_museum_insect_0']
            if exhibit in museum.dictionary(room + 0xc0):
                shapes[species] = museum.mesh(room, exhibit)
            else:
                shapes[species] = item.mesh(item.models[key], b'm_flower')
        ref = item.shape(item.models[key], b'm_flower')[-1]
        t = item.textures[item.string(ref + 24)]
        if item.word(t + 40) != 1 or item.word(t + 52) != 13 or item.word(t + 16):
            raise ValueError(f'Unexpected flower texture {key}')
        flowers[key] = shapes[species], item.data[t:t + 92], item.block(t + 72)
    # One shared extension. Native seasonal bytes stay in RomFS. Each table
    # describes only changed words after inserting the new DATA and IMAG.
    shared = None
    tables = {}
    for n in range(23):
        c = asset(f'Fg/Bcres/Season{n:02}.bcres')
        original = bytes(c.data)
        image = c.word(24) + 20
        expanded = season(c, flowers)
        end = len(original) + 0x14e80
        if image != 0x4ef78 or c.word(24) + 20 != 0x63df8 or len(expanded) != end + 0x39d80:
            raise ValueError('Unsupported seasonal layout')
        # The meshes and textures are the same all year. Keep one copy and fix up where they land.
        if shared is None:
            shared = expanded[image:0x63df8] + expanded[end:]
        draft = original[:image] + shared[:0x14e80] + original[image:] + shared[0x14e80:]
        edits = bytearray()
        for index, (a, b) in enumerate(zip(struct.iter_unpack('<I',draft), struct.iter_unpack('<I',expanded))):
            if a != b:
                edits += struct.pack('<II',index,b[0])
        # Two seasons can ship the same file. One set of edits covers both.
        key = checksum(original)
        if tables.setdefault(key, edits) != edits:
            raise ValueError('Season signature collision')
    result = bytearray(b'OFP1') + struct.pack('<I',len(tables)) + shared
    for key, edits in tables.items():
        result += struct.pack('<II',key,len(edits)//8) + edits
    out.mkdir(parents=True, exist_ok=True)
    (out / 'Flowers.bin').write_bytes(result)
    print('Flowers.bin',len(result),hex(checksum(result)))


def checksum(data):
    value = 0
    for (word,) in struct.iter_unpack('<I',data):
        value = (((value << 5) | (value >> 27)) ^ word) & 0xffffffff
    return value


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('root', type=Path, help='Folder containing Base and 1.5')
    args = ap.parse_args()
    build(args.root, ROOT / 'build/private-flowers/settings/romfs/Fg/Bcres')
