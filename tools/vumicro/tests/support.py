import struct

X, Y, Z, W = 8, 4, 2, 1
XYZ = X | Y | Z
XYZW = X | Y | Z | W

LOWER_NOP = 0x8000033C
UPPER_NOP = 0x000002FF

E_BIT = 1 << 30
I_BIT = 1 << 31


def upper_bc(base: int, dest: int, fd: int, fs: int, ft: int, bc: int) -> int:
    return (dest << 21) | (ft << 16) | (fs << 11) | (fd << 6) | base | bc


def upper_n(funct: int, dest: int, fd: int, fs: int, ft: int) -> int:
    return (dest << 21) | (ft << 16) | (fs << 11) | (fd << 6) | funct


def upper_s(sub: int, dest: int, fs: int, ft: int) -> int:
    return ((dest << 21) | (ft << 16) | (fs << 11) | ((sub >> 2) << 6)
            | 0x3C | (sub & 3))


def lower_op(op: int, dest: int = 0, it: int = 0, is_: int = 0,
             imm11: int = 0) -> int:
    return ((op << 25) | (dest << 21) | (it << 16) | (is_ << 11)
            | (imm11 & 0x7FF))


def lower_special(sub: int, dest: int = 0, it: int = 0, is_: int = 0) -> int:
    return (0x40 << 25) | (dest << 21) | (it << 16) | (is_ << 11) | sub


def lower_field(sub: int, fs: int, fsf: int, ft: int = 0, ftf: int = 0) -> int:
    return lower_special(sub, (ftf << 2) | fsf, ft, fs)


def lower_ialu(funct: int, id_: int, is_: int, it: int) -> int:
    return (0x40 << 25) | (it << 16) | (is_ << 11) | (id_ << 6) | funct


def branch(op: int, it: int, is_: int, pc: int, target: int) -> int:
    return lower_op(op, 0, it, is_, (target - pc - 8) // 8)


def pairs(*words: tuple[int, int]) -> bytes:
    return b"".join(struct.pack("<II", lo, up) for lo, up in words)


def vif(*words: int) -> bytes:
    return b"".join(struct.pack("<I", w) for w in words)


def mpg(addr_pairs: int, code: bytes) -> bytes:
    count = len(code) // 8
    return vif((0x4A << 24) | ((count & 0xFF) << 16) | addr_pairs) + code


def dma_tag(tag_id: int, qwc: int, vif_words: bytes = bytes(8)) -> bytes:
    return struct.pack("<Q", (tag_id << 28) | qwc) + vif_words
