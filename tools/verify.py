import argparse
import os
import struct
import sys
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from build import CRC_FIELD, KEEP_ES_AUDIO, SPECIAL_STAGE, STAGES, gamedata_crc, read, stage_sources
from clipmap import SECTOR, clip_spans, map_entries, trimmed
from gamedata import stream_table, stream_tables
from pss import read_body
from pssdata import data_payload
from siren import load_tbl
from sldi import decompress
from soundlist import BGM, EXST_SIZE, VOICES, records, table_name


class IsoFiles:
    def __init__(self, iso: Path) -> None:
        _, _, entries = load_tbl(iso)
        spans = sorted((e.lba, e.lba + (e.size + SECTOR - 1) // SECTOR, e.name) for e in entries)
        for (_, a1, an), (b0, _, bn) in zip(spans, spans[1:]):
            if a1 > b0:
                raise RuntimeError(f"overlap {an} / {bn}")
        self.iso = iso
        self.entries = {e.name: e for e in entries}

    def __iter__(self):
        return iter(self.entries)

    def __getitem__(self, name: str) -> bytes:
        e = self.entries[name]
        with self.iso.open("rb") as f:
            f.seek(e.lba * SECTOR)
            return f.read(e.size)

    def items(self):
        for name in self.entries:
            yield name, self[name]


def iso_files(iso: Path) -> IsoFiles:
    return IsoFiles(iso)


def check_stage(nn: int, es: Path, jp: Path, new: IsoFiles, problems: list[str]) -> None:
    container, strn = stage_sources(nn)
    str_name = f"str\\str{strn:02d}.bin"
    raw_new = new[container]
    blob_new = raw_new if nn == SPECIAL_STAGE else data_payload(raw_new)
    blob_es = read(es, container) if nn == SPECIAL_STAGE else data_payload(read(es, container))
    blob_jp = read(jp, container) if nn == SPECIAL_STAGE else data_payload(read(jp, container))
    out_new, out_es, out_jp = decompress(blob_new), decompress(blob_es), decompress(blob_jp)
    _, new_entries = stream_table(out_new, stream_tables(out_new)[0])
    _, es_entries = stream_table(out_es, stream_tables(out_es)[0])
    _, jp_entries = stream_table(out_jp, stream_tables(out_jp)[0])
    if struct.unpack_from("<I", out_es, CRC_FIELD)[0] != gamedata_crc(out_es):
        problems.append(f"stage {nn}: CRC function does not reproduce the original ES CRC")
    stored_crc = struct.unpack_from("<I", out_new, CRC_FIELD)[0]
    if stored_crc != gamedata_crc(out_new):
        problems.append(f"stage {nn}: SirenGameData CRC32 mismatch")
    es_str, jp_str, new_str = read(es, str_name), read(jp, str_name), new[str_name]
    mappings = map_entries(es_entries, jp_entries, es_str, jp_str)
    source_of = {m.entry.name: m.source for m in mappings if m.method not in ("none", "keep-es")}
    slots = {e.slot + k for e in es_entries for k in range(4)} | {CRC_FIELD + k for k in range(4)}
    for ctype in (VOICES, BGM):
        jp_exst = {table_name(r.name, ctype): r.exst for r in records(out_jp, ctype)}
        for r in records(out_new, ctype):
            slots |= set(range(r.exst, r.exst + EXST_SIZE))
            source = source_of.get(table_name(r.name, ctype))
            if source in jp_exst and out_new[r.exst:r.exst + EXST_SIZE] != out_jp[jp_exst[source]:jp_exst[source] + EXST_SIZE]:
                problems.append(f"stage {nn}: EXST of {r.name} does not match JP {source}")
    diffs = [i for i in range(len(out_es)) if out_es[i] != out_new[i]] if len(out_es) == len(out_new) else None
    if diffs is None:
        problems.append(f"stage {nn}: decompressed size changed")
        return
    stray = [d for d in diffs if d not in slots]
    if stray:
        problems.append(f"stage {nn}: {len(stray)} bytes changed outside stream table / EXST / CRC")
    jp_spans = clip_spans(jp_entries, len(jp_str) // SECTOR)
    es_spans = clip_spans(es_entries, len(es_str) // SECTOR)
    new_spans = clip_spans(new_entries, len(new_str) // SECTOR)
    for m, ne in zip(mappings, new_entries):
        if m.method == "none":
            continue
        got = trimmed(new_str, new_spans[ne.sector])
        if m.method == "keep-es":
            want = trimmed(es_str, es_spans[m.entry.sector])
        else:
            want = trimmed(jp_str, jp_spans[m.sector])
        if not got.startswith(want[:len(got)]) or len(got) < len(want) * 0.98:
            problems.append(f"stage {nn}: clip {m.entry.name} ({m.method}) content mismatch")
    print(f"stage {nn:02d}: {len(diffs)} table bytes changed, {len(mappings)} clips checked", flush=True)


def check_movie(name: str, es: Path, jp: Path, new: IsoFiles, problems: list[str]) -> None:
    es_data, new_data = read(es, name), new[name]
    if len(es_data) != len(new_data):
        problems.append(f"{name}: size changed")
        return
    _, body_new = read_body(new_data)
    _, body_jp = read_body(read(jp, name))
    _, body_es = read_body(es_data)
    if name in KEEP_ES_AUDIO:
        if body_new != body_es:
            problems.append(f"{name}: audio should be ES")
        return
    n = min(len(body_new), len(body_jp))
    if body_new[:n] != body_jp[:n]:
        problems.append(f"{name}: audio is not JP")


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--iso", required=True)
    parser.add_argument("--es-dir", required=True)
    parser.add_argument("--jp-dir", required=True)
    args = parser.parse_args()
    es, jp = Path(args.es_dir), Path(args.jp_dir)
    new = iso_files(Path(args.iso))
    problems: list[str] = []
    replaced = set()
    for nn in STAGES + [SPECIAL_STAGE]:
        check_stage(nn, es, jp, new, problems)
        container, strn = stage_sources(nn)
        replaced |= {container, f"str\\str{strn:02d}.bin"}
    for name in new:
        if name.startswith("movie\\"):
            check_movie(name, es, jp, new, problems)
            replaced.add(name)
    for name, data in new.items():
        if name not in replaced and data != read(es, name):
            problems.append(f"{name}: should be untouched ES data")
    print(f"{len(new.entries)} files checked, {len(problems)} problems")
    for p in problems:
        print("  ", p)


if __name__ == "__main__":
    main()
