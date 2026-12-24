"""ARM branch encoding and strict IPS record handling."""

import struct
import subprocess

BASE = 0x100000
BOOT_SITE = BASE + 4
PBASE = 0xAFA000
PEND = 0xBFA000


def require(condition, message):
    if not condition:
        raise ValueError(message)


def word(data, off):
    return struct.unpack_from('<I', data, off)[0]


def pack(value):
    return struct.pack('<I', value)


def branch(site, target, link=False):
    delta = target - site - 8
    require(delta % 4 == 0 and - (1 << 25) <= delta < (1 << 25), 'ARM branch out of range/alignment')
    return pack((0xEB000000 if link else 0xEA000000) | ((delta >> 2) & 0xFFFFFF))


def decode_branch(site, instruction):
    require((instruction & 0x0E000000) == 0x0A000000 and instruction >> 28 != 15, 'Not an ARM B/BL')
    offset = (instruction & 0xFFFFFF) << 2
    if offset & (1 << 25):
        offset -= 1 << 26
    return site + 8 + offset


def ips(records):
    out = bytearray(b'PATCH')
    end = 0
    # The loader reads 45 4F 46 as EOF if it shows up where the next offset should be.
    for off, data in sorted(records):
        require(0 <= off < 0x1000000 and off != 0x454F46 and 0 < len(data) <= 65535, 'Invalid IPS record')
        require(off >= end, 'Overlapping IPS records')
        out += off.to_bytes(3, 'big') + len(data).to_bytes(2, 'big') + data
        end = off + len(data)
    return bytes(out + b'EOF')


def apply_test(code, patch):
    """Strict independent parser for the ordinary IPS records emitted here."""
    require(patch.startswith(b'PATCH'), 'Missing IPS header')
    result = bytearray(code)
    pos = 5
    while patch[pos:pos + 3] != b'EOF':
        require(pos + 5 <= len(patch), 'Truncated IPS')
        off = int.from_bytes(patch[pos:pos + 3], 'big')
        size = int.from_bytes(patch[pos + 3:pos + 5], 'big')
        pos += 5
        require(size > 0 and pos + size <= len(patch) and off + size <= len(result), 'Unexpected IPS record')
        result[off:off + size] = patch[pos:pos + size]
        pos += size
    require(pos + 3 == len(patch), 'Unexpected IPS trailer')
    return bytes(result)


def run(*args):
    return subprocess.run([str(a) for a in args], check=True, stdout=subprocess.PIPE, text=True).stdout


def symbols(objdump, elf):
    out = {}
    for line in run(objdump, '-t', elf).splitlines():
        fields = line.split()
        if len(fields) >= 5 and len(fields[0]) == 8:
            try:
                out[fields[-1]] = int(fields[0], 16)
            except ValueError:
                pass
    return out


def emit_header(rows, path):
    # Keep the original function addresses independent of the callback gateways.
    lines = [
        "// Generated from the selected executable profile.",
        "#pragma once",
        "#include <stdint.h>",
        "namespace of_trampoline {",
        "struct Site { uint32_t site:31, linked:1, gateway, original; };",
        'inline constexpr Site sites[] __attribute__((section(".data.dispatch"))) = {',
    ]
    for hook in rows:
        linked = hook["op"] >> 24 == 0xeb or hook["op"] == 0xe12fff33
        fields = hook["addr"], int(linked), hook["gateway"], hook["original"]
        values = ", ".join(f"{value:#x}u" for value in fields)
        lines.append("    {" + values + "}, // " + hook["site"])
    lines.extend([
        "};",
        "inline uint32_t Original(uint32_t site) {",
        "    for (const auto& entry : sites) if (entry.site == site) return entry.original;",
        "    return 0;",
        "}",
        "}",
    ])
    path.write_text("\n".join(lines) + "\n")
