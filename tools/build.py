import argparse
import collections
import os
import shutil
import struct
import sys
import zlib
from dataclasses import dataclass
from pathlib import Path
from typing import Iterator

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from clipmap import SECTOR, clip_spans, map_entries
from gamedata import stream_table, stream_tables
from pss import swap_audio
from pssdata import data_payload, write_payload
from siren import IsoSource, load_tbl
from sldi import decompress
from sldi_patch import patch
from soundlist import BGM, EXST_SIZE, VOICES, records, table_name

DATA_START = 90000
TBL_LBA = 15000
STAGES = list(range(1, 33))
SPECIAL_STAGE = 79
SPECIAL_STR = 33
KEEP_ES_AUDIO = {"movie\\title00.pss", "movie\\title01.pss", "movie\\title02.pss"}
CRC_SIZE_FIELD = 0x14
CRC_FIELD = 0x18


class DirSource:
    def __init__(self, root: Path) -> None:
        self.root = root

    def read(self, name: str) -> bytes:
        return (self.root / name.replace("\\", "/")).read_bytes()


@dataclass
class Replacement:
    name: str
    data: bytes
    jp_audio: bool = False
    jp_payload: bool = False
    parts: list[tuple[int, int, str, int]] | None = None


def gamedata_crc(data: bytes) -> int:
    size = struct.unpack_from("<I", data, CRC_SIZE_FIELD)[0]
    zeroed = bytearray(data[:size])
    zeroed[CRC_FIELD:CRC_FIELD + 4] = bytes(4)
    return zlib.crc32(zeroed) ^ 0xFFFFFFFF


def crc_changes(original: bytes, changes: dict[int, int]) -> dict[int, int]:
    data = bytearray(original)
    for pos, value in changes.items():
        data[pos] = value
    crc = struct.pack("<I", gamedata_crc(bytes(data)))
    return {CRC_FIELD + k: crc[k] for k in range(4)}


def sound_info_changes(es_out: bytes, jp_out: bytes, mappings) -> tuple[dict[int, int], collections.Counter]:
    source_of = {m.entry.name: m.source for m in mappings if m.method not in ("none", "keep-es")}
    changes: dict[int, int] = {}
    stats: collections.Counter = collections.Counter()
    for ctype in (VOICES, BGM):
        jp_exst = {table_name(r.name, ctype): r.exst for r in records(jp_out, ctype)}
        for r in records(es_out, ctype):
            source = source_of.get(table_name(r.name, ctype))
            if source is None or source not in jp_exst:
                stats["exst-missing"] += 1
                continue
            jp_block = jp_out[jp_exst[source]:jp_exst[source] + EXST_SIZE]
            for k, byte in enumerate(jp_block):
                if es_out[r.exst + k] != byte:
                    changes[r.exst + k] = byte
            stats["exst"] += 1
    return changes, stats


def stage_sources(nn: int) -> tuple[str, int]:
    if nn == SPECIAL_STAGE:
        return "data\\sc79.pac", SPECIAL_STR
    return f"movie\\data{nn:02d}.pss", nn


