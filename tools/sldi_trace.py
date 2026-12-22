import struct
from array import array

from sldi import HEADER, MAGIC

BACKREF = -1


def decompress_traced(blob: bytes) -> tuple[bytes, array, list[tuple[int, int, int]]]:
    if blob[:4] != MAGIC:
        raise ValueError("not SLDI")
    size = struct.unpack_from("<I", blob, 12)[0]
    out = bytearray()
    origin = array("q")
    refs: list[tuple[int, int, int]] = []
    src = HEADER
    while len(out) < size:
        t = blob[src]
        kind = t & 0xC0
        if kind == 0x00 or kind == 0x40:
            if kind == 0x40:
                n, head = t & 0x3F, 1
            elif not t & 0x20:
                n, head = ((t & 0x1F) << 8) | blob[src + 1], 2
            else:
                n, head = blob[src + 1] | (blob[src + 2] << 8), 3
            start = src + head
            out += blob[start:start + n]
            origin.extend(range(start, start + n))
            src = start + n
            continue
        if kind != 0x80:
            raise ValueError(f"bad token {t:#x} at {src:#x}")
        if not t & 0x20:
            dist, n = ((t & 0x1F) << 8) | blob[src + 1], blob[src + 2]
            src += 3
        else:
            dist, n = blob[src + 1] | (blob[src + 2] << 8), blob[src + 3]
            src += 4
        begin = len(out) - dist
        refs.append((len(out), begin, n))
        for i in range(n):
            out.append(out[begin + i])
        origin.extend([BACKREF] * n)
    return bytes(out), origin, refs


def plan_patch(origin: array, refs: list[tuple[int, int, int]], changes: dict[int, int]) -> tuple[dict[int, int], list[str]]:
    patch: dict[int, int] = {}
    problems: list[str] = []
    for pos, value in changes.items():
        src = origin[pos]
        if src == BACKREF:
            problems.append(f"out {pos:#x} comes from a backref")
            continue
        patch[src] = value
    changed = sorted(changes)
    if changed:
        lo, hi = changed[0], changed[-1]
        for dst, begin, n in refs:
            if begin <= hi and begin + n > lo:
                hits = [p for p in changed if begin <= p < begin + n]
                if hits:
                    problems.append(f"backref at out {dst:#x} copies patched bytes {[hex(h) for h in hits]}")
    return patch, problems
