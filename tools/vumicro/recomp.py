from .decode import Pair, disasm
from .pipeline import FL_CLIP, FL_MAC, FL_STATUS, FMAC, I_BIT, Dec
from .versions import Live, Moves, PairPlan, Plan, Version, entry_names, plan

MICRO_SIZE = 16 * 1024
PC_MASK = MICRO_SIZE - 8
E_BIT = 1 << 30


class RecompError(ValueError):
    pass


def has_e(pair: Pair) -> bool:
    return bool(pair.upper_word & E_BIT)


def check(listing: list[Pair]) -> None:
    for index, pair in enumerate(listing):
        before = listing[index - 1] if index else None
        slot_of = before if before and before.lower.branch else None
        if slot_of and pair.lower.branch:
            raise RecompError(f"{pair.pc:04X}: salto en la ranura de retardo "
                              f"de {slot_of.pc:04X}")
        if slot_of and has_e(pair):
            raise RecompError(f"{pair.pc:04X}: bit E en la ranura de retardo "
                              f"de {slot_of.pc:04X}")
        if has_e(pair) and pair.lower.branch:
            raise RecompError(f"{pair.pc:04X}: bit E en un salto")
        if before and has_e(before) and pair.lower.branch:
            raise RecompError(f"{pair.pc:04X}: salto justo después del bit E "
                              f"de {before.pc:04X}")
        if index == len(listing) - 1 and (pair.lower.branch or has_e(pair)):
            raise RecompError(f"{pair.pc:04X}: el último par necesita el "
                              "siguiente")


def checked_listing(image: bytes) -> list[Pair]:
    if not image or len(image) % 8 or len(image) > MICRO_SIZE:
        raise RecompError(f"imagen de {len(image)} bytes: tienen que ser pares "
                          "completos dentro de la micro-memoria")
    listing = disasm(image, 0)
    check(listing)
    return listing


def default_entries(image: bytes) -> list[int]:
    listing = disasm(image, 0)
    return [0] + [pair.pc + 16 for pair in listing
                  if has_e(pair) and pair.pc + 16 < len(image)]


def label(index: int) -> str:
    return f"v{index}"


def publish(tag: str, flags: int) -> list[str]:
    lines = [f"    PS2_VU_RC_PUBLISH_CLIP({tag});"] if flags & FL_CLIP else []
    if flags & FL_STATUS:
        return lines + [f"    PS2_VU_RC_PUBLISH_STATUS({tag});"]
    if flags & FL_MAC:
        return lines + [f"    PS2_VU_RC_PUBLISH_MAC({tag});"]
    return lines + [f"    PS2_VU_RC_PUBLISH_PLAIN({tag});"]


def execute(step: PairPlan, branch: bool) -> list[str]:
    d: Dec = step.dec
    after = (step.pc + 8) & PC_MASK
    result = "rc_br = " if branch else "(void)"
    if step.up & I_BIT:
        return [f"    PS2_VU_RC_LOI(0x{step.up & 0x7FFFFFFF:08X}u, 0x{step.lo:08X}u);"]
    upper = f"    vu_upper(rc_vu, 0x{step.up:08X}u);"
    discard = bool(d.u_w and d.l_w == d.u_w) or bool(d.u_clip and d.l_clip)
    if discard:
        return [upper]
    if d.u_w and d.u_w in (d.l_r0, d.l_r1):
        return [f"    PS2_VU_RC_SAVED({d.u_w}, 0x{step.up:08X}u, 0x{step.lo:08X}u, "
                f"0x{after:04X}u, rc_br);"]
    if d.l_nop:
        return [upper]
    return [upper, f"    {result}vu_lower(rc_vu, 0x{step.lo:08X}u, 0x{after:04X}u);"]


def pair_lines(step: PairPlan, branch: bool) -> list[str]:
    lines = [f"    rc_vu->cycle += {step.cycles}u;"]
    if step.vib_store is not None:
        lines.append(f"    rc_vu->vib_cycles = {step.vib_store}u;")
    for tag, flags in step.published:
        lines += publish(tag, flags)
    if step.q:
        lines.append(f"    PS2_VU_RC_PUBLISH_Q({step.q});")
    if step.p:
        lines.append(f"    PS2_VU_RC_PUBLISH_P({step.p});")
    lines += execute(step, branch)
    if step.pushed:
        lines.append(f"    PS2_VU_RC_SNAP_FMAC({step.pushed});")
    if step.fdiv:
        lines.append(f"    PS2_VU_RC_SNAP_Q({step.fdiv});")
    if step.efu:
        lines.append(f"    PS2_VU_RC_SNAP_P({step.efu});")
    return lines


