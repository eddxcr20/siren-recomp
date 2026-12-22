import struct
from dataclasses import dataclass

from gamedata import directory

VOICES = 0x17
BGM = 0x21
PREFIX = {VOICES: "vc\\", BGM: "bgm\\"}
RECORD = 0x20
EXST_SIZE = 0x80
NO_INFO = 0xFFFFFFFF


@dataclass
class SoundRecord:
    name: str
    exst: int


def records(data: bytes, ctype: int) -> list[SoundRecord]:
    out: list[SoundRecord] = []
    for chunk in (c for c in directory(data) if c.type == ctype):
        count = struct.unpack_from("<I", data, chunk.offset + 12)[0]
        for i in range(count):
            pos = chunk.offset + 0x10 + i * RECORD
            info = struct.unpack_from("<I", data, pos)[0]
            name = data[pos + 9:data.index(b"\0", pos + 9)].decode("ascii", "replace")
            if info != NO_INFO:
                out.append(SoundRecord(name, chunk.offset + info))
    return out


def table_name(record_name: str, ctype: int) -> str:
    prefix = PREFIX[ctype]
    return record_name if record_name.startswith(prefix) else prefix + record_name
