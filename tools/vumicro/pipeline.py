from dataclasses import dataclass, field

NONE, FMAC, FDIV, EFU, IALU, BRANCH = range(6)
FL_STATUS = 1 << 16
FL_MAC = 1 << 17
FL_CLIP = 1 << 18
I_BIT = 1 << 31
FMAC_LATENCY = 4

EFU_OPS = {0x73C: (False, 11), 0x73D: (False, 18), 0x73E: (False, 18),
           0x73F: (False, 24), 0x77C: (False, 54), 0x77D: (False, 54),
           0x77E: (False, 12), 0x7BC: (True, 12), 0x7BD: (True, 18),
           0x7BE: (True, 12), 0x7FC: (True, 29), 0x7FD: (True, 54),
           0x7FE: (True, 44)}


@dataclass
class Dec:
    u_pipe: int = NONE
    u_w: int = 0
    u_wm: int = 0
    u_r0: int = 0
    u_r0m: int = 0
    u_r1: int = 0
    u_r1m: int = 0
    u_flags: int = 0
    u_clip: int = 0
    l_pipe: int = NONE
    l_w: int = 0
    l_wm: int = 0
    l_r0: int = 0
    l_r0m: int = 0
    l_r1: int = 0
    l_r1m: int = 0
    l_clip: int = 0
    l_cycles: int = 0
    l_q: int = 0
    l_p: int = 0
    l_nop: int = 0
    l_flags: int = 0
    l_vir: int = 0
    l_viw: int = 0
    backup: int | None = None


def decode_upper(d: Dec, up: int) -> None:
    f = up & 0x3F
    dest = (up >> 21) & 0xF
    ft = (up >> 16) & 0x1F
    fs = (up >> 11) & 0x1F
    fd = (up >> 6) & 0x1F
    bcm = 8 >> (up & 3)
    d.u_pipe = FMAC
    d.u_flags = FL_MAC
    if (f & 0x3C) == 0x3C:
        sub = (up & 3) | ((up >> 4) & 0x7C)
        if sub < 0x10 or 0x18 <= sub < 0x1C:
            d.u_r0, d.u_r0m, d.u_r1, d.u_r1m = fs, dest, ft, bcm
            return
        if sub < 0x18 or sub == 0x1D:
            d.u_w, d.u_wm, d.u_r0, d.u_r0m = ft, dest, fs, dest
            d.u_flags = 0
            return
        if sub == 0x1F:
            d.u_r0, d.u_r0m, d.u_r1, d.u_r1m = fs, 0xE, ft, 1
            d.u_flags = FL_CLIP
            d.u_clip = 1
            return
        if sub in (0x1C, 0x1E) or 0x20 <= sub < 0x28:
            d.u_r0, d.u_r0m = fs, dest
            return
        if sub in (0x28, 0x29, 0x2A, 0x2C, 0x2D):
            d.u_r0, d.u_r0m, d.u_r1, d.u_r1m = fs, dest, ft, dest
            return
        if sub == 0x2E:
            d.u_r0, d.u_r0m, d.u_r1, d.u_r1m = fs, 0xE, ft, 0xE
            return
        d.u_pipe = NONE
        d.u_flags = 0
        return
    if f >= 0x30:
        d.u_pipe = NONE
        d.u_flags = 0
        return
    d.u_w, d.u_wm, d.u_r0, d.u_r0m = fd, dest, fs, dest
    if f < 0x1C:
        d.u_r1, d.u_r1m = ft, bcm
        if (f & 0x1C) in (0x10, 0x14):
            d.u_flags = 0
        return
    if f in (0x1D, 0x1F, 0x2B, 0x2F):
        d.u_flags = 0
    if f == 0x2E:
        d.u_wm, d.u_r0m, d.u_r1, d.u_r1m = 0xE, 0xE, ft, 0xE
        return
    if f >= 0x28:
        d.u_r1, d.u_r1m = ft, dest


