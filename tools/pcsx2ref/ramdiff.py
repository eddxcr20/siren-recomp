import struct

SNAP_MAGIC = b"PS2SNAP1"
BLOCK = 4096


def port_ram(path: str) -> bytes:
    with open(path, "rb") as fp:
        data = fp.read()
    if data[:8] != SNAP_MAGIC or data[8:24].rstrip(b"\x00") != b"ram":
        raise ValueError(f"{path} no es un volcado --dump-state del port")
    size = struct.unpack_from("<Q", data, 24)[0]
    return data[32:32 + size]


def differing_offsets(a: bytes, b: bytes, start: int, end: int):
    for block in range(start, end, BLOCK):
        stop = min(block + BLOCK, end)
        if a[block:stop] == b[block:stop]:
            continue
        for i in range(block, stop):
            if a[i] != b[i]:
                yield i


def diff_ranges(a: bytes, b: bytes, start: int, end: int,
                gap: int = 16) -> list[tuple[int, int]]:
    ranges: list[tuple[int, int]] = []
    for i in differing_offsets(a, b, start, end):
        if ranges and i - ranges[-1][1] < gap:
            ranges[-1] = (ranges[-1][0], i + 1)
        else:
            ranges.append((i, i + 1))
    return ranges
