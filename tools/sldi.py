import struct
import sys

MAGIC = b"SLDI"
HEADER = 0x10


def decompress(blob: bytes) -> bytes:
    if blob[:4] != MAGIC:
        raise ValueError("not SLDI")
    size = struct.unpack_from("<I", blob, 12)[0]
    out = bytearray()
    src = HEADER
    while len(out) < size:
        t = blob[src]
        kind = t & 0xC0
        if kind == 0x00 and not t & 0x20:
            n = ((t & 0x1F) << 8) | blob[src + 1]
            out += blob[src + 2:src + 2 + n]
            src += n + 2
            continue
        if kind == 0x00:
            n = blob[src + 1] | (blob[src + 2] << 8)
            out += blob[src + 3:src + 3 + n]
            src += n + 3
            continue
        if kind == 0x40:
            n = t & 0x3F
            out += blob[src + 1:src + 1 + n]
            src += n + 1
            continue
        if kind == 0x80 and not t & 0x20:
            dist = ((t & 0x1F) << 8) | blob[src + 1]
            n = blob[src + 2]
            src += 3
        elif kind == 0x80:
            dist = blob[src + 1] | (blob[src + 2] << 8)
            n = blob[src + 3]
            src += 4
        else:
            raise ValueError(f"bad token {t:#x} at {src:#x}")
        start = len(out) - dist
        if dist >= n:
            out += out[start:start + n]
            continue
        for i in range(n):
            out.append(out[start + i])
    return bytes(out)


if __name__ == "__main__":
    data = decompress(open(sys.argv[1], "rb").read())
    open(sys.argv[2], "wb").write(data)
    print(f"{sys.argv[2]}: {len(data)} bytes")
