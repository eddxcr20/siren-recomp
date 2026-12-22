from collections import deque
from dataclasses import dataclass, field

from .decode import Pair, disasm
from .links import jump_targets
from .pipeline import I_BIT, Dec, Pipeline, decode

E_BIT = 1 << 30
UNCONDITIONAL = {0x20, 0x21}
INDIRECT = {0x24, 0x25}
LINKS = {0x21, 0x25}
IADDIU = 0x08
EMPTY = Pipeline().key()


@dataclass(frozen=True)
class Names:
    fmac: tuple[str, ...]
    fdiv: str | None
    efu: str | None


@dataclass(frozen=True)
class Live:
    fmac: tuple[tuple[str, int, int, int, int, int, int], ...]
    fdiv: tuple[str, int] | None
    efu: tuple[str, int] | None
    ialu: tuple[tuple[int, int], ...]


@dataclass(frozen=True)
class Moves:
    fmac: tuple[tuple[str, str], ...]
    fdiv: tuple[str, str] | None
    efu: tuple[str, str] | None


@dataclass
class Exit:
    kind: str
    pc: int = 0
    taken: int | None = None
    taken_pc: int = 0
    fall: int | None = None
    fall_pc: int = 0
    targets: dict[int, int] = field(default_factory=dict)
    moves: Moves = Moves((), None, None)


@dataclass
class PairPlan:
    pc: int
    lo: int
    up: int
    dec: Dec
    cycles: int
    published: tuple[tuple[str, int], ...]
    q: str | None
    p: str | None
    vib_store: int | None
    pushed: str | None
    fdiv: str | None
    efu: str | None


@dataclass
class Version:
    index: int
    pc: int
    key: tuple
    entry_names: Names
    pairs: list[PairPlan] = field(default_factory=list)
    exit: Exit = field(default_factory=lambda: Exit("leave"))
    live_at_exit: Live = Live((), None, None, ())


@dataclass
class Plan:
    size: int
    versions: list[Version]
    entry: dict[int, int]
    returns: tuple[int, ...]


def lower_op(pair: Pair) -> int:
    return (pair.lower_word >> 25) & 0x7F


def entry_names(key: tuple) -> Names:
    fmac, fdiv, efu, _, _ = key
    return Names(tuple(f"e{k}" for k in range(len(fmac))),
                 "fq" if fdiv is not None else None,
                 "fp" if efu is not None else None)


def live(pipe: Pipeline) -> Live:
    c = pipe.cycle
    return Live(tuple((e.tag, e.start - c, e.flags, e.reg_up, e.mask_up,
                       e.reg_lo, e.mask_lo) for e in pipe.fmac),
                None if pipe.fdiv is None
                else (pipe.fdiv.tag, pipe.fdiv.start + pipe.fdiv.lat - c),
                None if pipe.efu is None
                else (pipe.efu.tag, pipe.efu.start + pipe.efu.lat - c),
                tuple((e.start + e.lat - c, e.vi) for e in pipe.ialu
                      if e.start + e.lat > c))


def moves(state: Live) -> Moves:
    return Moves(tuple((f"e{k}", e[0]) for k, e in enumerate(state.fmac)),
                 ("fq", state.fdiv[0]) if state.fdiv else None,
                 ("fp", state.efu[0]) if state.efu else None)