def decode_lower_main(d: Dec, lo: int) -> bool:
    op = (lo >> 25) & 0x7F
    dest = (lo >> 21) & 0xF
    ft = (lo >> 16) & 0x1F
    fs = (lo >> 11) & 0x1F
    it = 1 << (ft & 15)
    is_ = 1 << (fs & 15)
    if op == 0x00:
        d.l_pipe, d.l_w, d.l_wm, d.l_vir = FMAC, ft, dest, is_
    elif op == 0x01:
        d.l_pipe, d.l_r0, d.l_r0m, d.l_vir = FMAC, fs, dest, it
    elif op == 0x04:
        d.l_pipe, d.l_cycles, d.l_viw, d.l_vir = IALU, 4, it, is_
    elif op == 0x05:
        d.l_pipe, d.l_vir = IALU, is_ | it
    elif op in (0x08, 0x09):
        d.l_pipe, d.l_viw, d.l_vir = IALU, it, is_
        d.backup = ft if ft else None
    elif op in (0x10, 0x12, 0x13):
        d.l_pipe, d.l_viw = FMAC, 1 << 1
    elif op == 0x11:
        d.l_pipe, d.l_flags, d.l_clip = FMAC, FL_CLIP, 1
    elif op in (0x14, 0x16, 0x17, 0x1C):
        d.l_pipe, d.l_viw = FMAC, it
    elif op == 0x15:
        d.l_pipe, d.l_flags = FMAC, FL_STATUS
    elif op in (0x18, 0x1A, 0x1B):
        d.l_pipe, d.l_viw, d.l_vir = FMAC, it, is_
    elif op == 0x20:
        d.l_pipe = BRANCH
    elif op == 0x21:
        d.l_pipe, d.l_viw = BRANCH, it
    elif op == 0x24:
        d.l_pipe, d.l_vir = BRANCH, is_
    elif op == 0x25:
        d.l_pipe, d.l_vir, d.l_viw = BRANCH, is_, it
    elif op in (0x28, 0x29):
        d.l_pipe, d.l_vir = BRANCH, is_ | it
    elif op in (0x2C, 0x2D, 0x2E, 0x2F):
        d.l_pipe, d.l_vir = BRANCH, is_
    return op == 0x40


def decode_lower_special(d: Dec, lo: int) -> None:
    dest = (lo >> 21) & 0xF
    ft = (lo >> 16) & 0x1F
    fs = (lo >> 11) & 0x1F
    fd = (lo >> 6) & 0x1F
    fsm = 8 >> ((lo >> 21) & 3)
    ftm = 8 >> ((lo >> 23) & 3)
    it = 1 << (ft & 15)
    is_ = 1 << (fs & 15)
    low6 = lo & 0x3F
    sub = lo & 0x7FF
    if low6 in (0x30, 0x31, 0x34, 0x35):
        d.l_pipe, d.l_viw, d.l_vir = IALU, 1 << ((lo >> 6) & 15), is_ | it
        d.backup = fd if fd else None
        return
    if low6 == 0x32:
        d.l_pipe, d.l_viw, d.l_vir = IALU, it, is_
        d.backup = ft if ft else None
        return
    if sub == 0x33C:
        d.l_pipe = FMAC if ft else NONE
        d.l_w, d.l_wm, d.l_r0, d.l_r0m = ft, dest, fs, dest
        d.l_nop = int(dest == 0)
    elif sub == 0x33D:
        d.l_pipe, d.l_w, d.l_wm = FMAC, ft, dest
        d.l_r0, d.l_r0m = fs, ((dest >> 1) | (dest << 3)) & 0xF
    elif sub in (0x37C, 0x37E):
        d.l_pipe, d.l_w, d.l_wm, d.l_vir, d.l_viw = FMAC, ft, dest, is_, is_
        d.backup = fs
    elif sub in (0x37D, 0x37F):
        d.l_pipe, d.l_r0, d.l_r0m, d.l_vir, d.l_viw = FMAC, fs, dest, it, it
        d.backup = ft
    elif sub == 0x3BC:
        d.l_pipe, d.l_r0, d.l_r0m, d.l_r1, d.l_r1m = FDIV, fs, fsm, ft, ftm
        d.l_cycles, d.l_q = 7, 1
    elif sub == 0x3BD:
        d.l_pipe, d.l_r1, d.l_r1m, d.l_cycles, d.l_q = FDIV, ft, ftm, 7, 1
    elif sub == 0x3BE:
        d.l_pipe, d.l_r0, d.l_r0m, d.l_r1, d.l_r1m = FDIV, fs, fsm, ft, ftm
        d.l_cycles, d.l_q = 13, 1
    elif sub == 0x3BF:
        d.l_pipe = FDIV
    elif sub == 0x3FC:
        d.l_pipe, d.l_r0, d.l_r0m, d.l_viw = FMAC, fs, fsm, it
        d.backup = ft if ft else None
    elif sub == 0x3FD:
        d.l_pipe, d.l_w, d.l_wm, d.l_vir = FMAC, ft, dest, is_
    elif sub == 0x3FE:
        d.l_pipe, d.l_cycles, d.l_viw, d.l_vir = IALU, 4, it, is_
    elif sub == 0x3FF:
        d.l_pipe, d.l_vir = IALU, is_ | it
    elif sub in (0x43C, 0x43D, 0x67C):
        d.l_pipe, d.l_w, d.l_wm = FMAC, ft, dest
    elif sub in (0x43E, 0x43F):
        d.l_pipe, d.l_r0, d.l_r0m = FMAC, fs, fsm
    elif sub in (0x6BC, 0x6BD):
        d.l_pipe, d.l_viw = IALU, it
    elif sub in EFU_OPS:
        by_field, cycles = EFU_OPS[sub]
        d.l_pipe, d.l_r0, d.l_r0m = EFU, fs, fsm if by_field else dest
        d.l_cycles, d.l_p = cycles, 1
    elif sub == 0x7BF:
        d.l_pipe = EFU


