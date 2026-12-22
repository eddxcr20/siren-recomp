DATA_SUBSTREAM = 0x90
PREFIX = 4


def data_spans(d: bytes) -> list[tuple[int, int]]:
    i = 0
    spans: list[tuple[int, int]] = []
    end = len(d) - 6
    while i < end:
        if d[i:i + 3] != b"\x00\x00\x01":
            i += 1
            continue
        sid = d[i + 3]
        if sid == 0xBA:
            i += 14 + (d[i + 13] & 7)
            continue
        if sid == 0xB9:
            i += 4
            continue
        ln = int.from_bytes(d[i + 4:i + 6], "big")
        if sid == 0xBD:
            st = i + 9 + d[i + 8]
            if d[st + 1] == DATA_SUBSTREAM:
                spans.append((st + PREFIX, i + 6 + ln - st - PREFIX))
        i += 6 + ln
    return spans


def data_payload(d: bytes) -> bytes:
    return b"".join(d[s:s + n] for s, n in data_spans(d))


def write_payload(target: bytearray, blob: bytes) -> None:
    spans = data_spans(target)
    if sum(n for _, n in spans) != len(blob):
        raise ValueError("payload size mismatch")
    pos = 0
    for start, length in spans:
        target[start:start + length] = blob[pos:pos + length]
        pos += length
