import bisect

from sldi import HEADER, decompress
from sldi_encode import Token, encode_region, tokenize

MARGIN_STEPS = (512, 2048, 8192, 32768)
COMPENSATION_WINDOW = 16384


def _intersects(sorted_pos: list[int], start: int, end: int) -> bool:
    i = bisect.bisect_left(sorted_pos, start)
    return i < len(sorted_pos) and sorted_pos[i] < end


def _dirty_tokens(tokens: list[Token], new: bytes, changed: list[int]) -> list[int]:
    dirty: list[int] = []
    for idx, t in enumerate(tokens):
        if t.dist == 0:
            continue
        src = t.ostart - t.dist
        if not (_intersects(changed, t.ostart, t.oend) or _intersects(changed, src, src + (t.oend - t.ostart))):
            continue
        for i in range(t.oend - t.ostart):
            if new[t.ostart + i] != new[t.ostart - t.dist + i]:
                dirty.append(idx)
                break
    return dirty


def _regions(tokens: list[Token], dirty: list[int], margin: int) -> list[tuple[int, int]]:
    starts = [t.ostart for t in tokens]
    spans: list[tuple[int, int]] = []
    for idx in dirty:
        lo = bisect.bisect_right(starts, max(0, tokens[idx].ostart - margin)) - 1
        hi = bisect.bisect_left(starts, tokens[idx].oend + margin)
        spans.append((max(lo, 0), max(hi, idx + 1)))
    spans.sort()
    merged: list[tuple[int, int]] = []
    for a, b in spans:
        if merged and a <= merged[-1][1]:
            merged[-1] = (merged[-1][0], max(merged[-1][1], b))
            continue
        merged.append((a, b))
    return merged


def _copy_tokens(blob: bytes, tokens: list[Token], new: bytes, a: int, b: int) -> bytes:
    if a >= b:
        return b""
    piece = bytearray(blob[tokens[a].cstart:tokens[b - 1].cend])
    base = tokens[a].cstart
    for t in tokens[a:b]:
        if t.dist:
            continue
        n = t.oend - t.ostart
        piece[t.cend - n - base:t.cend - base] = new[t.ostart:t.oend]
    return bytes(piece)


def _assemble(blob: bytes, tokens: list[Token], new: bytes, regions: list[tuple[int, int]]) -> bytes:
    out = bytearray(blob[:HEADER])
    cursor = 0
    for a, b in regions:
        out += _copy_tokens(blob, tokens, new, cursor, a)
        out += encode_region(new, tokens[a].ostart, tokens[b - 1].oend)
        cursor = b
    out += _copy_tokens(blob, tokens, new, cursor, len(tokens))
    return bytes(out)


def _compensation(tokens: list[Token], taken: list[tuple[int, int]], count: int) -> list[tuple[int, int]]:
    starts = [t.ostart for t in tokens]
    total = tokens[-1].oend
    extra: list[tuple[int, int]] = []
    pos = 0
    while pos < total and len(extra) < count:
        a = bisect.bisect_right(starts, pos) - 1
        b = bisect.bisect_left(starts, pos + COMPENSATION_WINDOW)
        if not any(a < tb and ta < b for ta, tb in taken):
            extra.append((max(a, 0), b))
        pos += COMPENSATION_WINDOW * 4
    return extra


def patch(blob: bytes, changes: dict[int, int]) -> tuple[bytes, dict]:
    out, tokens = tokenize(blob)
    new_arr = bytearray(out)
    for pos, value in changes.items():
        new_arr[pos] = value
    new = bytes(new_arr)
    changed = sorted(p for p, v in changes.items() if out[p] != v)
    if not changed:
        return blob, {"changed": 0, "dirty": 0, "delta": 0}
    dirty = _dirty_tokens(tokens, new, changed)
    result = b""
    regions: list[tuple[int, int]] = []
    for margin in MARGIN_STEPS:
        regions = _regions(tokens, dirty, margin)
        result = _assemble(blob, tokens, new, regions)
        if len(result) <= len(blob):
            break
    extra_count = 1
    while len(result) > len(blob):
        extra = _compensation(tokens, regions, extra_count)
        if len(extra) < extra_count:
            raise RuntimeError("cannot compensate compressed growth")
        result = _assemble(blob, tokens, new, sorted(regions + extra))
        extra_count *= 2
    delta = len(result) - len(blob)
    result = result + bytes(len(blob) - len(result))
    if decompress(result) != new:
        raise RuntimeError("patched stream does not round-trip")
    return result, {"changed": len(changed), "dirty": len(dirty), "regions": len(regions), "delta": delta}
