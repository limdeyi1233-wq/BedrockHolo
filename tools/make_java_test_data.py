#!/usr/bin/env python3
"""Writes the small Java edition structure files tests/Tests.cpp reads (tests/data/java_*)."""
import gzip
import struct
from pathlib import Path

OUT = Path(__file__).resolve().parent.parent / "tests" / "data"


class Long(int): pass
class Short(int): pass
class Byte(int): pass
class IntList(list): pass
class LongArray(list): pass
class ByteArray(bytes): pass


def payload(v):
    if isinstance(v, Byte): return 1, struct.pack(">b", v)
    if isinstance(v, Short): return 2, struct.pack(">h", v)
    if isinstance(v, Long): return 4, struct.pack(">q", v)
    if isinstance(v, int): return 3, struct.pack(">i", v)
    if isinstance(v, ByteArray): return 7, struct.pack(">i", len(v)) + bytes(v)
    if isinstance(v, str):
        b = v.encode()
        return 8, struct.pack(">H", len(b)) + b
    if isinstance(v, IntList): return 9, b"\x03" + struct.pack(">i", len(v)) + b"".join(struct.pack(">i", x) for x in v)
    if isinstance(v, LongArray): return 12, struct.pack(">i", len(v)) + b"".join(struct.pack(">q", x) for x in v)
    if isinstance(v, list):
        if not v: return 9, b"\x00" + struct.pack(">i", 0)
        parts = [payload(x) for x in v]
        return 9, bytes([parts[0][0]]) + struct.pack(">i", len(v)) + b"".join(p for _, p in parts)
    if isinstance(v, dict):
        out = b""
        for k, x in v.items():
            t, p = payload(x)
            kb = k.encode()
            out += bytes([t]) + struct.pack(">H", len(kb)) + kb + p
        return 10, out + b"\x00"
    raise TypeError(type(v))


def write(name, root_name, root):
    t, p = payload(root)
    data = bytes([t]) + struct.pack(">H", len(root_name)) + root_name.encode() + p
    (OUT / name).write_bytes(gzip.compress(data))


def signed(v):
    return v - (1 << 64) if v >= 1 << 63 else v


def pack(values, bits):
    """Litematica's packing: values follow each other bit by bit and may cross into the next long."""
    total = (len(values) * bits + 63) // 64
    words = [0] * total
    for i, v in enumerate(values):
        bit = i * bits
        w, off = divmod(bit, 64)
        words[w] |= (v << off) & ((1 << 64) - 1)
        if off + bits > 64:
            words[w + 1] |= v >> (64 - off)
    return LongArray(signed(w) for w in words)


# 5 x 2 x 3: bottom layer stone; on top an oak stair facing east at (1,1,0), a waterlogged oak slab at (2,1,1),
# dirt at (1,1,1) (Litematica cell 21: its 3 bits cross into the second long), a block Bedrock does not have at
# (3,1,2) and glass at (4,1,2); the rest air.
SIZE = (5, 2, 3)
CELLS = {}
for x in range(5):
    for z in range(3):
        CELLS[(x, 0, z)] = "stone"
CELLS[(1, 1, 0)] = "stair"
CELLS[(2, 1, 1)] = "slab"
CELLS[(1, 1, 1)] = "dirt"
CELLS[(3, 1, 2)] = "modded"
CELLS[(4, 1, 2)] = "glass"
STATES = {
    "air": ("minecraft:air", {}),
    "stone": ("minecraft:stone", {}),
    "stair": ("minecraft:oak_stairs", {"facing": "east", "half": "bottom", "shape": "straight", "waterlogged": "false"}),
    "slab": ("minecraft:oak_slab", {"type": "bottom", "waterlogged": "true"}),
    "dirt": ("minecraft:dirt", {}),
    "modded": ("somemod:machine", {"facing": "north"}),
    "glass": ("minecraft:glass", {}),
}
ORDER = ["air", "stone", "stair", "slab", "dirt", "modded", "glass"]


def at(x, y, z):
    return CELLS.get((x, y, z), "air")


def palette_compounds():
    out = []
    for k in ORDER:
        name, props = STATES[k]
        c = {"Name": name}
        if props: c["Properties"] = dict(props)
        out.append(c)
    return out


def litematic():
    # One region given with a negative x size and a y offset, as Litematica writes when selecting backwards.
    sx, sy, sz = SIZE
    values = [ORDER.index(at(x, y, z)) for y in range(sy) for z in range(sz) for x in range(sx)]
    region = {
        "Position": {"x": 12, "y": 5, "z": 0},
        "Size": {"x": -sx, "y": sy, "z": sz},
        "BlockStatePalette": palette_compounds(),
        "BlockStates": pack(values, 3),
    }
    write("java_test.litematic", "", {"MinecraftDataVersion": 3700, "Version": 6, "Regions": {"main": region}})


def schem():
    sx, sy, sz = SIZE
    pal = {}
    for i, k in enumerate(ORDER):
        name, props = STATES[k]
        pal[name + ("[" + ",".join(f"{a}={b}" for a, b in sorted(props.items())) + "]" if props else "")] = i
    data = bytes(ORDER.index(at(x, y, z)) for y in range(sy) for z in range(sz) for x in range(sx))
    write("java_test.schem", "Schematic", {"Version": 2, "DataVersion": 3700, "Width": Short(sx), "Height": Short(sy),
                                           "Length": Short(sz), "Palette": pal, "PaletteMax": len(pal),
                                           "BlockData": ByteArray(data)})


def structure_nbt():
    blocks = [{"pos": IntList([x, y, z]), "state": ORDER.index(at(x, y, z))}
              for (x, y, z) in sorted(CELLS)]  # air cells left out: they stay as they are
    write("java_test.nbt", "", {"DataVersion": 3700, "size": IntList(list(SIZE)), "palette": palette_compounds(),
                                "blocks": blocks, "entities": []})


if __name__ == "__main__":
    litematic()
    schem()
    structure_nbt()
