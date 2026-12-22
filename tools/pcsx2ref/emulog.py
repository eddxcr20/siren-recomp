import re
from typing import NamedTuple

CD_READ = re.compile(
    r"^(?:\[\s*(?P<t>[\d.]+)\]\s*)?(?:CD|Dvd)Read: "
    r"Reading Sector (?P<lba>\d+) \((?P<n>\d+) Blocks of Size \d+\)")


class CdRead(NamedTuple):
    time: float | None
    lba: int
    sectors: int


def cd_reads(text: str) -> list[CdRead]:
    reads: list[CdRead] = []
    for line in text.splitlines():
        m = CD_READ.match(line)
        if m:
            t = float(m["t"]) if m["t"] else None
            reads.append(CdRead(t, int(m["lba"]), int(m["n"])))
    return reads
