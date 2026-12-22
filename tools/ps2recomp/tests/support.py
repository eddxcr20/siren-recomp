import struct

BASE = 0x00100000
NOP = 0x00000000
JR_RA = 0x03E00008


def addiu(rt: int, rs: int, imm: int) -> int:
    return (0x09 << 26) | (rs << 21) | (rt << 16) | (imm & 0xFFFF)


def addiu_sp(imm: int) -> int:
    return addiu(29, 29, imm)


def jal(target: int) -> int:
    return (0x03 << 26) | ((target >> 2) & 0x03FFFFFF)


def j(target: int) -> int:
    return (0x02 << 26) | ((target >> 2) & 0x03FFFFFF)


def _itype(op: int, rs: int, rt: int, imm: int) -> int:
    return (op << 26) | (rs << 21) | (rt << 16) | (imm & 0xFFFF)


def sltiu(rt: int, rs: int, imm: int) -> int:
    return _itype(0x0B, rs, rt, imm)


def lui(rt: int, imm: int) -> int:
    return _itype(0x0F, 0, rt, imm)


def lw(rt: int, offset: int, base: int) -> int:
    return _itype(0x23, base, rt, offset)


def sw(rt: int, offset: int, base: int) -> int:
    return _itype(0x2B, base, rt, offset)


def beq(rs: int, rt: int, here: int, target: int) -> int:
    return _itype(0x04, rs, rt, (target - here - 4) >> 2)


def sll(rd: int, rt: int, sa: int) -> int:
    return (rt << 16) | (rd << 11) | (sa << 6)


def addu(rd: int, rs: int, rt: int) -> int:
    return (rs << 21) | (rt << 16) | (rd << 11) | 0x21


def jr(rs: int) -> int:
    return (rs << 21) | 0x08


def write_elf(path: str, words: list, base: int = BASE, entry: int = BASE) -> None:
    code = b"".join(struct.pack("<I", w) for w in words)
    ehsize, phentsize, data_off = 52, 32, 0x100
    ident = b"\x7fELF" + bytes([1, 1, 1, 0]) + bytes(8)
    header = ident + struct.pack("<HHIIIIIHHHHHH", 2, 8, 1, entry, ehsize, 0, 0,
                                 ehsize, phentsize, 1, 40, 0, 0)
    phdr = struct.pack("<8I", 1, data_off, base, base, len(code), len(code), 5, 0x10)
    blob = header + phdr
    with open(path, "wb") as fp:
        fp.write(blob + bytes(data_off - len(blob)) + code)


def beql(rs: int, rt: int, here: int, target: int) -> int:
    return _itype(0x14, rs, rt, (target - here - 4) >> 2)


def bne(rs: int, rt: int, here: int, target: int) -> int:
    return _itype(0x05, rs, rt, (target - here - 4) >> 2)


def blez(rs: int, here: int, target: int) -> int:
    return _itype(0x06, rs, 0, (target - here - 4) >> 2)


def bgez(rs: int, here: int, target: int) -> int:
    return _itype(0x01, rs, 0x01, (target - here - 4) >> 2)


def ori(rt: int, rs: int, imm: int) -> int:
    return _itype(0x0D, rs, rt, imm)
