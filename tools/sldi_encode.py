import struct
from dataclasses import dataclass

from sldi import HEADER, MAGIC

WINDOW = 0xFFFF
SHORT_DIST = 0x1FFF
MAX_MATCH = 0xFF
MAX_SHORT_LIT = 0x3F
MAX_MID_LIT = 0x1FFF
MAX_LONG_LIT = 0xFFFF
CHAIN_LIMIT = 192


@dataclass
class Token:
    cstart: int
    cend: int
    ostart: int
    oend: int
    dist: int


def tokenize(blob: bytes) -> tuple[bytes, list[Token]]:
    if blob[:4] != MAGIC:
        raise ValueError("not SLDI")
    size = struct.unpack_from("<I", blob, 12)[0]
    out = bytearray()
    tokens: list[Token] = []
    src = HEADER
    while len(out) < size:
        t = blob[src]
        kind = t & 0xC0
        start = len(out)
        if kind in (0x00, 0x40):
            if kind == 0x40:
                n, head = t & 0x3F, 1
            elif not t & 0x20:
                n, head = ((t & 0x1F) << 8) | blob[src + 1], 2
            else:
                n, head = blob[src + 1] | (blob[src + 2] << 8), 3
            out += blob[src + head:src + head + n]
            tokens.append(Token(src, src + head + n, start, start + n, 0))
            src += head + n
            continue
        if kind != 0x80:
            raise ValueError(f"bad token {t:#x} at {src:#x}")
        if not t & 0x20:
            dist, n, head = ((t & 0x1F) << 8) | blob[src + 1], blob[src + 2], 3
        else:
            dist, n, head = blob[src + 1] | (blob[src + 2] << 8), blob[src + 3], 4
        begin = start - dist
        for i in range(n):
            out.append(out[begin + i])
        tokens.append(Token(src, src + head, start, start + n, dist))
        src += head
    return bytes(out), tokens


def emit_literal(buf: bytearray, data: bytes) -> None:
    pos = 0
    while pos < len(data):
        remaining = len(data) - pos
        if remaining <= MAX_SHORT_LIT:
            buf.append(0x40 | remaining)
            buf += data[pos:]
            return
        if remaining <= MAX_MID_LIT:
            buf += bytes([remaining >> 8, remaining & 0xFF])
            buf += data[pos:]
            return
        n = min(remaining, MAX_LONG_LIT)
        buf += bytes([0x20, n & 0xFF, n >> 8])
        buf += data[pos:pos + n]
        pos += n


def emit_match(buf: bytearray, dist: int, length: int) -> None:
    if dist <= SHORT_DIST:
        buf += bytes([0x80 | (dist >> 8), dist & 0xFF, length])
        return
    buf += bytes([0xA0, dist & 0xFF, dist >> 8, length])


def literal_cost(n: int) -> int:
    if n <= MAX_SHORT_LIT:
        return n + 1
    if n <= MAX_MID_LIT:
        return n + 2
    return n + 3


def encode_region(data: bytes, start: int, end: int) -> bytes:
    base = max(0, start - WINDOW)
    heads: dict[bytes, list[int]] = {}
    for p in range(base, start):
        heads.setdefault(data[p:p + 3], []).append(p)
    n = end - start
    inf = 1 << 60
    cost = [inf] * (n + 1)
    choice: list[tuple[int, int]] = [(0, 0)] * (n + 1)
    cost[0] = 0
    lit_start = [0] * (n + 1)
    for i in range(n):
        pos = start + i
        if cost[i] < inf:
            run_from = lit_start[i] if choice[i][0] == 0 and i > 0 else i
            prev_cost = cost[run_from]
            j = i + 1
            run = j - run_from
            c = prev_cost + literal_cost(run)
            if c < cost[j] or (c == cost[j] and choice[j][0] != 0):
                cost[j] = c
                choice[j] = (0, 0)
                lit_start[j] = run_from
            cands = heads.get(data[pos:pos + 3], [])
            best_short = (0, 0)
            best_long = (0, 0)
            limit = min(MAX_MATCH, end - pos)
            for cand in reversed(cands[-CHAIN_LIMIT:]):
                dist = pos - cand
                if dist > WINDOW:
                    break
                length = 0
                while length < limit and data[cand + length] == data[pos + length]:
                    length += 1
                if dist <= SHORT_DIST and length > best_short[1]:
                    best_short = (dist, length)
                if length > best_long[1]:
                    best_long = (dist, length)
                if best_short[1] == limit:
                    break
            for (dist, length), tcost in ((best_short, 3), (best_long, 4)):
                if length < 3:
                    continue
                c = cost[i] + tcost
                for ln in range(3, length + 1):
                    if c < cost[i + ln]:
                        cost[i + ln] = c
                        choice[i + ln] = (dist, ln)
        heads.setdefault(data[pos:pos + 3], []).append(pos)
    ops: list[tuple[int, int]] = []
    j = n
    while j > 0:
        dist, ln = choice[j]
        if dist == 0:
            run_from = lit_start[j]
            ops.append((0, j - run_from))
            j = run_from
            continue
        ops.append((dist, ln))
        j -= ln
    ops.reverse()
    buf = bytearray()
    pos = start
    for dist, ln in ops:
        if dist == 0:
            emit_literal(buf, data[pos:pos + ln])
        else:
            emit_match(buf, dist, ln)
        pos += ln
    return bytes(buf)
