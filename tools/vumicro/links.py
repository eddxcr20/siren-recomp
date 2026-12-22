from collections import deque
from dataclasses import dataclass

from .decode import Pair
from .pipeline import I_BIT, decode

SP = 14
DEPTH = 64
LIMIT = 1 << 16
FIELDS = (8, 4, 2, 1)
E_BIT = 1 << 30
LINKS = {0x21, 0x25}
INDIRECT = {0x24, 0x25}
UNCONDITIONAL = {0x20, 0x21}
PC_MASK = 16 * 1024 - 8

Slot = tuple[str, int, int]


@dataclass(frozen=True)
class Set:
    reg: int
    value: int


@dataclass(frozen=True)
class Copy:
    reg: int
    source: int


@dataclass(frozen=True)
class Load:
    reg: int
    slot: Slot


@dataclass(frozen=True)
class Store:
    slot: Slot
    source: int


@dataclass(frozen=True)
class Clobber:
    slot: Slot


@dataclass(frozen=True)
class Shift:
    by: int


@dataclass(frozen=True)
class Kill:
    reg: int


@dataclass(frozen=True)
class Use:
    reg: int


Effect = Set | Copy | Load | Store | Clobber | Shift | Kill | Use
Writes = (Set, Copy, Load, Kill)


def signed(value: int, bits: int) -> int:
    value &= (1 << bits) - 1
    if value >> (bits - 1):
        return value - (1 << bits)
    return value


def fields(mask: int) -> list[int]:
    return [field for field in FIELDS if mask & field]


def slot(base: int, offset: int, field: int) -> Slot | None:
    if base == 0:
        return ("a", offset & 0x3FF, field)
    if base == SP:
        return ("s", offset, field)
    return None


def copy(reg: int, source: int) -> list[Effect]:
    if source == 0:
        return [Set(reg, 0)]
    return [Copy(reg, source)]


def load(base: int, offset: int, mask: int, reg: int) -> list[Effect]:
    picked = fields(mask)
    where = slot(base, offset, picked[0]) if len(picked) == 1 else None
    if where is None:
        return []
    return [Load(reg, where)]


def store(base: int, offset: int, mask: int, reg: int) -> list[Effect]:
    return [Store(where, reg) for where in
            (slot(base, offset, field) for field in fields(mask))
            if where is not None]


def clobber(base: int, offset: int, mask: int) -> list[Effect]:
    return [Clobber(where) for where in
            (slot(base, offset, field) for field in fields(mask))
            if where is not None]


def add_immediate(reg: int, base: int, value: int) -> list[Effect]:
    if reg == SP and base == SP:
        return [Shift(value)]
    if base == 0:
        return [Set(reg, value & 0xFFFF)]
    if value == 0:
        return copy(reg, base)
    return []


def special(lo: int, it: int, is_: int, mask: int) -> list[Effect]:
    low6 = lo & 0x3F
    sub = lo & 0x7FF
    id_ = (lo >> 6) & 0x1F
    if low6 in (0x30, 0x35) and 0 in (is_, it):
        return copy(id_, it if is_ == 0 else is_)
    if low6 == 0x31 and it == 0:
        return copy(id_, is_)
    if low6 == 0x32:
        return add_immediate(it, is_, signed(lo >> 6, 5))
    if sub == 0x37F and it == SP:
        return [Shift(-1)] + clobber(SP, 0, mask)
    if sub == 0x37D and it == SP:
        return clobber(SP, 0, mask) + [Shift(1)]
    if sub == 0x37E and is_ == SP:
        return [Shift(-1)]
    if sub == 0x37C and is_ == SP:
        return [Shift(1)]
    if sub == 0x3FF:
        return store(is_, 0, mask, it)
    if sub == 0x3FE:
        return load(is_, 0, mask, it)
    return []


