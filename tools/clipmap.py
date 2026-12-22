import hashlib
import re
from dataclasses import dataclass

from gamedata import StreamEntry

SECTOR = 0x800
VARIANT = re.compile(r"_(\d)([a-z])\.svag$")


@dataclass
class Mapping:
    entry: StreamEntry
    method: str
    source: str
    sector: int


def clip_spans(entries: list[StreamEntry], total_sectors: int) -> dict[int, tuple[int, int]]:
    starts = sorted({e.sector for e in entries if e.sector >= 0})
    ends = starts[1:] + [total_sectors]
    return dict(zip(starts, zip(starts, ends)))


def trimmed(data: bytes, span: tuple[int, int]) -> bytes:
    raw = data[span[0] * SECTOR:span[1] * SECTOR]
    end = len(raw)
    while end >= 16 and not any(raw[end - 14:end]):
        end -= 16
    return raw[:end]


def content_key(data: bytes, span: tuple[int, int]) -> str:
    return hashlib.sha1(trimmed(data, span)).hexdigest()


def plain_name(name: str) -> str:
    return name.replace("vc\\s_", "vc\\", 1)


def map_entries(es_entries: list[StreamEntry], jp_entries: list[StreamEntry],
                es_str: bytes, jp_str: bytes) -> list[Mapping]:
    es_spans = clip_spans(es_entries, len(es_str) // SECTOR)
    jp_spans = clip_spans(jp_entries, len(jp_str) // SECTOR)
    jp_by_name = {e.name: e for e in jp_entries if e.sector >= 0}
    jp_by_content = {content_key(jp_str, jp_spans[e.sector]): e for e in jp_entries if e.sector >= 0}
    result: list[Mapping] = []
    for e in es_entries:
        if e.sector < 0:
            result.append(Mapping(e, "none", "", -1))
            continue
        key = plain_name(e.name)
        if key in jp_by_name:
            result.append(Mapping(e, "name", key, jp_by_name[key].sector))
            continue
        ck = content_key(es_str, es_spans[e.sector])
        if ck in jp_by_content:
            hit = jp_by_content[ck]
            result.append(Mapping(e, "content", hit.name, hit.sector))
            continue
        variant = VARIANT.sub(lambda m: f"_0{m.group(2)}.svag", key)
        if variant in jp_by_name:
            result.append(Mapping(e, "variant", variant, jp_by_name[variant].sector))
            continue
        result.append(Mapping(e, "keep-es", e.name, -2))
    used = {plain_name(e.name) for e in es_entries}
    for index, m in enumerate(result):
        if m.method != "keep-es" or index >= len(jp_entries):
            continue
        candidate = jp_entries[index]
        same_kind = VARIANT.search(candidate.name) and VARIANT.search(m.entry.name) and \
            VARIANT.search(candidate.name).group(2) == VARIANT.search(m.entry.name).group(2)
        if candidate.name not in used and candidate.sector >= 0 and same_kind:
            result[index] = Mapping(m.entry, "position", candidate.name, candidate.sector)
    renamed = {m.entry.name: m.source for m in result if m.method == "position"}
    for index, m in enumerate(result):
        if m.method != "keep-es":
            continue
        for sibling, source in renamed.items():
            if VARIANT.sub("", sibling) != VARIANT.sub("", m.entry.name):
                continue
            target = source[:-len(VARIANT.search(source).group(0))] + VARIANT.search(m.entry.name).group(0)
            if target in jp_by_name:
                result[index] = Mapping(m.entry, "sibling", target, jp_by_name[target].sector)
                break
    return result