def move_lines(moves: Moves) -> list[str]:
    lines = [f"    PS2_VU_RC_MOVE_FMAC({to}, {old});"
             for to, old in moves.fmac if to != old]
    if moves.fdiv and moves.fdiv[0] != moves.fdiv[1]:
        lines.append(f"    PS2_VU_RC_MOVE_Q({moves.fdiv[0]}, {moves.fdiv[1]});")
    if moves.efu and moves.efu[0] != moves.efu[1]:
        lines.append(f"    PS2_VU_RC_MOVE_P({moves.efu[0]}, {moves.efu[1]});")
    return lines


def canonical(state: Live) -> Live:
    return Live(tuple((f"e{k}",) + entry[1:] for k, entry in enumerate(state.fmac)),
                ("fq", state.fdiv[1]) if state.fdiv else None,
                ("fp", state.efu[1]) if state.efu else None,
                state.ialu)


def materialize(state: Live, indent: str = "    ") -> list[str]:
    lines = []
    if state.fmac:
        lines.append(f"{indent}PS2_VU_RC_RING({len(state.fmac)}u);")
    for k, (tag, rel, flags, ru, mu, rl, ml) in enumerate(state.fmac):
        lines.append(f"{indent}PS2_VU_RC_FMAC({k}u, {tag}, {-rel}u, 0x{flags:05X}u, "
                     f"{ru}u, {mu}u, {rl}u, {ml}u);")
    if state.fdiv:
        lines.append(f"{indent}PS2_VU_RC_FDIV({state.fdiv[0]}, {state.fdiv[1]}u);")
    if state.efu:
        lines.append(f"{indent}PS2_VU_RC_EFU({state.efu[0]}, {state.efu[1]}u);")
    if state.ialu:
        lines.append(f"{indent}PS2_VU_RC_IALU_RING({len(state.ialu)}u);")
    for k, (remaining, vi) in enumerate(state.ialu):
        lines.append(f"{indent}PS2_VU_RC_IALU({k}u, {remaining}u, 0x{vi:04X}u);")
    return lines


def entry_state(version: Version) -> Live:
    fmac, fdiv, efu, ialu, _ = version.key
    names = entry_names(version.key)
    return Live(tuple((name,) + entry for name, entry in zip(names.fmac, fmac)),
                (names.fdiv, fdiv) if fdiv is not None else None,
                (names.efu, efu) if efu is not None else None,
                ialu)


def leave(state: Live, pc: str, indent: str = "    ") -> list[str]:
    return materialize(state, indent) + [f"{indent}PS2_VU_RC_LEAVE({pc});"]


def exit_lines(version: Version) -> list[str]:
    out = version.exit
    state = canonical(version.live_at_exit)
    lines = move_lines(out.moves)
    if out.kind == "stop":
        return lines + materialize(state) + [f"    PS2_VU_RC_STOP(0x{out.pc:04X}u);"]
    if out.kind == "leave":
        return lines + leave(state, f"0x{out.pc:04X}u")
    if out.kind == "goto":
        return lines + [f"    goto {label(out.taken)};"]
    if out.kind == "jump":
        cases = [f"    case 0x{pc:04X}u: goto {label(v)};"
                 for pc, v in sorted(out.targets.items())]
        return (lines + ["    switch ((u32)rc_tk & PS2_VU_RC_MASK) {", *cases,
                         "    default: break;", "    }"]
                + leave(state, "(u32)rc_tk & PS2_VU_RC_MASK"))
    if out.taken is None:
        lines += ["    if (rc_tk >= 0) {",
                  *leave(state, f"0x{out.taken_pc:04X}u", "        "), "    }"]
    else:
        lines.append(f"    if (rc_tk >= 0) goto {label(out.taken)};")
    if out.fall is None:
        return lines + leave(state, f"0x{out.fall_pc:04X}u")
    return lines + [f"    goto {label(out.fall)};"]


