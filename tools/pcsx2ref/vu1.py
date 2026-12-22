import struct
from dataclasses import dataclass

VU1_MEM_SIZE = 16 * 1024
XYZF2 = 4
PCSX2_TAG = b"vuMicroRegs"
PCSX2_VU1_VF_FROM_TAG = 1614
VF0 = (0.0, 0.0, 0.0, 1.0)


@dataclass(frozen=True)
class GifTag:
    qw: int
    nloop: int
    prim: int
    regs: tuple[int, ...]


@dataclass(frozen=True)
class Vertex:
    x: float
    y: float
    z: int
    f: int
    adc: int


@dataclass(frozen=True)
class Summary:
    count: int
    x: tuple[float, float, float]
    y: tuple[float, float, float]
    z: tuple[int, int, int]
    adc: int


@dataclass(frozen=True)
class Registers:
    vf: tuple[tuple[float, float, float, float], ...]
    vi: tuple[int, ...]
    acc: tuple[float, float, float, float]


def packed_xyzf2_tags(mem: bytes) -> list[GifTag]:
    found = []
    for q in range(len(mem) // 16):
        lo, hi = struct.unpack_from("<QQ", mem, q * 16)
        nloop = lo & 0x7FFF
        flg = (lo >> 58) & 3
        nreg = (lo >> 60) & 0xF or 16
        if flg != 0 or not 2 <= nreg <= 6 or not 1 <= nloop <= 256:
            continue
        if hi >> (4 * nreg):
            continue
        regs = tuple((hi >> (4 * k)) & 0xF for k in range(nreg))
        if regs.count(XYZF2) != 1:
            continue
        if (q + 1 + nloop * nreg) * 16 > len(mem):
            continue
        found.append(GifTag(q, nloop, (lo >> 47) & 0x7FF, regs))
    return found


def vertices(mem: bytes, tag: GifTag) -> list[Vertex]:
    k = tag.regs.index(XYZF2)
    out = []
    for n in range(tag.nloop):
        w = struct.unpack_from("<IIII", mem,
                               (tag.qw + 1 + n * len(tag.regs) + k) * 16)
        out.append(Vertex((w[0] & 0xFFFF) / 16 - 2048,
                          (w[1] & 0xFFFF) / 16 - 2048,
                          (w[2] >> 4) & 0xFFFFFF,
                          (w[3] >> 4) & 0xFF,
                          (w[3] >> 15) & 1))
    return out


def spread(values: list) -> tuple:
    s = sorted(values)
    return s[0], s[len(s) // 2], s[-1]


def summary(verts: list[Vertex]) -> Summary:
    return Summary(len(verts), spread([v.x for v in verts]),
                   spread([v.y for v in verts]), spread([v.z for v in verts]),
                   sum(v.adc for v in verts))


def vectors(blob: bytes, start: int, count: int) -> tuple:
    return tuple(struct.unpack_from("<4f", blob, start + 16 * i)
                 for i in range(count))


def pcsx2_registers(internal: bytes) -> Registers:
    tag = internal.find(PCSX2_TAG)
    start = tag + PCSX2_VU1_VF_FROM_TAG
    if tag < 0 or struct.unpack_from("<4f", internal, start) != VF0:
        raise ValueError("no encuentro los registros del VU1 en "
                         "'PCSX2 Internal Structures.dat'")
    vi = tuple(struct.unpack_from("<I", internal, start + 512 + 16 * i)[0] & 0xFFFF
               for i in range(16))
    return Registers(vectors(internal, start, 32), vi,
                     vectors(internal, start - 16, 1)[0])


def port_registers(blob: bytes) -> Registers:
    return Registers(vectors(blob, 0, 32),
                     struct.unpack_from("<16H", blob, 528),
                     vectors(blob, 512, 1)[0])
