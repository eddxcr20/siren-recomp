import struct
import zlib

VRAM_SIZE = 4 * 1024 * 1024
GS_BIN_VRAM_OFFSET = 433

BLOCK32 = ((0, 1, 4, 5, 16, 17, 20, 21),
           (2, 3, 6, 7, 18, 19, 22, 23),
           (8, 9, 12, 13, 24, 25, 28, 29),
           (10, 11, 14, 15, 26, 27, 30, 31))
COLUMN32 = ((0, 1, 4, 5, 8, 9, 12, 13),
            (2, 3, 6, 7, 10, 11, 14, 15),
            (16, 17, 20, 21, 24, 25, 28, 29),
            (18, 19, 22, 23, 26, 27, 30, 31),
            (32, 33, 36, 37, 40, 41, 44, 45),
            (34, 35, 38, 39, 42, 43, 46, 47),
            (48, 49, 52, 53, 56, 57, 60, 61),
            (50, 51, 54, 55, 58, 59, 62, 63))


def psmct32_word(x: int, y: int, bp: int, bw: int) -> int:
    block = (bp + (y & ~0x1F) * bw + ((x >> 1) & ~0x1F)
             + BLOCK32[(y >> 3) & 3][(x >> 3) & 7])
    return ((block & 0x3FFF) << 6) + COLUMN32[y & 7][x & 7]


def decode_psmct32(vram: bytes, fbp: int, fbw: int, width: int,
                   height: int) -> bytes:
    words = memoryview(vram).cast("I")
    bp = fbp * 32
    out = bytearray(width * height * 3)
    for y in range(height):
        for x in range(width):
            v = words[psmct32_word(x, y, bp, fbw)]
            o = (y * width + x) * 3
            out[o] = v & 0xFF
            out[o + 1] = (v >> 8) & 0xFF
            out[o + 2] = (v >> 16) & 0xFF
    return bytes(out)


def vram_from_gs_bin(gs_bin: bytes) -> bytes:
    end = GS_BIN_VRAM_OFFSET + VRAM_SIZE
    if len(gs_bin) < end:
        raise ValueError(f"GS.bin de {len(gs_bin)} bytes no trae los 4 MB de VRAM")
    return gs_bin[GS_BIN_VRAM_OFFSET:end]


def png_chunk(kind: bytes, body: bytes) -> bytes:
    return (struct.pack(">I", len(body)) + kind + body
            + struct.pack(">I", zlib.crc32(kind + body)))


def png(rgb: bytes, width: int, height: int) -> bytes:
    stride = width * 3
    rows = b"".join(b"\x00" + rgb[y * stride:(y + 1) * stride]
                    for y in range(height))
    return (b"\x89PNG\r\n\x1a\n"
            + png_chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2,
                                             0, 0, 0))
            + png_chunk(b"IDAT", zlib.compress(rows))
            + png_chunk(b"IEND", b""))