def lower_effects(lo: int, pc: int) -> list[Effect]:
    op = (lo >> 25) & 0x7F
    it = (lo >> 16) & 0x1F
    is_ = (lo >> 11) & 0x1F
    mask = (lo >> 21) & 0xF
    used: list[Effect] = [Use(is_)] if op in INDIRECT else []
    if op in LINKS:
        return used + [Set(it, (pc + 16) // 8)]
    if op in (0x08, 0x09):
        value = ((lo >> 10) & 0x7800) | (lo & 0x7FF)
        return used + add_immediate(it, is_, value if op == 0x08 else -value)
    if op == 0x04:
        return load(is_, signed(lo, 11), mask, it)
    if op == 0x05:
        return store(is_, signed(lo, 11), mask, it)
    if op == 0x01:
        return clobber(it, signed(lo, 11), mask)
    if op == 0x40:
        return special(lo, it, is_, mask)
    return used


def effects(pair: Pair) -> tuple[Effect, ...]:
    if pair.upper_word & I_BIT:
        return ()
    found = [Kill(SP) if isinstance(e, Writes) and e.reg == SP else e
             for e in lower_effects(pair.lower_word, pair.pc)
             if not (isinstance(e, Writes) and e.reg == 0)]
    written = {e.reg for e in found if isinstance(e, Writes)}
    written |= {SP for e in found if isinstance(e, Shift)}
    viw = decode(pair.lower_word, pair.upper_word).l_viw
    return tuple(found + [Kill(reg) for reg in range(1, 16)
                          if viw >> reg & 1 and reg not in written])


def keep(offset: int, by: int) -> bool:
    return abs(offset) <= DEPTH and not (by > 0 and offset < 0)


def shifted(slots: dict[Slot, int], by: int) -> dict[Slot, int]:
    moved = {}
    for (kind, offset, field), value in slots.items():
        if kind != "s":
            moved[(kind, offset, field)] = value
            continue
        if keep(offset - by, by):
            moved[(kind, offset - by, field)] = value
    return moved


def assign(table: dict, key, value: int | None) -> None:
    if value is None:
        table.pop(key, None)
        return
    table[key] = value


def apply(regs: dict[int, int], slots: dict[Slot, int],
          found: tuple[Effect, ...]) -> tuple[dict[int, int], dict[Slot, int]]:
    regs, slots = dict(regs), dict(slots)
    for effect in found:
        match effect:
            case Set(reg, value):
                regs[reg] = value
            case Copy(reg, source):
                assign(regs, reg, regs.get(source))
            case Load(reg, where):
                assign(regs, reg, slots.get(where))
            case Store(where, source):
                assign(slots, where, regs.get(source))
            case Clobber(where):
                slots.pop(where, None)
            case Shift(by):
                slots = shifted(slots, by)
            case Kill(reg):
                regs.pop(reg, None)
                if reg == SP:
                    slots = {k: v for k, v in slots.items() if k[0] != "s"}
    return regs, slots


def lower_op(pair: Pair) -> int:
    return (pair.lower_word >> 25) & 0x7F


def branch_targets(branch: Pair, returns: tuple[int, ...]) -> tuple[int, ...]:
    op = lower_op(branch)
    if op in INDIRECT:
        return tuple(returns)
    if op in UNCONDITIONAL:
        return (branch.lower.target,)
    return (branch.lower.target, branch.pc + 16)


def successors(listing: list[Pair], returns: tuple[int, ...]) -> dict[int, tuple[int, ...]]:
    size = len(listing) * 8
    found = {}
    for index, pair in enumerate(listing):
        before = listing[index - 1] if index else None
        after = (pair.pc + 8,) if pair.pc + 8 < size else ()
        if before is not None and before.upper_word & E_BIT:
            found[pair.pc] = ()
            continue
        if before is None or not before.lower.branch:
            found[pair.pc] = after
            continue
        targets = branch_targets(before, returns)
        found[pair.pc] = tuple(t for t in targets if t < size) + after
    return found


def backward(live: set[int], found: tuple[Effect, ...],
             wanted: frozenset[int]) -> set[int]:
    for effect in reversed(found):
        match effect:
            case Use(reg):
                live.add(reg)
            case Set(reg) | Load(reg) | Kill(reg):
                live.discard(reg)
            case Copy(reg, source):
                if reg in live:
                    live.discard(reg)
                    live.add(source)
            case Store(where, source):
                if where[2] in wanted:
                    live.add(source)
    live.discard(0)
    live.discard(SP)
    return live


def solve(listing: list[Pair], found: dict[int, tuple[Effect, ...]],
          succ: dict[int, tuple[int, ...]],
          wanted: frozenset[int]) -> dict[int, frozenset[int]]:
    live = {pair.pc: frozenset() for pair in listing}
    changed = True
    while changed:
        changed = False
        for pair in reversed(listing):
            out: set[int] = set()
            for pc in succ[pair.pc]:
                out |= live[pc]
            new = frozenset(backward(out, found[pair.pc], wanted))
            if new != live[pair.pc]:
                live[pair.pc] = new
                changed = True
    return live


def loaded_fields(listing: list[Pair], found: dict[int, tuple[Effect, ...]],
                  succ: dict[int, tuple[int, ...]],
                  live: dict[int, frozenset[int]]) -> frozenset[int]:
    picked = set()
    for pair in listing:
        out = set().union(*(live[pc] for pc in succ[pair.pc]))
        picked |= {e.slot[2] for e in found[pair.pc]
                   if isinstance(e, Load) and e.reg in out}
    return frozenset(picked)


def live_links(listing: list[Pair],
               returns: tuple[int, ...]) -> dict[int, frozenset[int]]:
    found = {pair.pc: effects(pair) for pair in listing}
    succ = successors(listing, returns)
    wanted: frozenset[int] = frozenset()
    while True:
        live = solve(listing, found, succ, wanted)
        more = wanted | loaded_fields(listing, found, succ, live)
        if more == wanted:
            return live
        wanted = more


class Analysis:
    def __init__(self, listing: list[Pair], returns: tuple[int, ...], limit: int):
        self.size = len(listing) * 8
        self.by_pc = {pair.pc: pair for pair in listing}
        self.found = {pair.pc: effects(pair) for pair in listing}
        self.live = live_links(listing, returns)
        self.limit = limit
        self.seen: set[tuple] = set()
        self.work: deque[tuple] = deque()
        self.known: dict[int, set[int]] = {}
        self.unknown: set[int] = set()

    def visit(self, pc: int, regs: dict[int, int], slots: dict[Slot, int]) -> None:
        if pc >= self.size:
            return
        live = self.live[pc]
        key = (pc, tuple(sorted((r, v) for r, v in regs.items() if r in live)),
               tuple(sorted(slots.items())))
        if key in self.seen:
            return
        self.seen.add(key)
        self.work.append(key)

    def run(self) -> dict[int, frozenset[int] | None]:
        while self.work:
            if len(self.seen) > self.limit:
                return {}
            self.step(*self.work.popleft())
        if len(self.seen) > self.limit:
            return {}
        return {pc: None if pc in self.unknown else frozenset(self.known[pc])
                for pc in sorted(self.known.keys() | self.unknown)}

    def step(self, pc: int, regs: tuple, slots: tuple) -> None:
        pair = self.by_pc[pc]
        before = dict(regs)
        now, mem = apply(before, dict(slots), self.found[pc])
        if pair.upper_word & E_BIT:
            return
        if not pair.lower.branch:
            self.visit(pc + 8, now, mem)
            return
        now, mem = apply(now, mem, self.found[pc + 8])
        op = lower_op(pair)
        if op in INDIRECT:
            self.jump(pc, before.get((pair.lower_word >> 11) & 0x1F), now, mem)
            return
        self.visit(pair.lower.target, now, mem)
        if op not in UNCONDITIONAL:
            self.visit(pc + 16, now, mem)

    def jump(self, pc: int, value: int | None, regs: dict[int, int],
             slots: dict[Slot, int]) -> None:
        if value is None:
            self.unknown.add(pc)
            return
        target = (value * 8) & PC_MASK
        self.known.setdefault(pc, set()).add(target)
        self.visit(target, regs, slots)


def jump_targets(listing: list[Pair], returns: tuple[int, ...], entries: list[int],
                 limit: int = LIMIT) -> dict[int, frozenset[int] | None]:
    analysis = Analysis(listing, returns, limit)
    for pc in entries:
        analysis.visit(pc, {}, {})
    return analysis.run()
