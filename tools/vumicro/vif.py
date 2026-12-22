import struct
from dataclasses import dataclass

VU1_MICRO_SIZE = 16 * 1024
DMA_RET = 6
DMA_END = 7
VIF_MPG = 0x4A
ONE_WORD = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
            0x10, 0x11, 0x13, 0x14, 0x15, 0x17}
WITH_OPERANDS = {0x20: 1, 0x30: 4, 0x31: 4}


@dataclass(frozen=True)
class Mpg:
    addr: int
    code: bytes


def packet_size(tag: bytes) -> int:
    lo, = struct.unpack_from("<Q", tag)
    return 16 + 16 * (lo & 0xFFFF)


def dma_packet(blob: bytes) -> bytes:
    lo, = struct.unpack_from("<Q", blob)
    tag_id = (lo >> 28) & 7
    if tag_id not in (DMA_RET, DMA_END):
        raise ValueError(f"etiqueta DMA {tag_id}: solo se leen paquetes "
                         "ret (6) o end (7)")
    return blob[8:packet_size(blob)]


def mpgs(stream: bytes) -> list[Mpg]:
    found = []
    at = 0
    while at + 4 <= len(stream):
        code, = struct.unpack_from("<I", stream, at)
        command = (code >> 24) & 0x7F
        at += 4
        if command == VIF_MPG:
            size = 8 * (((code >> 16) & 0xFF) or 256)
            found.append(Mpg(8 * (code & 0xFFFF), stream[at:at + size]))
            at += size
        elif command in WITH_OPERANDS:
            at += 4 * WITH_OPERANDS[command]
        elif command not in ONE_WORD:
            raise ValueError(f"código VIF 0x{command:02X} sin soporte en "
                             f"el byte {at - 4} del stream")
    return found


def microcode(loads: list[Mpg]) -> bytes:
    end = max(m.addr + len(m.code) for m in loads)
    if end > VU1_MICRO_SIZE:
        raise ValueError(f"el MPG termina en 0x{end:X}, fuera de la "
                         "micro-memoria del VU1")
    image = bytearray(end)
    for m in loads:
        image[m.addr:m.addr + len(m.code)] = m.code
    return bytes(image)
