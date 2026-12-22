from dataclasses import dataclass
from itertools import count
from typing import Callable, Dict, List, Optional, Union

from .r5900 import (CAT_BRANCH, CAT_BRANCH_LIKELY, CAT_JUMP, CAT_JUMPR,
                    CAT_STORE, CAT_SYSCALL, CAT_TRAP, Insn)

WINDOW = 32
MAX_CASES = 4096
SP = 29
RA = 31
MASK = 0xFFFFFFFF
STORE_SIZES = {"SB": 1, "SH": 2, "SW": 4, "SWL": 4, "SWR": 4, "SWC1": 4,
               "SD": 8, "SDL": 8, "SDR": 8}
NO_GPR_WRITE = (CAT_STORE, CAT_BRANCH, CAT_BRANCH_LIKELY, CAT_JUMP, CAT_JUMPR,
                CAT_TRAP, CAT_SYSCALL)
MOVES = ("ADDU", "DADDU", "OR")


@dataclass(frozen=True)
class Const:
    value: int


@dataclass(frozen=True)
class Scaled:
    index: int
    shift: int
    base: int = 0


@dataclass(frozen=True)
class Loaded:
    address: int
    index: int
    shift: int


Value = Union[Const, Scaled, Loaded, None]


def _add(a: Value, b: Value) -> Value:
    if isinstance(a, Const) and isinstance(b, Const):
        return Const((a.value + b.value) & MASK)
    if isinstance(a, Scaled) and isinstance(b, Const):
        return Scaled(a.index, a.shift, (a.base + b.value) & MASK)
    if isinstance(a, Const) and isinstance(b, Scaled):
        return _add(b, a)
    return None


class _Tracker:
    def __init__(self):
        self._tokens = count(1)
        self._token: Dict[int, int] = {}
        self._value: Dict[int, Value] = {}
        self._slots: Dict[int, int] = {}
        self.bounds: Dict[int, int] = {}

    def token_of(self, reg: int) -> int:
        if reg == 0:
            return 0
        if reg not in self._token:
            self._token[reg] = next(self._tokens)
        return self._token[reg]

    def value_of(self, reg: int) -> Value:
        if reg == 0:
            return Const(0)
        return self._value.get(reg)

    def _write(self, reg: int, value: Value = None, token: Optional[int] = None):
        if reg == 0:
            return
        self._token[reg] = next(self._tokens) if token is None else token
        if value is None:
            self._value.pop(reg, None)
            return
        self._value[reg] = value

    def _move(self, dst: int, src: int):
        self._write(dst, self.value_of(src), self.token_of(src))

    def _call(self):
        self._token.clear()
        self._value.clear()

    def _store(self, ins: Insn):
        if ins.rs != SP:
            return
        size = STORE_SIZES.get(ins.name, 16)
        for off in [o for o in self._slots if o + 4 > ins.simm and o < ins.simm + size]:
            del self._slots[off]
        if ins.name == "SW":
            self._slots[ins.simm] = self.token_of(ins.rt)

    def _load_word(self, ins: Insn):
        if ins.rs == SP:
            token = self._slots.setdefault(ins.simm, next(self._tokens))
            self._write(ins.rt, None, token)
            return
        base = self.value_of(ins.rs)
        if isinstance(base, Scaled):
            loaded = Loaded((base.base + ins.simm) & MASK, base.index, base.shift)
            self._write(ins.rt, loaded)
            return
        self._write(ins.rt, None)

    def step(self, ins: Insn):
        name = ins.name
        if name == "LUI":
            self._write(ins.rt, Const((ins.imm << 16) & MASK))
        elif name in ("ADDIU", "DADDIU"):
            self._write(ins.rt, _add(self.value_of(ins.rs), Const(ins.simm & MASK)))
        elif name == "ORI":
            base = self.value_of(ins.rs)
            self._write(ins.rt, Const(base.value | ins.imm)
                        if isinstance(base, Const) else None)
        elif name == "SLL":
            self._write(ins.rd, Scaled(self.token_of(ins.rt), ins.sa))
        elif name in MOVES and ins.rt == 0:
            self._move(ins.rd, ins.rs)
        elif name in MOVES and ins.rs == 0:
            self._move(ins.rd, ins.rt)
        elif name in ("ADDU", "DADDU"):
            self._write(ins.rd, _add(self.value_of(ins.rs), self.value_of(ins.rt)))
        elif name == "SLTIU":
            if 0 < ins.simm <= MAX_CASES:
                self.bounds[self.token_of(ins.rs)] = ins.simm
            self._write(ins.rt, None)
        elif name == "LW":
            self._load_word(ins)
        elif ins.cat == CAT_STORE:
            self._store(ins)
        elif ins.writes_ra or name == "JALR":
            self._call()
        elif ins.cat not in NO_GPR_WRITE:
            self._write(ins.rd if ins.op in (0x00, 0x1C) else ins.rt, None)


def find_jump_table(insns: Dict[int, Insn], word: Callable[[int], int],
                    in_text: Callable[[int], bool], jr_addr: int,
                    window: int = WINDOW) -> Optional[List[int]]:
    jump = insns.get(jr_addr)
    if jump is None or jump.name != "JR" or jump.rs == RA:
        return None
    tracker = _Tracker()
    for a in range(jr_addr - 4 * window, jr_addr, 4):
        ins = insns.get(a)
        if ins is None:
            tracker = _Tracker()
            continue
        tracker.step(ins)
    target = tracker.value_of(jump.rs)
    if not isinstance(target, Loaded) or target.shift != 2:
        return None
    cases = tracker.bounds.get(target.index)
    if cases is None:
        return None
    entries = [word((target.address + 4 * i) & MASK) for i in range(cases)]
    if any(e & 3 or not in_text(e) for e in entries):
        return None
    return entries
