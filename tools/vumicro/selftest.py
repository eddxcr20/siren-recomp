import struct
from dataclasses import dataclass

from .recomp import default_entries, function

LOWER_NOP = 0x8000033C
UPPER_NOP = 0x000002FF
E_BIT = 1 << 30
XYZW = 0xF


@dataclass(frozen=True)
class Program:
    name: str
    words: tuple[tuple[int, int], ...]

    def image(self) -> bytes:
        return b"".join(struct.pack("<II", lo, up) for lo, up in self.words)


def upper(funct: int, fd: int, fs: int, ft: int) -> int:
    return (XYZW << 21) | (ft << 16) | (fs << 11) | (fd << 6) | funct


def iaddiu(it: int, is_: int, imm: int) -> int:
    return (0x08 << 25) | (it << 16) | (is_ << 11) | imm


def isubiu(it: int, is_: int, imm: int) -> int:
    return (0x09 << 25) | (it << 16) | (is_ << 11) | imm


def jump(op: int, it: int, is_: int, pc: int, target: int) -> int:
    return ((op << 25) | (it << 16) | (is_ << 11)
            | (((target - pc - 8) // 8) & 0x7FF))


ADD = 0x28
MUL = 0x2A
NOP = (LOWER_NOP, UPPER_NOP)

PROGRAMS = (
    Program("vu_rc_stop", (
        (LOWER_NOP, upper(ADD, 3, 1, 2)),
        (iaddiu(5, 0, 7), UPPER_NOP | E_BIT),
        (iaddiu(6, 0, 3), UPPER_NOP),
        NOP)),
    Program("vu_rc_loop", (
        (iaddiu(1, 1, 1), UPPER_NOP),
        (jump(0x20, 0, 0, 0x08, 0x00), UPPER_NOP),
        (LOWER_NOP, upper(ADD, 4, 4, 1)))),
    Program("vu_rc_leave", (
        (LOWER_NOP, upper(ADD, 3, 1, 2)),
        (iaddiu(5, 0, 7), UPPER_NOP))),
    Program("vu_rc_call", (
        (jump(0x21, 15, 0, 0x00, 0x20), UPPER_NOP),
        (iaddiu(2, 0, 5), UPPER_NOP),
        (iaddiu(3, 2, 1), UPPER_NOP | E_BIT),
        NOP,
        (iaddiu(4, 0, 9), upper(MUL, 5, 1, 2)),
        ((0x24 << 25) | (15 << 11), UPPER_NOP),
        (iaddiu(4, 4, 1), UPPER_NOP))),
    Program("vu_rc_count", (
        (iaddiu(1, 0, 3), UPPER_NOP),
        (isubiu(1, 1, 1), UPPER_NOP),
        NOP,
        (jump(0x29, 0, 1, 0x18, 0x08), UPPER_NOP),
        (iaddiu(2, 2, 1), UPPER_NOP),
        (iaddiu(3, 0, 1), UPPER_NOP | E_BIT),
        NOP)),
)


def words_array(program: Program) -> list[str]:
    flat = [f"0x{w:08X}u," for pair in program.words for w in pair]
    rows = ["    " + " ".join(flat[i:i + 4]) for i in range(0, len(flat), 4)]
    return [f"static const u32 {program.name}_words[{len(flat)}] = {{",
            *rows, "};"]


def entries_array(program: Program) -> list[str]:
    starts = default_entries(program.image())
    listed = ", ".join(f"0x{pc:04X}u" for pc in starts)
    return [f"static const u16 {program.name}_entries[{len(starts)}] = "
            f"{{{listed}}};"]


def include() -> str:
    lines = ["/* vumicro selftest: programas de los contratos del VU1 "
             "recompilado en --vu-test */",
             "#pragma GCC diagnostic push",
             '#pragma GCC diagnostic ignored "-Wunused-but-set-variable"']
    for program in PROGRAMS:
        image = program.image()
        lines += ["", *words_array(program), *entries_array(program), "",
                  function(f"{program.name}_run", image,
                           default_entries(image)).rstrip("\n")]
    return "\n".join(lines + ["", "#pragma GCC diagnostic pop"]) + "\n"