def version_lines(version: Version) -> list[str]:
    count = len(version.pairs)
    lines = [f"{label(version.index)}:",
             f"    if (PS2_UNLIKELY(rc_g + {count}u > rc_limit)) {{",
             *leave(entry_state(version), f"0x{version.pc:04X}u", "        "),
             "    }",
             f"    rc_g += {count}u;"]
    branch_at = count - 2 if version.exit.kind in ("cond", "jump") else -1
    for index, step in enumerate(version.pairs):
        lines += pair_lines(step, index == branch_at)
        if index == branch_at:
            lines.append("    rc_tk = rc_br;")
    return lines + exit_lines(version)


def declarations(p: Plan) -> list[str]:
    fmac: set[str] = set()
    q: set[str] = set()
    pp: set[str] = set()
    for version in p.versions:
        for state in (entry_state(version), canonical(version.live_at_exit)):
            fmac.update(entry[0] for entry in state.fmac)
            if state.fdiv:
                q.add(state.fdiv[0])
            if state.efu:
                pp.add(state.efu[0])
        for step in version.pairs:
            if step.pushed:
                fmac.add(step.pushed)
            if step.fdiv:
                q.add(step.fdiv)
            if step.efu:
                pp.add(step.efu)
    lines = [f"    PS2_VU_RC_FMAC_VAR({tag});" for tag in sorted(fmac)]
    lines += [f"    PS2_VU_RC_Q_VAR({tag});" for tag in sorted(q)]
    lines += [f"    PS2_VU_RC_P_VAR({tag});" for tag in sorted(pp)]
    return lines


def function(name: str, image: bytes, entries: list[int] | None = None) -> str:
    checked_listing(image)
    p = plan(image, default_entries(image) if entries is None else entries)
    slots = [f"&&{label(p.entry[pc])}," if pc in p.entry else "&&rc_none,"
             for pc in range(0, len(image), 8)]
    table = ["        " + " ".join(slots[i:i + 8]) for i in range(0, len(slots), 8)]
    lines = [f"static void {name}(ps2_vu *rc_vu, ps2_vu_exit *rc_st, "
             "u32 rc_limit) {",
             f"    static void *const rc_tab[{len(slots)}] = {{",
             *table,
             "    };",
             "    u32 rc_g = rc_st->guard;",
             "    s64 rc_br = -1, rc_tk = -1;",
             *declarations(p),
             "    if (!ps2_vu_rc_idle(rc_vu)) goto rc_none;",
             "    goto *rc_tab[rc_st->pc >> 3];",
             "rc_none:",
             "    goto rc_exit;"]
    for version in p.versions:
        lines += version_lines(version)
    lines += ["rc_exit:",
              "    rc_st->guard = rc_g;",
              "    (void)rc_br;",
              "    (void)rc_tk;",
              "}"]
    return "\n".join(lines) + "\n"


def image_lines(image: bytes) -> list[str]:
    return ["    " + " ".join(f"0x{b:02X}," for b in image[i:i + 16])
            for i in range(0, len(image), 16)]


def unit(name: str, image: bytes, source: str,
         entries: list[int] | None = None) -> str:
    starts = sorted(set(default_entries(image) if entries is None else entries))
    run = function(f"{name}_run", image, starts)
    listed = ", ".join(f"0x{pc:04X}u" for pc in starts)
    lines = [f"/* vumicro recomp: {source} */",
             "#define VU_EXEC_FN static inline __attribute__((always_inline))",
             '#include "ps2_vu_exec.h"',
             '#include "ps2_vu_recomp.h"',
             '#pragma GCC diagnostic ignored "-Wunused-but-set-variable"',
             "",
             f"static const u8 {name}_image[{len(image)}] "
             "__attribute__((aligned(16))) = {",
             *image_lines(image),
             "};",
             f"static const u16 {name}_entries[{len(starts)}] = {{{listed}}};",
             "",
             run,
             f"static const ps2_vu_recomp_prog {name}_prog = {{",
             f'    "{name}", {name}_image, {len(image)}u, {name}_run, '
             f"{name}_entries, {len(starts)}u}};",
             "",
             f"__attribute__((constructor)) static void {name}_register(void) {{",
             f"    ps2_vu1_recomp_register(&{name}_prog);",
             "}"]
    return "\n".join(lines) + "\n"
