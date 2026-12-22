import struct
import sys

REGS = ["zero", "at", "v0", "v1", "a0", "a1", "a2", "a3", "t0", "t1", "t2", "t3", "t4", "t5", "t6", "t7",
        "s0", "s1", "s2", "s3", "s4", "s5", "s6", "s7", "t8", "t9", "k0", "k1", "gp", "sp", "fp", "ra"]

I_OPS = {0x08: "addi", 0x09: "addiu", 0x0A: "slti", 0x0B: "sltiu", 0x0C: "andi", 0x0D: "ori", 0x0E: "xori",
         0x18: "daddi", 0x19: "daddiu"}
MEM_OPS = {0x20: "lb", 0x21: "lh", 0x23: "lw", 0x24: "lbu", 0x25: "lhu", 0x27: "lwu", 0x37: "ld", 0x1E: "lq",
           0x28: "sb", 0x29: "sh", 0x2B: "sw", 0x3F: "sd", 0x1F: "sq", 0x31: "lwc1", 0x39: "swc1"}
BR_OPS = {0x04: "beq", 0x05: "bne", 0x14: "beql", 0x15: "bnel", 0x06: "blez", 0x07: "bgtz", 0x16: "blezl", 0x17: "bgtzl"}
R_OPS = {0x00: "sll", 0x02: "srl", 0x03: "sra", 0x04: "sllv", 0x06: "srlv", 0x07: "srav", 0x08: "jr", 0x09: "jalr",
         0x0A: "movz", 0x0B: "movn", 0x10: "mfhi", 0x12: "mflo", 0x18: "mult", 0x19: "multu", 0x1A: "div", 0x1B: "divu",
         0x20: "add", 0x21: "addu", 0x22: "sub", 0x23: "subu", 0x24: "and", 0x25: "or", 0x26: "xor", 0x27: "nor",
         0x2A: "slt", 0x2B: "sltu", 0x2D: "daddu", 0x2F: "dsubu", 0x38: "dsll", 0x3A: "dsrl", 0x3B: "dsra",
         0x3C: "dsll32", 0x3E: "dsrl32", 0x3F: "dsra32", 0x14: "dsllv", 0x16: "dsrlv"}


def sx(v: int) -> int:
    return v - 0x10000 if v & 0x8000 else v


def disasm(word: int, pc: int) -> str:
    op = word >> 26
    rs = (word >> 21) & 31
    rt = (word >> 16) & 31
    rd = (word >> 11) & 31
    sa = (word >> 6) & 31
    fn = word & 63
    imm = word & 0xFFFF
    if word == 0:
        return "nop"
    if op == 0:
        name = R_OPS.get(fn, f"r?{fn:#x}")
        if fn in (0x00, 0x02, 0x03, 0x38, 0x3A, 0x3B, 0x3C, 0x3E, 0x3F):
            return f"{name} {REGS[rd]}, {REGS[rt]}, {sa}"
        if fn in (0x04, 0x06, 0x07, 0x14, 0x16):
            return f"{name} {REGS[rd]}, {REGS[rt]}, {REGS[rs]}"
        if fn == 0x08:
            return f"jr {REGS[rs]}"
        if fn == 0x09:
            return f"jalr {REGS[rd]}, {REGS[rs]}"
        if fn in (0x10, 0x12):
            return f"{name} {REGS[rd]}"
        if fn in (0x18, 0x19, 0x1A, 0x1B):
            return f"{name} {REGS[rd]}, {REGS[rs]}, {REGS[rt]}"
        return f"{name} {REGS[rd]}, {REGS[rs]}, {REGS[rt]}"
    if op == 0x0F:
        return f"lui {REGS[rt]}, {imm:#x}"
    if op in I_OPS:
        val = imm if op in (0x0C, 0x0D, 0x0E) else sx(imm)
        return f"{I_OPS[op]} {REGS[rt]}, {REGS[rs]}, {val:#x}" if val >= 0 else f"{I_OPS[op]} {REGS[rt]}, {REGS[rs]}, -{-val:#x}"
    if op in MEM_OPS:
        return f"{MEM_OPS[op]} {REGS[rt]}, {sx(imm)}({REGS[rs]})"
    if op in BR_OPS:
        target = pc + 4 + (sx(imm) << 2)
        if op in (0x06, 0x07, 0x16, 0x17):
            return f"{BR_OPS[op]} {REGS[rs]}, {target:#x}"
        return f"{BR_OPS[op]} {REGS[rs]}, {REGS[rt]}, {target:#x}"
    if op == 0x01:
        names = {0: "bltz", 1: "bgez", 2: "bltzl", 3: "bgezl", 16: "bltzal", 17: "bgezal"}
        return f"{names.get(rt, 'regimm?')} {REGS[rs]}, {pc + 4 + (sx(imm) << 2):#x}"
    if op in (0x02, 0x03):
        target = (pc & 0xF0000000) | ((word & 0x3FFFFFF) << 2)
        return f"{'j' if op == 2 else 'jal'} {target:#x}"
    if op == 0x1C:
        return f"mmi {word:#010x}"
    return f"op{op:#x} {word:#010x}"


def main() -> None:
    path, file_base, vaddr_base, start, count = sys.argv[1], int(sys.argv[2], 0), int(sys.argv[3], 0), int(sys.argv[4], 0), int(sys.argv[5], 0)
    data = open(path, "rb").read()
    for i in range(count):
        pc = start + i * 4
        off = pc - vaddr_base + file_base
        word = struct.unpack_from("<I", data, off)[0]
        print(f"{pc:08x}: {word:08x}  {disasm(word, pc)}")


if __name__ == "__main__":
    main()
