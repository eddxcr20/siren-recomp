import struct
from dataclasses import dataclass

FIELDS = "xyzw"
ALL = 0xF
XYZ = 0xE
MICRO_MASK = 0x3FFF


@dataclass(frozen=True)
class Op:
    text: str
    vf_reads: tuple[tuple[int, int], ...] = ()
    vf_write: tuple[int, int] | None = None
    vi_reads: tuple[int, ...] = ()
    vi_write: int | None = None
    acc_read: bool = False
    acc_write: bool = False
    mac: bool = False
    q_read: bool = False
    i_read: bool = False
    p_read: bool = False
    q_write: bool = False
    p_write: bool = False
    clip_write: bool = False
    flag_read: str | None = None
    branch: bool = False
    target: int | None = None


@dataclass(frozen=True)
class Pair:
    pc: int
    lower_word: int
    upper_word: int
    upper: Op
    lower: Op

    @property
    def bits(self) -> str:
        return "".join(name for bit, name in zip(range(31, 26, -1), "IEMDT")
                       if self.upper_word >> bit & 1)

    def text(self) -> str:
        return (f"{self.pc:04X} [{self.pc // 8:4}] {self.bits:2} "
                f"{self.upper.text:40} | {self.lower.text}")


def dest(mask: int) -> str:
    return "".join(FIELDS[i] for i in range(4) if mask >> (3 - i) & 1)


def field_mask(index: int) -> int:
    return 8 >> index


def vf(reg: int) -> str:
    return f"vf{reg:02}"


def vi(reg: int) -> str:
    return f"vi{reg & 15:02}"


UPPER_BC = {0x00: "ADD", 0x04: "SUB", 0x08: "MADD", 0x0C: "MSUB",
            0x10: "MAX", 0x14: "MINI", 0x18: "MUL"}
ACC_BC = {0x00: "ADDA", 0x04: "SUBA", 0x08: "MADDA", 0x0C: "MSUBA",
          0x18: "MULA"}
UPPER_VEC = {0x1C: "MULq", 0x1D: "MAXi", 0x1E: "MULi", 0x1F: "MINIi",
             0x20: "ADDq", 0x21: "MADDq", 0x22: "ADDi", 0x23: "MADDi",
             0x24: "SUBq", 0x25: "MSUBq", 0x26: "SUBi", 0x27: "MSUBi",
             0x28: "ADD", 0x29: "MADD", 0x2A: "MUL", 0x2B: "MAX",
             0x2C: "SUB", 0x2D: "MSUB", 0x2E: "OPMSUB", 0x2F: "MINI"}
ACC_VEC = {0x1C: "MULAq", 0x1E: "MULAi", 0x20: "ADDAq", 0x21: "MADDAq",
           0x22: "ADDAi", 0x23: "MADDAi", 0x24: "SUBAq", 0x25: "MSUBAq",
           0x26: "SUBAi", 0x27: "MSUBAi", 0x28: "ADDA", 0x29: "MADDA",
           0x2A: "MULA", 0x2C: "SUBA", 0x2D: "MSUBA", 0x2E: "OPMULA"}
CONVERT_SHIFTS = (0, 4, 12, 15)


def accumulates(name: str) -> bool:
    return name.startswith(("MADD", "MSUB", "OPMSUB"))


def sets_mac(name: str) -> bool:
    return not name.startswith(("MAX", "MINI"))


def arith(name: str, mask: int, target: str, fs: int, ft: int,
          fd: int | None) -> Op:
    if name.startswith("OP"):
        mask = XYZ
    q_read = name.endswith("q")
    i_read = name.endswith("i")
    operand = "Q" if q_read else "I" if i_read else vf(ft)
    reads = ((fs, mask),) if q_read or i_read else ((fs, mask), (ft, mask))
    return Op(f"{name}.{dest(mask)} {target}, {vf(fs)}, {operand}",
              vf_reads=reads, vf_write=None if fd is None else (fd, mask),
              acc_read=accumulates(name), acc_write=fd is None,
              mac=sets_mac(name), q_read=q_read, i_read=i_read)


def broadcast(name: str, mask: int, target: str, fs: int, ft: int, bc: int,
              fd: int | None) -> Op:
    return Op(f"{name}{FIELDS[bc]}.{dest(mask)} {target}, {vf(fs)}, "
              f"{vf(ft)}{FIELDS[bc]}",
              vf_reads=((fs, mask), (ft, field_mask(bc))),
              vf_write=None if fd is None else (fd, mask),
              acc_read=accumulates(name), acc_write=fd is None,
              mac=sets_mac(name))