class Planner:
    def __init__(self, image: bytes, entries: list[int]):
        self.listing = disasm(image, 0)
        self.size = len(image)
        self.by_pc = {pair.pc: pair for pair in self.listing}
        self.returns = tuple(sorted(self.links() | self.loaded_links()))
        self.targets = jump_targets(self.listing, self.returns, entries)
        self.versions: list[Version] = []
        self.index: dict[tuple[int, tuple], int] = {}
        self.work: deque[int] = deque()

    def links(self) -> set[int]:
        return {pair.pc + 16 for pair in self.listing
                if pair.lower.branch and lower_op(pair) in LINKS
                and pair.pc + 16 < self.size}

    def loaded_links(self) -> set[int]:
        jump_regs = {(pair.lower_word >> 11) & 0x1F for pair in self.listing
                     if pair.lower.branch and lower_op(pair) in INDIRECT}
        found = set()
        for pair in self.listing:
            word = pair.lower_word
            if pair.upper_word & I_BIT or lower_op(pair) != IADDIU:
                continue
            if (word >> 11) & 0x1F or (word >> 16) & 0x1F not in jump_regs:
                continue
            target = (((word >> 10) & 0x7800) | (word & 0x7FF)) * 8
            if target < self.size:
                found.add(target)
        return found

    def version_at(self, pc: int, key: tuple) -> int | None:
        if pc >= self.size:
            return None
        found = self.index.get((pc, key))
        if found is not None:
            return found
        number = len(self.versions)
        self.index[(pc, key)] = number
        self.versions.append(Version(number, pc, key, entry_names(key)))
        self.work.append(number)
        return number

    def run(self) -> None:
        while self.work:
            self.build(self.versions[self.work.popleft()])

    def build(self, version: Version) -> None:
        names = version.entry_names
        pipe = Pipeline.from_key(version.key, list(names.fmac), names.fdiv, names.efu)
        vib = version.key[4][0] if version.key[4] else 0
        pc = version.pc
        while True:
            if pc >= self.size:
                self.finish(version, pipe, Exit("leave", pc))
                return
            pair = self.by_pc[pc]
            vib = self.emit(version, pipe, pair, vib)
            if pair.lower.branch:
                vib = self.emit(version, pipe, self.by_pc[pc + 8], vib)
                self.finish(version, pipe, self.branch_exit(pair, pipe))
                return
            if pair.upper_word & E_BIT:
                self.emit(version, pipe, self.by_pc[pc + 8], vib)
                self.finish(version, pipe, Exit("stop", pc + 16))
                return
            pc += 8

    def emit(self, version: Version, pipe: Pipeline, pair: Pair, vib: int) -> int:
        tag = f"v{version.index}p{len(version.pairs)}"
        step = pipe.step(pair.lower_word, pair.upper_word, tag)
        store = step.vib_before[0] if step.vib_before[0] != vib else None
        version.pairs.append(PairPlan(
            pair.pc, pair.lower_word, pair.upper_word,
            decode(pair.lower_word, pair.upper_word), step.stall + 1,
            step.published, step.q, step.p, store,
            tag if step.pushed else None, tag if step.fdiv_issued else None,
            tag if step.efu_issued else None))
        return step.vib_after[0]

    def branch_exit(self, pair: Pair, pipe: Pipeline) -> Exit:
        key = pipe.key()
        op = lower_op(pair)
        if op in INDIRECT:
            known = self.targets.get(pair.pc)
            pcs = self.returns if known is None else sorted(known)
            targets = {pc: self.version_at(pc, key) for pc in pcs}
            return Exit("jump", targets={pc: v for pc, v in targets.items()
                                         if v is not None})
        target = pair.lower.target
        if op in UNCONDITIONAL:
            taken = self.version_at(target, key)
            if taken is None:
                return Exit("leave", target)
            return Exit("goto", taken=taken, taken_pc=target)
        after = pair.pc + 16
        return Exit("cond", taken=self.version_at(target, key), taken_pc=target,
                    fall=self.version_at(after, key), fall_pc=after)

    def finish(self, version: Version, pipe: Pipeline, out: Exit) -> None:
        state = live(pipe)
        out.moves = moves(state)
        version.exit = out
        version.live_at_exit = state


def plan(image: bytes, entries: list[int]) -> Plan:
    starts = sorted(set(entries))
    planner = Planner(image, starts)
    entry = {}
    for pc in starts:
        found = planner.version_at(pc, EMPTY)
        if found is not None:
            entry[pc] = found
    planner.run()
    return Plan(planner.size, planner.versions, entry, planner.returns)
