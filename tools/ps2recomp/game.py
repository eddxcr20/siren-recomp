import json
from dataclasses import dataclass
from typing import List, Tuple


@dataclass(frozen=True)
class GameConfig:
    text_ranges: List[Tuple[int, int]]
    seed_prologues: bool
    find_switches: bool
    seed_data_pointers: bool
    seed_code_pointers: bool
    seed_symbols: bool


def _range(pair) -> Tuple[int, int]:
    lo, hi = (int(v, 0) for v in pair)
    if lo >= hi or lo & 3 or hi & 3:
        raise ValueError("invalid text range %s..%s" % tuple(pair))
    return lo, hi


def load(path: str) -> GameConfig:
    with open(path) as fp:
        raw = json.load(fp)
    ranges = sorted(_range(pair) for pair in raw.get("text_ranges", ()))
    return GameConfig(text_ranges=ranges,
                      seed_prologues=bool(raw.get("seed_prologues", False)),
                      find_switches=bool(raw.get("find_switches", False)),
                      seed_data_pointers=bool(raw.get("seed_data_pointers", False)),
                      seed_code_pointers=bool(raw.get("seed_code_pointers", False)),
                      seed_symbols=bool(raw.get("seed_symbols", False)))