def upper_special(word: int, mask: int, fs: int, ft: int) -> Op:
    sub = (word & 3) | ((word >> 4) & 0x7C)
    if sub < 0x10 or 0x18 <= sub < 0x1C:
        return broadcast(ACC_BC[sub & 0x1C], mask, "ACC", fs, ft, word & 3,
                         None)
    if sub < 0x18:
        name = ("ITOF" if sub < 0x14 else "FTOI") + str(CONVERT_SHIFTS[sub & 3])
        return Op(f"{name}.{dest(mask)} {vf(ft)}, {vf(fs)}",
                  vf_reads=((fs, mask),), vf_write=(ft, mask))
    if sub == 0x1D:
        return Op(f"ABS.{dest(mask)} {vf(ft)}, {vf(fs)}",
                  vf_reads=((fs, mask),), vf_write=(ft, mask))
    if sub == 0x1F:
        return Op(f"CLIPw.xyz {vf(fs)}, {vf(ft)}w",
                  vf_reads=((fs, XYZ), (ft, field_mask(3))), clip_write=True)
    if sub == 0x2F:
        return Op("NOP")
    if sub in ACC_VEC:
        return arith(ACC_VEC[sub], mask, "ACC", fs, ft, None)
    return Op(f"?S{sub:02X}")


def decode_upper(word: int) -> Op:
    funct = word & 0x3F
    mask = (word >> 21) & 0xF
    ft = (word >> 16) & 0x1F
    fs = (word >> 11) & 0x1F
    fd = (word >> 6) & 0x1F
    if (funct & 0x3C) == 0x3C:
        return upper_special(word, mask, fs, ft)
    if funct < 0x1C:
        return broadcast(UPPER_BC[funct & 0x1C], mask, vf(fd), fs, ft,
                         funct & 3, fd)
    return arith(UPPER_VEC[funct], mask, vf(fd), fs, ft, fd)


def imm11(word: int) -> int:
    value = word & 0x7FF
    return value - 0x800 if value & 0x400 else value


def branch_target(word: int, pc: int) -> int:
    return (pc + 8 + imm11(word) * 8) & MICRO_MASK


FLAG_CLIP = {0x10: "FCEQ", 0x12: "FCAND", 0x13: "FCOR"}
FLAG_STATUS = {0x14: "FSEQ", 0x16: "FSAND", 0x17: "FSOR"}
FLAG_MAC = {0x18: "FMEQ", 0x1A: "FMAND", 0x1B: "FMOR"}
COND_TWO = {0x28: "IBEQ", 0x29: "IBNE"}
COND_ONE = {0x2C: "IBLTZ", 0x2D: "IBGTZ", 0x2E: "IBLEZ", 0x2F: "IBGEZ"}
IALU = {0x30: "IADD", 0x31: "ISUB", 0x34: "IAND", 0x35: "IOR"}
EFU_FIELD = {0x7BC: "ESQRT", 0x7BD: "ERSQRT", 0x7BE: "ERCPR", 0x7FC: "ESIN",
             0x7FD: "EATAN", 0x7FE: "EEXP"}
EFU_VECTOR = {0x73C: ("ESADD", XYZ), 0x73D: ("ERSADD", XYZ),
              0x73E: ("ELENG", XYZ), 0x73F: ("ERLENG", XYZ),
              0x77C: ("EATANxy", 0xC), 0x77D: ("EATANxz", 0xA),
              0x77E: ("ESUM", ALL)}


def lower_memory(op: int, word: int, mask: int, it: int, is_: int) -> Op:
    offset = imm11(word)
    if op == 0x00:
        return Op(f"LQ.{dest(mask)} {vf(it)}, {offset}({vi(is_)})",
                  vf_write=(it, mask), vi_reads=(is_ & 15,))
    if op == 0x01:
        return Op(f"SQ.{dest(mask)} {vf(is_)}, {offset}({vi(it)})",
                  vf_reads=((is_, mask),), vi_reads=(it & 15,))
    if op == 0x04:
        return Op(f"ILW.{dest(mask)} {vi(it)}, {offset}({vi(is_)})",
                  vi_reads=(is_ & 15,), vi_write=it & 15)
    return Op(f"ISW.{dest(mask)} {vi(it)}, {offset}({vi(is_)})",
              vi_reads=(is_ & 15, it & 15))


