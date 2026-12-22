import sys

FRAME = 16
SECTOR = 0x800
MIN_GAP = 0x10000


def clip_starts(data: bytes, min_gap: int = MIN_GAP) -> list[int]:
    starts = [0]
    run = 0
    for pos in range(0, len(data) - FRAME + 1, FRAME):
        if not any(data[pos + 2:pos + FRAME]):
            run += FRAME
            continue
        if run >= min_gap:
            starts.append(pos // SECTOR * SECTOR)
        run = 0
    return starts


def clip_lengths(data: bytes, starts: list[int]) -> list[int]:
    out: list[int] = []
    ends = starts[1:] + [len(data)]
    for start, end in zip(starts, ends):
        last = start
        for pos in range(start, end - FRAME + 1, FRAME):
            if any(data[pos + 2:pos + FRAME]):
                last = pos + FRAME
        out.append(last - start)
    return out


if __name__ == "__main__":
    for path in sys.argv[1:]:
        data = open(path, "rb").read()
        starts = clip_starts(data)
        print(path, len(starts), " ".join(hex(s // SECTOR) for s in starts))
