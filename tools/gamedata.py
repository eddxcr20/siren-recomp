import struct
from dataclasses import dataclass

STREAM_TABLE = 0x25


@dataclass
class Chunk:
    index: int
    type: int
    offset: int


def directory(data: bytes) -> list[Chunk]:
    if not data.startswith(b"SirenGameData"):
        raise ValueError("not SirenGameData")
    count = struct.unpack_from("<H", data, 0x12)[0]
    dir_off = struct.unpack_from("<I", data, 0x1C)[0]
    chunks: list[Chunk] = []
    for index in range(count):
        ctype, _, off = struct.unpack_from("<HHI", data, dir_off + index * 8)
        chunks.append(Chunk(index, ctype, off))
    return chunks


def stream_tables(data: bytes) -> list[int]:
    return [c.offset for c in directory(data) if c.type == STREAM_TABLE]


@dataclass
class StreamEntry:
    slot: int
    name: str
    sector: int


def stream_table(data: bytes, offset: int) -> tuple[int, list[StreamEntry]]:
    count, names_off = struct.unpack_from("<II", data, offset)
    entries: list[StreamEntry] = []
    for i in range(count):
        name_ptr, sector = struct.unpack_from("<Ii", data, offset + 0x10 + i * 8)
        start = offset + names_off + name_ptr
        name = data[start:data.index(b"\0", start)].decode("ascii", "replace")
        entries.append(StreamEntry(offset + 0x10 + i * 8 + 4, name, sector))
    return count, entries