def lower_flags(op: int, word: int, it: int, is_: int) -> Op:
    if op in FLAG_CLIP:
        return Op(f"{FLAG_CLIP[op]} vi01, 0x{word & 0xFFFFFF:06x}",
                  vi_write=1, flag_read="clip")
    if op == 0x11:
        return Op(f"FCSET 0x{word & 0xFFFFFF:06x}", clip_write=True)
    if op == 0x1C:
        return Op(f"FCGET {vi(it)}", vi_write=it & 15, flag_read="clip")
    if op in FLAG_MAC:
        return Op(f"{FLAG_MAC[op]} {vi(it)}, {vi(is_)}", vi_reads=(is_ & 15,),
                  vi_write=it & 15, flag_read="mac")
    imm12 = ((word >> 21) & 1) << 11 | (word & 0x7FF)
    if op == 0x15:
        return Op(f"FSSET 0x{imm12:03x}")
    return Op(f"{FLAG_STATUS[op]} {vi(it)}, 0x{imm12:03x}", vi_write=it & 15,
              flag_read="status")


def lower_branch(op: int, word: int, pc: int, it: int, is_: int) -> Op:
    target = branch_target(word, pc)
    if op == 0x20:
        return Op(f"B {target:04X}", branch=True, target=target)
    if op == 0x21:
        return Op(f"BAL {vi(it)}, {target:04X}", vi_write=it & 15,
                  branch=True, target=target)
    if op == 0x24:
        return Op(f"JR {vi(is_)}", vi_reads=(is_ & 15,), branch=True)
    if op == 0x25:
        return Op(f"JALR {vi(it)}, {vi(is_)}", vi_reads=(is_ & 15,),
                  vi_write=it & 15, branch=True)
    if op in COND_TWO:
        return Op(f"{COND_TWO[op]} {vi(it)}, {vi(is_)}, {target:04X}",
                  vi_reads=(is_ & 15, it & 15), branch=True, target=target)
    return Op(f"{COND_ONE[op]} {vi(is_)}, {target:04X}", vi_reads=(is_ & 15,),
              branch=True, target=target)


def lower_ialu(word: int, it: int, is_: int) -> Op:
    funct = word & 0x3F
    id_ = (word >> 6) & 0x1F
    if funct in IALU:
        return Op(f"{IALU[funct]} {vi(id_)}, {vi(is_)}, {vi(it)}",
                  vi_reads=(is_ & 15, it & 15), vi_write=id_ & 15)
    imm5 = id_ - 0x20 if id_ & 0x10 else id_
    return Op(f"IADDI {vi(it)}, {vi(is_)}, {imm5}", vi_reads=(is_ & 15,),
              vi_write=it & 15)


def lower_transfer(sub: int, mask: int, it: int, is_: int) -> Op:
    if sub == 0x33C and mask == 0:
        return Op("NOP")
    if sub == 0x33C:
        return Op(f"MOVE.{dest(mask)} {vf(it)}, {vf(is_)}",
                  vf_reads=((is_, mask),), vf_write=(it, mask))
    if sub == 0x33D:
        rotated = (mask >> 1) | ((mask & 1) << 3)
        return Op(f"MR32.{dest(mask)} {vf(it)}, {vf(is_)}",
                  vf_reads=((is_, rotated),), vf_write=(it, mask))
    if sub in (0x37C, 0x37E):
        address = f"({vi(is_)}++)" if sub == 0x37C else f"(--{vi(is_)})"
        name = "LQI" if sub == 0x37C else "LQD"
        return Op(f"{name}.{dest(mask)} {vf(it)}, {address}",
                  vf_write=(it, mask), vi_reads=(is_ & 15,), vi_write=is_ & 15)
    address = f"({vi(it)}++)" if sub == 0x37D else f"(--{vi(it)})"
    name = "SQI" if sub == 0x37D else "SQD"
    return Op(f"{name}.{dest(mask)} {vf(is_)}, {address}",
              vf_reads=((is_, mask),), vi_reads=(it & 15,), vi_write=it & 15)


def lower_fdiv(sub: int, it: int, is_: int, fsf: int, ftf: int) -> Op:
    if sub == 0x3BF:
        return Op("WAITQ")
    source = ((is_, field_mask(fsf)),)
    divisor = ((it, field_mask(ftf)),)
    if sub == 0x3BD:
        return Op(f"SQRT Q, {vf(it)}{FIELDS[ftf]}", vf_reads=divisor,
                  q_write=True)
    name = "DIV" if sub == 0x3BC else "RSQRT"
    return Op(f"{name} Q, {vf(is_)}{FIELDS[fsf]}, {vf(it)}{FIELDS[ftf]}",
              vf_reads=source + divisor, q_write=True)


def lower_efu(sub: int, is_: int, fsf: int) -> Op:
    if sub == 0x7BF:
        return Op("WAITP")
    if sub in EFU_FIELD:
        return Op(f"{EFU_FIELD[sub]} P, {vf(is_)}{FIELDS[fsf]}",
                  vf_reads=((is_, field_mask(fsf)),), p_write=True)
    name, mask = EFU_VECTOR[sub]
    return Op(f"{name} P, {vf(is_)}", vf_reads=((is_, mask),), p_write=True)