def build_stage(es, jp, nn: int, log) -> tuple[bytes, bytes, str, collections.Counter, list[tuple[int, int, str, int]]]:
    container, strn = stage_sources(nn)
    str_name = f"str\\str{strn:02d}.bin"
    es_container = es.read(container)
    jp_container = jp.read(container)
    es_blob = es_container if nn == SPECIAL_STAGE else data_payload(es_container)
    jp_blob = jp_container if nn == SPECIAL_STAGE else data_payload(jp_container)
    es_out = decompress(es_blob)
    jp_out = decompress(jp_blob)
    es_str = es.read(str_name)
    jp_str = jp.read(str_name)
    es_tables = stream_tables(es_out)
    jp_tables = stream_tables(jp_out)
    if len(es_tables) != 1 or len(jp_tables) != 1:
        raise RuntimeError(f"stage {nn}: expected one stream table, got {len(es_tables)}/{len(jp_tables)}")
    _, es_entries = stream_table(es_out, es_tables[0])
    _, jp_entries = stream_table(jp_out, jp_tables[0])
    mappings = map_entries(es_entries, jp_entries, es_str, jp_str)
    new_str = bytearray(jp_str)
    parts: list[tuple[int, int, str, int]] = [(0, len(jp_str), "jp", 0)]
    es_spans = clip_spans(es_entries, len(es_str) // SECTOR)
    appended: dict[int, int] = {}
    changes: dict[int, int] = {}
    stats: collections.Counter = collections.Counter()
    for m in mappings:
        stats[m.method] += 1
        sector = m.sector
        if m.method == "keep-es":
            if m.entry.sector not in appended:
                a, b = es_spans[m.entry.sector]
                appended[m.entry.sector] = len(new_str) // SECTOR
                parts.append((len(new_str), (b - a) * SECTOR, "es", a * SECTOR))
                new_str += es_str[a * SECTOR:b * SECTOR]
            sector = appended[m.entry.sector]
            log(f"    keep ES clip {m.entry.name} -> sector {sector}")
        if m.method == "none":
            continue
        for k, byte in enumerate(struct.pack("<i", sector)):
            changes[m.entry.slot + k] = byte
    exst_changes, exst_stats = sound_info_changes(es_out, jp_out, mappings)
    changes.update(exst_changes)
    stats.update(exst_stats)
    changes.update(crc_changes(es_out, changes))
    new_blob, pstats = patch(es_blob, changes)
    log(f"  stage {nn:02d}: {dict(stats)} patch={pstats}")
    if nn == SPECIAL_STAGE:
        return new_blob, bytes(new_str), str_name, stats, parts
    target = bytearray(es_container)
    write_payload(target, new_blob)
    swap_audio(target, jp_container)
    return bytes(target), bytes(new_str), str_name, stats, parts


def store(build_dir: Path, name: str, data: bytes) -> Path:
    path = build_dir / name.replace("\\", "/")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return path


def replacements(es, jp, entries, fmv_only: bool, log) -> Iterator[Replacement]:
    done: set[str] = set()
    for nn in ([] if fmv_only else STAGES + [SPECIAL_STAGE]):
        container, _ = stage_sources(nn)
        data, new_str, str_name, _, parts = build_stage(es, jp, nn, log)
        done.update((container, str_name))
        yield Replacement(container, data, jp_audio=nn != SPECIAL_STAGE, jp_payload=nn != SPECIAL_STAGE)
        yield Replacement(str_name, new_str, parts=parts)
    for e in entries:
        name = e.name
        if not name.startswith("movie\\") or name in done or name in KEEP_ES_AUDIO:
            continue
        target = bytearray(es.read(name))
        diff = swap_audio(target, jp.read(name))
        log(f"  {name}: audio swapped (jp-es {diff:+.3f}s)")
        yield Replacement(name, bytes(target), jp_audio=True)


def build_replacements(es, jp, build_dir: Path, entries, fmv_only: bool, log) -> dict[str, Path]:
    return {r.name: store(build_dir, r.name, r.data) for r in replacements(es, jp, entries, fmv_only, log)}


def build_iso(es_iso: Path, out_iso: Path, replacements: dict[str, Path], log) -> None:
    files, header, entries = load_tbl(es_iso)
    tbl_file = next(f for f in files if f.path.upper().endswith("SIREN.TBL"))
    data_end = max(e.lba + (e.size + SECTOR - 1) // SECTOR for e in entries)
    shutil.copyfile(es_iso, out_iso)
    with es_iso.open("rb") as src, out_iso.open("r+b") as dst:
        src.seek(tbl_file.lba * SECTOR)
        tbl = bytearray(b ^ 0xFF for b in src.read(tbl_file.size))
        lba = DATA_START
        for e in entries:
            if e.name in replacements:
                data = replacements[e.name].read_bytes()
            else:
                src.seek(e.lba * SECTOR)
                data = src.read(e.size)
            sectors = (len(data) + SECTOR - 1) // SECTOR
            dst.seek(lba * SECTOR)
            dst.write(data + bytes(sectors * SECTOR - len(data)))
            struct.pack_into("<II", tbl, header["entries_offset"] + e.index * header["entry_size"], lba, len(data))
            lba += sectors
        if lba > data_end:
            raise RuntimeError(f"new data ends at {lba}, beyond original {data_end}")
        dst.seek(lba * SECTOR)
        remaining = (data_end - lba) * SECTOR
        while remaining:
            chunk = min(remaining, 1 << 24)
            dst.write(bytes(chunk))
            remaining -= chunk
        dst.seek(tbl_file.lba * SECTOR)
        dst.write(bytes(b ^ 0xFF for b in tbl))
    log(f"data area: {DATA_START}..{lba} of {data_end} sectors ({(data_end - lba) * SECTOR / 1048576:.1f} MB spare)")


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--es-iso", required=True)
    parser.add_argument("--jp-iso")
    parser.add_argument("--es-dir")
    parser.add_argument("--jp-dir")
    parser.add_argument("--build-dir", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--fmv-only", action="store_true")
    args = parser.parse_args()
    es_iso = Path(args.es_iso)
    out_iso = Path(args.out)
    out_iso.parent.mkdir(parents=True, exist_ok=True)
    _, _, entries = load_tbl(es_iso)
    log = lambda msg: print(msg, flush=True)
    if not args.jp_dir and not args.jp_iso:
        parser.error("give --jp-iso or --jp-dir")
    es = DirSource(Path(args.es_dir)) if args.es_dir else IsoSource(es_iso)
    jp = DirSource(Path(args.jp_dir)) if args.jp_dir else IsoSource(Path(args.jp_iso))
    built = build_replacements(es, jp, Path(args.build_dir), entries, args.fmv_only, log)
    build_iso(es_iso, out_iso, built, log)


if __name__ == "__main__":
    main()
