"""Writes the smallest level Doom can play, for the smoke test: one room, the
player at one end, a switch that ends the level at the other. (Pictures and
sounds come from the game it is played with.)

    python tools/doomlevel.py OUT.wad
"""
import struct
import sys

CORNERS = [(0, 0), (0, 256), (768, 256), (768, 0)]
WALLS = [("STARTAN3", 0), ("STARTAN3", 0), ("SW1BRN1", 11), ("STARTAN3", 0)]  # 11: use it, and the level ends


def name(text):
    return text.encode().ljust(8, b"\0")


def level():
    count = len(CORNERS)
    things = struct.pack("<hhhhh", 64, 128, 0, 1, 7)
    lines = b"".join(struct.pack("<HHhhhhh", i, (i + 1) % count, 1, WALLS[i][1], 0, i, -1) for i in range(count))
    sides = b"".join(struct.pack("<hh", 0, 0) + name("-") + name("-") + name(w) + struct.pack("<h", 0) for w, _ in WALLS)
    corners = b"".join(struct.pack("<hh", *c) for c in CORNERS)
    directions = [0x4000, 0, 0xC000, 0x8000]  # north, east, south, west
    segs = b"".join(struct.pack("<HHHhhh", i, (i + 1) % count, directions[i], i, 0, 0) for i in range(count))
    parts = struct.pack("<hh", count, 0)
    sector = struct.pack("<hh", 0, 128) + name("FLOOR4_8") + name("CEIL3_5") + struct.pack("<hhh", 200, 0, 0)
    wide, high = 7, 3
    where = 4 + wide * high
    blocks = struct.pack("<hhhh", -8, -8, wide, high) + struct.pack("<H", where) * (wide * high)
    blocks += struct.pack("<h", 0) + b"".join(struct.pack("<h", i) for i in range(count)) + struct.pack("<h", -1)
    return [("E1M1", b""), ("THINGS", things), ("LINEDEFS", lines), ("SIDEDEFS", sides), ("VERTEXES", corners),
            ("SEGS", segs), ("SSECTORS", parts), ("NODES", b""), ("SECTORS", sector), ("REJECT", b"\0"), ("BLOCKMAP", blocks)]


def wad(lumps):
    body, entries = b"", b""
    for lump, data in lumps:
        entries += struct.pack("<ii", 12 + len(body), len(data)) + name(lump)
        body += data
    return b"PWAD" + struct.pack("<ii", len(lumps), 12 + len(body)) + body + entries


if __name__ == "__main__":
    with open(sys.argv[1], "wb") as f:
        f.write(wad(level()))
