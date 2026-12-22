from dataclasses import dataclass

from .decode import Pair


@dataclass(frozen=True)
class Report:
    lower_feeds_upper: tuple[Pair, ...]
    both_write_vf: tuple[Pair, ...]
    branch_reads_fresh_vi: tuple[tuple[Pair, Pair], ...]
    flag_reads: tuple[Pair, ...]
    q_reads: tuple[Pair, ...]
    p_reads: tuple[Pair, ...]


def written_vf(pair: Pair) -> tuple[int, int] | None:
    write = pair.lower.vf_write
    return write if write and write[0] != 0 else None


def lower_feeds_upper(pair: Pair) -> bool:
    write = written_vf(pair)
    return bool(write) and any(reg == write[0] and mask & write[1]
                               for reg, mask in pair.upper.vf_reads)


def both_write_vf(pair: Pair) -> bool:
    write = written_vf(pair)
    upper = pair.upper.vf_write
    return bool(write) and upper is not None and upper[0] == write[0]


def reads_fresh_vi(prev: Pair, pair: Pair) -> bool:
    written = prev.lower.vi_write
    return (pair.lower.branch and bool(written)
            and written in pair.lower.vi_reads)


def scan(listing: list[Pair]) -> Report:
    return Report(
        tuple(p for p in listing if lower_feeds_upper(p)),
        tuple(p for p in listing if both_write_vf(p)),
        tuple((prev, p) for prev, p in zip(listing, listing[1:])
              if reads_fresh_vi(prev, p)),
        tuple(p for p in listing if p.lower.flag_read),
        tuple(p for p in listing if p.upper.q_read),
        tuple(p for p in listing if p.lower.p_read))
