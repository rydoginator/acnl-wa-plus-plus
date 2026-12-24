"""Build-time LZ stream for the stock-header Luma image."""
import struct
from pathlib import Path


def encode(data):
    # Shortest parse of the existing literal, near and far token formats.
    # Keep predecessors bounded and prefer recent matches for equal lengths.
    n = len(data)
    prev = [-1] * n
    last = {}
    for i in range(n):
        key = data[i:i + 3]
        prev[i] = last.get(key, -1)
        last[key] = i
    # A longer match here can cost us a better one a byte later. Include the rest of the stream.
    cost = [0] * (n + 1)
    choice = [None] * n
    for i in range(n - 1, -1, -1):
        end = min(n, i + 128)
        j = min(range(i + 1, end + 1), key=lambda k:cost[k] + k)
        best = 1 + j - i + cost[j]
        step = (j - i, 0)
        candidate = prev[i]
        longest = 2
        for _ in range(128):
            if candidate < 0 or i - candidate > 65535:break
            dist = i - candidate
            length = 3
            while length < 66 and i + length < n and data[candidate + length] == data[i + length]:
                length += 1
            for k in range(longest + 1, length + 1):
                total = cost[i + k] + (2 if dist <= 2048 and k <= 10 else 3)
                if total < best:
                    best = total
                    step = (k, dist)
            longest = max(longest, length)
            if longest == 66:break
            candidate = prev[candidate]
        cost[i] = best
        choice[i] = step
    out = bytearray()
    i = 0
    while i < n:
        size, distance = choice[i]
        if not distance:
            out.append(size - 1)
            out.extend(data[i:i + size])
        elif distance <= 2048 and size <= 10:
            out.extend((128 | ((size - 3) << 3) | ((distance - 1) >> 8), (distance - 1) & 255))
        else:
            out.extend(struct.pack('<BH', 192 + size - 3, distance))
        i += size
    return bytes(out)

# Hardware gates reside in the last code page of the mod's allocation.
GATES = 0xb11000
# Only the upper half of this page contains redirects. The lower half
# is ordinary immutable payload text, including the debug descriptor.
FIRST_GATE = GATES + 0x800
DATA = GATES + 4096


def move_gates(rows, header):
    from .ips import branch, pack, BASE, require
    from .ips import emit_header
    page = bytearray(4096)
    records = []

    def put(addr, data):
        i = addr - GATES
        require(FIRST_GATE <= addr and i <= 4096 - len(data), 'Invalid gateway offset')
        page[i:i + len(data)] = data

    for hook in rows:
        site = hook['addr']
        hook['gateway'] = gate = GATES + (hook['gateway'] & 4095)
        if FIRST_GATE <= hook['original'] < DATA:
            hook['original'] = orig = GATES + (hook['original'] & 4095)
            if hook['op'] == 0xe12fff33:
                put(orig, pack(0xe12fff13))
            else:
                put(orig, pack(hook['op']) + branch(orig + 4, site + 4))
        put(gate, branch(gate, hook['original']))
        records.append((site - BASE, branch(site, gate, (hook['op'] >> 24) == 0xeb or hook['op'] == 0xe12fff33)))
    emit_header(rows, header)
    return records, page


def unpack(stream):
    decoded = bytearray()
    pos = 0
    while pos < len(stream):
        tok = stream[pos]
        pos += 1
        if tok < 128:
            decoded += stream[pos:pos + tok + 1]
            pos += tok + 1
            continue
        if tok < 192:
            n = ((tok - 128) >> 3) + 3
            distance = ((tok & 7) << 8) + stream[pos] + 1
            pos += 1
        else:
            n = tok - 192 + 3
            distance = int.from_bytes(stream[pos:pos + 2], 'little')
            pos += 2
        for _ in range(n):
            decoded.append(decoded[-distance])
    return decoded