def lower_misc(sub: int, mask: int, it: int, is_: int, fsf: int) -> Op:
    if sub == 0x3FC:
        return Op(f"MTIR {vi(it)}, {vf(is_)}{FIELDS[fsf]}",
                  vf_reads=((is_, field_mask(fsf)),), vi_write=it & 15)
    if sub == 0x3FD:
        return Op(f"MFIR.{dest(mask)} {vf(it)}, {vi(is_)}",
                  vf_write=(it, mask), vi_reads=(is_ & 15,))
    if sub == 0x3FE:
        return Op(f"ILWR.{dest(mask)} {vi(it)}, ({vi(is_)})",
                  vi_reads=(is_ & 15,), vi_write=it & 15)
    if sub == 0x3FF:
        return Op(f"ISWR.{dest(mask)} {vi(it)}, ({vi(is_)})",
                  vi_reads=(is_ & 15, it & 15))
    if sub in (0x43C, 0x43D):
        name = "RNEXT" if sub == 0x43C else "RGET"
        return Op(f"{name}.{dest(mask)} {vf(it)}, R", vf_write=(it, mask))
    if sub in (0x43E, 0x43F):
        name = "RINIT" if sub == 0x43E else "RXOR"
        return Op(f"{name} R, {vf(is_)}{FIELDS[fsf]}",
                  vf_reads=((is_, field_mask(fsf)),))
    if sub == 0x67C:
        return Op(f"MFP.{dest(mask)} {vf(it)}, P", vf_write=(it, mask),
                  p_read=True)
    if sub in (0x6BC, 0x6BD):
        name = "XTOP" if sub == 0x6BC else "XITOP"
        return Op(f"{name} {vi(it)}", vi_write=it & 15)
    if sub == 0x6FC:
        return Op(f"XGKICK {vi(is_)}", vi_reads=(is_ & 15,))
    return Op(f"?LS{sub:03X}")


def lower_special(word: int, mask: int, it: int, is_: int) -> Op:
    if (word & 0x3F) in IALU or (word & 0x3F) == 0x32:
        return lower_ialu(word, it, is_)
    sub = word & 0x7FF
    fsf = (word >> 21) & 3
    ftf = (word >> 23) & 3
    if sub in (0x33C, 0x33D, 0x37C, 0x37D, 0x37E, 0x37F):
        return lower_transfer(sub, mask, it, is_)
    if 0x3BC <= sub <= 0x3BF:
        return lower_fdiv(sub, it, is_, fsf, ftf)
    if sub in EFU_FIELD or sub in EFU_VECTOR or sub == 0x7BF:
        return lower_efu(sub, is_, fsf)
    return lower_misc(sub, mask, it, is_, fsf)


def decode_lower(word: int, pc: int) -> Op:
    op = (word >> 25) & 0x7F
    mask = (word >> 21) & 0xF
    it = (word >> 16) & 0x1F
    is_ = (word >> 11) & 0x1F
    if op in (0x00, 0x01, 0x04, 0x05):
        return lower_memory(op, word, mask, it, is_)
    if op in (0x08, 0x09):
        imm15 = ((word >> 10) & 0x7800) | (word & 0x7FF)
        name = "IADDIU" if op == 0x08 else "ISUBIU"
        return Op(f"{name} {vi(it)}, {vi(is_)}, 0x{imm15:x}",
                  vi_reads=(is_ & 15,), vi_write=it & 15)
    if 0x10 <= op <= 0x1C and op != 0x19:
        return lower_flags(op, word, it, is_)
    if op in (0x20, 0x21, 0x24, 0x25) or op in COND_TWO or op in COND_ONE:
        return lower_branch(op, word, pc, it, is_)
    if op == 0x40:
        return lower_special(word, mask, it, is_)
    return Op(f"?L{op:02X}")


def loi(word: int) -> Op:
    value = struct.unpack("<f", struct.pack("<I", word))[0]
    return Op(f"LOI {value!r} (0x{word:08X})")


def decode_pair(lower_word: int, upper_word: int, pc: int) -> Pair:
    lower = loi(lower_word) if upper_word >> 31 else decode_lower(lower_word, pc)
    return Pair(pc, lower_word, upper_word, decode_upper(upper_word), lower)


def disasm(code: bytes, base: int) -> list[Pair]:
    return [decode_pair(*struct.unpack_from("<II", code, offset), base + offset)
            for offset in range(0, len(code) - 7, 8)]