def decode(lo: int, up: int) -> Dec:
    d = Dec()
    decode_upper(d, up)
    if not up & I_BIT and decode_lower_main(d, lo):
        decode_lower_special(d, lo)
    return d


@dataclass
class FmacEntry:
    tag: str
    start: int
    flags: int = 0
    reg_up: int = 0
    mask_up: int = 0
    reg_lo: int = 0
    mask_lo: int = 0


@dataclass
class Unit:
    tag: str
    start: int
    lat: int


@dataclass
class Ialu:
    start: int
    lat: int
    vi: int


@dataclass
class Step:
    stall: int = 0
    published: tuple[tuple[str, int], ...] = ()
    q: str | None = None
    p: str | None = None
    vib_before: tuple[int, int] = (0, 0)
    vib_after: tuple[int, int] = (0, 0)
    pushed: bool = False
    fdiv_issued: bool = False
    efu_issued: bool = False


@dataclass
class Pipeline:
    cycle: int = 0
    fmac: list[FmacEntry] = field(default_factory=list)
    fdiv: Unit | None = None
    efu: Unit | None = None
    ialu: list[Ialu] = field(default_factory=list)
    vib_cycles: int = 0
    vib_reg: int = 0

    def stall_on(self, reg: int, mask: int) -> None:
        if not reg:
            return
        for e in self.fmac:
            done = e.start + FMAC_LATENCY
            if self.cycle >= done:
                continue
            if ((e.reg_up == reg and e.mask_up & mask)
                    or (e.reg_lo == reg and e.mask_lo & mask)):
                self.cycle = done

    def lower_stalls(self, d: Dec) -> None:
        if d.l_pipe in (FMAC, FDIV):
            self.stall_on(d.l_r0, d.l_r0m)
            self.stall_on(d.l_r1, d.l_r1m)
        if d.l_pipe == FDIV and self.fdiv and self.fdiv.start + self.fdiv.lat > self.cycle:
            self.cycle = self.fdiv.start + self.fdiv.lat
        if d.l_pipe == EFU:
            self.stall_on(d.l_r0, d.l_r0m)
            if self.efu:
                self.efu.lat -= 1
                if self.efu.start + self.efu.lat > self.cycle:
                    self.cycle = self.efu.start + self.efu.lat
        if d.l_pipe == BRANCH:
            for e in self.ialu:
                if self.cycle < e.start + e.lat and e.vi & d.l_vir:
                    self.cycle = e.start + e.lat

    def test_pipes(self, step: Step) -> None:
        published = []
        while self.fmac and self.cycle - self.fmac[0].start >= FMAC_LATENCY:
            e = self.fmac.pop(0)
            published.append((e.tag, e.flags))
        step.published = tuple(published)
        if self.fdiv and self.cycle - self.fdiv.start >= self.fdiv.lat:
            step.q = self.fdiv.tag
            self.fdiv = None
        if self.efu and self.cycle - self.efu.start >= self.efu.lat:
            step.p = self.efu.tag
            self.efu = None
        self.ialu = [e for e in self.ialu if self.cycle - e.start < e.lat]

    def vib_step(self, before: int) -> None:
        if not self.vib_cycles:
            return
        elapsed = self.cycle - before
        self.vib_cycles = 0 if elapsed >= self.vib_cycles else self.vib_cycles - elapsed

    def backup(self, reg: int) -> None:
        if self.vib_cycles and reg == self.vib_reg:
            self.vib_cycles = 2
            return
        self.vib_cycles = 2
        self.vib_reg = reg

    def push(self, d: Dec, tag: str) -> None:
        entry = FmacEntry(tag, self.cycle)
        if d.u_pipe == FMAC:
            entry.flags, entry.reg_up, entry.mask_up = d.u_flags, d.u_w, d.u_wm
        if d.l_pipe == FMAC:
            entry.flags |= d.l_flags
            entry.reg_lo, entry.mask_lo = d.l_w, d.l_wm
        self.fmac.append(entry)

    def step(self, lo: int, up: int, tag: str) -> Step:
        d = decode(lo, up)
        step = Step()
        self.cycle += 1
        before = self.cycle - 1
        if d.u_pipe == FMAC:
            self.stall_on(d.u_r0, d.u_r0m)
            self.stall_on(d.u_r1, d.u_r1m)
        if not up & I_BIT:
            self.lower_stalls(d)
        step.stall = self.cycle - before - 1
        self.test_pipes(step)
        self.vib_step(before)
        step.vib_before = (self.vib_cycles, self.vib_reg)
        if d.backup is not None:
            self.backup(d.backup)
        step.vib_after = (self.vib_cycles, self.vib_reg)
        step.pushed = d.u_pipe == FMAC or d.l_pipe == FMAC
        if step.pushed:
            self.push(d, tag)
        if d.l_pipe == FDIV and d.l_q:
            self.fdiv = Unit(tag, self.cycle, d.l_cycles)
            step.fdiv_issued = True
        if d.l_pipe == EFU and d.l_p:
            self.efu = Unit(tag, self.cycle, d.l_cycles)
            step.efu_issued = True
        if d.l_pipe == IALU and d.l_cycles:
            self.ialu.append(Ialu(self.cycle, d.l_cycles, d.l_viw))
        return step

    def live_fmac(self) -> list[str]:
        return [e.tag for e in self.fmac]

    def key(self) -> tuple:
        c = self.cycle
        fmac = tuple((e.start - c, e.flags, e.reg_up, e.mask_up, e.reg_lo, e.mask_lo)
                     for e in self.fmac)
        fdiv = None if self.fdiv is None else max(self.fdiv.start + self.fdiv.lat - c, 0)
        efu = None if self.efu is None else max(self.efu.start + self.efu.lat - c, 0)
        ialu = tuple((e.start + e.lat - c, e.vi) for e in self.ialu if e.start + e.lat > c)
        vib = (self.vib_cycles, self.vib_reg) if self.vib_cycles else None
        return fmac, fdiv, efu, ialu, vib

    @staticmethod
    def from_key(key: tuple, fmac_tags: list[str], fdiv_tag: str | None,
                 efu_tag: str | None) -> "Pipeline":
        fmac, fdiv, efu, ialu, vib = key
        pipe = Pipeline()
        pipe.fmac = [FmacEntry(tag, start, flags, ru, mu, rl, ml)
                     for tag, (start, flags, ru, mu, rl, ml) in zip(fmac_tags, fmac)]
        if fdiv is not None:
            pipe.fdiv = Unit(fdiv_tag or "", 0, fdiv)
        if efu is not None:
            pipe.efu = Unit(efu_tag or "", 0, efu)
        pipe.ialu = [Ialu(0, remaining, vi) for remaining, vi in ialu]
        if vib:
            pipe.vib_cycles, pipe.vib_reg = vib
        return pipe