def make_patch(tools, work, profile, sections, rows, records, page, addresses):
    from .ips import BASE, branch, decode_branch, word, require, apply_test, ips
    from .ips import BOOT_SITE, PBASE, PEND, run, symbols
    from .regions import spans
    layout = profile['layout']
    startup = profile['boot']
    data_start = layout['data'] - BASE
    data_end = layout['end'] - BASE
    raw = bytearray(DATA - PBASE + len(sections[DATA]))
    for addr, blob in sections.items():
        require(addr == DATA or addr + len(blob) <= FIRST_GATE, f'Payload overlaps gates by {addr+len(blob)-FIRST_GATE} bytes')
        raw[addr - PBASE:addr - PBASE + len(blob)] = blob
    raw[FIRST_GATE - PBASE:DATA - PBASE] = page[FIRST_GATE - GATES:]
    stream = encode(bytes(raw))
    require(unpack(stream) == raw, 'LZ round trip')
    # Adjacent runs typically lie a few bytes apart. Encode their delta
    # in a byte, with 255 introducing the original 16-bit long delta.
    # Work backwards so the exact header size is known even for short runs.
    runs = list(spans(profile))
    previous = data_start
    for off, fill, span in runs:
        require(previous <= off and off + span <= data_end and 3 <= span <= 129 + bool(fill), 'Invalid profile span')
        previous = off + span
    # Reserve rare link values for pairs of bytes in three-zero spans.
    capacity = 0
    following = None
    for off, fill, span in reversed(runs):
        if span < 4 or off > data_end - 4:
            continue
        size = span - 2 - bool(fill) - 2 * (following is not None and following - off >= 255)
        if size > 0:
            following = off
            capacity += size
    singles = max(0, len(stream) - capacity)
    fragments = []
    remaining = len(stream)
    for off, fill, span in reversed(runs):
        delta = fragments[-1][0] - off if fragments else 0
        if 240 <= delta <= 252:
            continue
        short = span == 3 and not fill and 4 <= delta <= 16 and remaining >= 2
        if span < 4 and not singles:
            continue
        header = 1 if short else 2 + bool(fill) + 2 * (delta >= 255)
        size = min(remaining, span - header)
        if size <= 0 or off > data_end - 4:
            continue
        require(delta <= 65535, 'Stock data link overflow')
        if span < 4:
            singles = max(0, singles - size)
        fragments.append((off, fill, size))
        tag = size | (128 if fill else 0)
        link = bytes([delta]) if delta < 255 else struct.pack('<BH', 255, delta)
        prefix = bytes([240 + delta - 4]) if short else link + bytes([tag]) + (bytes([fill]) if fill else b'')
        records.append((off, prefix + stream[remaining - size:remaining]))
        remaining -= size
        if not remaining:
            break
    require(not remaining, f'Not enough stock data runs for packed payload ({remaining} bytes over)')
    fragments.reverse()
    check = 0
    for byte in raw:
        check = ((check << 5) ^ (check >> 27) ^ byte) & 0xffffffff
    mod_bytes = (addresses['__payload_bss_end'] - PBASE + 4095) & ~4095
    require(len(sections[DATA]) <= 12288 and DATA + 12288 + len(stream) <= PBASE + mod_bytes <= 0xbfa000, 'Stock mapping bounds')
    require(mod_bytes <= 0x100000 and DATA - PBASE == 0x18000, 'Code and data layout')
    # 64 MiB application budget less native segments, stack, linear heap,
    # NoDevice block and early SDK allocations. Leave at least 32 KiB spare.
    require(mod_bytes <= 0x38000, 'Old 3DS startup allocation exceeds 224 KiB')
    print('Stock IPS boot allocation:', mod_bytes // 1024, 'KiB')
    heap_base = 0x0e000000 - mod_bytes
    require(DATA <= addresses['ofChairAsset'] <= PBASE + len(raw) - 4, 'Chair flag outside initialized data')
    definitions = {
        "mod_bytes": mod_bytes,
        "heap_base": heap_base,
        "image_check": check,
        "heap_chair": heap_base + addresses["ofChairAsset"] - PBASE,
        "first_run": BASE + fragments[0][0],
        "packed_size": len(stream),
        "image_size": len(raw),
        "native_startup": profile["sites"]["startup"],
        "stock_data": layout["data"],
        "stock_end": layout["end"],
        "stock_last": layout["end"] - 4,
        "stock_limit": layout["limit"],
        "stock_init": profile["bootWord"],
        "rw_bytes": (addresses["__payload_bss_end"] - DATA + 4095) & ~4095,
        "payload_entry": PBASE,
        "heap_data": heap_base + DATA - PBASE,
    }
    src = Path(__file__).resolve().parents[1] / 'ips/gameplay/stock.S'
    run(tools.clang, '--target=arm-none-eabi', '-march=armv6k', '-marm', '-c', src, '-o', work / 'boot.o')
    elf = work / 'boot.elf'
    run(tools.lld, '-flavor', 'gnu', '-m', 'armelf', '-Ttext=' + hex(startup), '--entry=bootstrap',
        *[f'--defsym={k}={hex(v)}' for k, v in definitions.items()], work / 'boot.o', '-o', elf)
    run(tools.objcopy, '-O', 'binary', '--only-section=.text', elf, work / 'boot.bin')
    boot = (work / 'boot.bin').read_bytes()
    fold = profile.get('fold')
    if fold:
        from .regions import ADLER_SIZE, FOLD_RX
        entry, twin = fold['entry'], fold['twin']
        require(fold['rx'] in FOLD_RX and FOLD_RX[fold['rx']] == profile['crs'] and
                startup == entry + 4 and BASE <= entry and entry + ADLER_SIZE <= twin and
                twin + ADLER_SIZE <= BASE + layout['text'] and len(boot) <= ADLER_SIZE - 4,
                'Invalid duplicate-function bootstrap slot')
        records.append((entry - BASE, branch(entry, twin)))
    else:
        require(BASE + layout['text'] <= startup and startup + len(boot) <= layout['ro'], 'Stock bootstrap too large')
    # The image checksum in the literal pool can itself start with EF.
    # Audit all instructions up through the terminal branch, excluding data.
    end = symbols(tools.objdump, elf)['chair_option'] - startup
    require(8 <= end < len(boot) and word(boot, end - 4) == 0xeafffffd and
            word(boot, end) == 0x4f464300, 'Unexpected startup code boundary')
    calls = [w & 0xffffff for w, in struct.iter_unpack('<I', boot[:end]) if w >> 24 == 0xef]
    require(calls == [2, 1, 0x92, 0xa0, 2, 0xb3, 0x92, 0x94, 3], 'Unexpected startup service sequence')
    records += [(ptr - BASE, struct.pack('<I', PEND)) for ptr in profile['cro']] + [(BOOT_SITE - BASE, branch(BOOT_SITE, startup, True)), (startup - BASE, boot)]
    patch = ips(records)
    # Only repeated-byte span metadata is needed for the round trip.
    expected = bytearray(data_end)
    for off, fill, span in runs:
        expected[off:off + span] = bytes([fill]) * span
    image = bytearray(apply_test(expected, patch))
    if fold:
        op = word(image, entry - BASE)
        require(op >> 24 == 0xea and decode_branch(entry, op) == twin, 'Bad SDK tail branch')
    for ptr in profile['cro']:
        require(word(image, ptr - BASE) == PEND, 'CRO rebase failed')
    restored = bytearray()
    off = fragments[0][0]
    for _ in fragments:
        nxt = image[off]
        start = off + 1
        if nxt == 255:
            nxt = struct.unpack_from('<H', image, start)[0]
            start += 2
        if 240 <= nxt <= 252:
            nxt, tag = nxt - 240 + 4, 2
        else:
            tag = image[start]
            start += 1
        fill = image[start] if tag & 128 else 0
        start += tag >> 7
        end = start + (tag & 127)
        restored += image[start:end]
        image[off:end] = bytes([fill]) * (end - off)
        off += nxt
    require(not nxt and restored == stream and image[data_start:] == expected[data_start:], 'Data restore failed')
    for hook in rows:
        gate = hook['gateway']
        require(decode_branch(hook['addr'], word(image, hook['addr'] - BASE)) == gate and
                decode_branch(gate, word(raw, gate - PBASE)) == hook['original'], 'Stock hook mismatch')
    print('Stock IPS:', len(stream), 'packed bytes,', len(fragments), 'runs,', len(boot), 'boot bytes')
    flag = struct.pack('<I', 0x4f464300)
    require(boot.count(flag) == 1, 'Missing chair setting')
    return patch, elf, startup - BASE + boot.index(flag)

