import argparse
import bisect
import os
import struct
import sys
import zlib
from dataclasses import dataclass
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from build import Replacement, replacements
from pss import body_spans, parse_audio
from pssdata import data_spans
from siren import SECTOR, IsoSource, decode_tbl

MAGIC = b"SIRENOVL"
VERSION = 1
HEADER = struct.Struct("<8sIIQQQIIIIII")
EXTENT = struct.Struct("<QIIQ")
ZERO, ES, JP, LIT = 0, 1, 2, 3
SOURCE_NAMES = {ZERO: "zero", ES: "es", JP: "jp", LIT: "literal"}
MERGE_GAP = EXTENT.size
LEAF = 64
SYNC = 64
SYNC_STEP = 16
SYNC_WINDOW = 1 << 16
SYNC_PROOF = 256


@dataclass
class Extent:
    dst: int
    length: int
    src: int
    src_off: int


@dataclass
class Overlay:
    es_size: int
    jp_size: int
    es_tbl_crc: int
    jp_tbl_crc: int
    es_tbl: tuple[int, int]
    jp_tbl: tuple[int, int]
    extents: list[Extent]
    literal: bytes


class CachedIso(IsoSource):
    def __init__(self, iso: Path, keep: int = 2) -> None:
        super().__init__(iso)
        self.keep = keep
        self.cache: dict[str, bytes] = {}

    def read(self, name: str) -> bytes:
        if name in self.cache:
            return self.cache[name]
        data = super().read(name)
        self.cache[name] = data
        while len(self.cache) > self.keep:
            self.cache.pop(next(iter(self.cache)))
        return data


def sectors_of(size: int) -> int:
    return (size + SECTOR - 1) // SECTOR


def audio_extents(es_bytes: bytes, jp_bytes: bytes, jp_abs: int) -> list[Extent]:
    t_info = parse_audio(es_bytes)
    s_info = parse_audio(jp_bytes)
    need = t_info.body_size
    remaining = min(s_info.body_size, need)
    chunks: list[tuple[int, int]] = []
    for off, length in body_spans(s_info, jp_bytes):
        if remaining <= 0:
            break
        n = min(length, remaining)
        chunks.append((off, n))
        remaining -= n
    out: list[Extent] = []
    ci = 0
    cpos = 0
    pos = 0
    for start, length in body_spans(t_info, es_bytes):
        if pos >= need:
            break
        take = min(length, need - pos)
        at = start
        left = take
        while left:
            if ci < len(chunks):
                off, n = chunks[ci]
                k = min(left, n - cpos)
                out.append(Extent(at, k, JP, jp_abs + off + cpos))
                cpos += k
                if cpos == n:
                    ci += 1
                    cpos = 0
            else:
                k = left
                out.append(Extent(at, k, ZERO, 0))
            at += k
            left -= k
        pos += take
    return out


def diff_runs(a: memoryview, b: memoryview, start: int, end: int, out: list[tuple[int, int]]) -> None:
    if a[start:end] == b[start:end]:
        return
    if end - start > LEAF:
        mid = (start + end) // 2
        diff_runs(a, b, start, mid, out)
        diff_runs(a, b, mid, end, out)
        return
    i = start
    while i < end:
        if a[i] == b[i]:
            i += 1
            continue
        j = i
        while j < end and a[j] != b[j]:
            j += 1
        if out and i - out[-1][1] < MERGE_GAP:
            out[-1] = (out[-1][0], j)
        else:
            out.append((i, j))
        i = j


def common_prefix(a: memoryview, ai: int, b: memoryview, bi: int, limit: int) -> int:
    if limit <= 0:
        return 0
    if a[ai:ai + limit] == b[bi:bi + limit]:
        return limit
    lo = 0
    hi = limit
    while hi - lo > 1:
        mid = (lo + hi) // 2
        if a[ai + lo:ai + mid] == b[bi + lo:bi + mid]:
            lo = mid
        else:
            hi = mid
    return lo + (a[ai + lo] == b[bi + lo])


def resync(new: bytes, old: bytes, mv_new: memoryview, mv_old: memoryview, pos: int, delta: int) -> tuple[int, int] | None:
    k = pos
    while k + SYNC <= len(new):
        center = k + delta
        lo = max(0, center - SYNC_WINDOW)
        hi = min(len(old), center + SYNC_WINDOW + SYNC)
        j = old.find(new[k:k + SYNC], lo, hi)
        proof = min(SYNC_PROOF, len(new) - k)
        if j >= 0 and common_prefix(mv_new, k, mv_old, j, proof) >= proof:
            while k > pos and j > 0 and new[k - 1] == old[j - 1]:
                k -= 1
                j -= 1
            return k, j
        k += SYNC_STEP
    return None


def shift_diff(new: bytes, old: bytes) -> list[tuple[int, int, int]]:
    mv_new = memoryview(new)
    mv_old = memoryview(old)
    out: list[tuple[int, int, int]] = []
    pos = 0
    delta = 0
    while pos < len(new):
        src = pos + delta
        limit = min(len(new) - pos, len(old) - src) if 0 <= src < len(old) else 0
        m = common_prefix(mv_new, pos, mv_old, src, limit)
        if m:
            out.append((pos, pos + m, src))
            pos += m
            continue
        hit = resync(new, old, mv_new, mv_old, pos, delta)
        if hit is None:
            out.append((pos, len(new), -1))
            break
        k, j = hit
        if k > pos:
            if out and out[-1][2] < 0:
                out[-1] = (out[-1][0], k, -1)
            else:
                out.append((pos, k, -1))
        delta = j - k
        pos = k
    return out


class SpanMap:
    def __init__(self, spans: list[tuple[int, int]]) -> None:
        self.spans = spans
        self.starts: list[int] = []
        total = 0
        for _, n in spans:
            self.starts.append(total)
            total += n
        self.total = total

    def pieces(self, a: int, b: int):
        i = bisect.bisect_right(self.starts, a) - 1
        while a < b:
            off, n = self.spans[i]
            base = self.starts[i]
            k = min(b, base + n) - a
            yield a, off + (a - base), k
            a += k
            i += 1


def joined(data: bytes, spans: list[tuple[int, int]]) -> bytes:
    return b"".join(data[s:s + n] for s, n in spans)


def gaps(covered: list[Extent], size: int) -> list[tuple[int, int]]:
    out: list[tuple[int, int]] = []
    pos = 0
    for e in sorted(covered, key=lambda x: x.dst):
        if e.dst < pos:
            raise ValueError(f"overlapping extents at {e.dst:#x}")
        if e.dst > pos:
            out.append((pos, e.dst))
        pos = e.dst + e.length
    if pos < size:
        out.append((pos, size))
    return out


def coalesce(extents: list[Extent]) -> list[Extent]:
    out: list[Extent] = []
    for e in sorted(extents, key=lambda x: x.dst):
        if not e.length:
            continue
        if out:
            p = out[-1]
            if e.dst < p.dst + p.length:
                raise ValueError(f"overlapping extents at {e.dst:#x}")
            contiguous = p.dst + p.length == e.dst and p.src == e.src
            if contiguous and (e.src == ZERO or p.src_off + p.length == e.src_off):
                p.length += e.length
                continue
        out.append(Extent(e.dst, e.length, e.src, e.src_off))
    return out


class Builder:
    def __init__(self, es: IsoSource, jp: IsoSource, log) -> None:
        self.es = es
        self.jp = jp
        self.log = log
        self.extents: list[Extent] = []
        self.literal = bytearray()
        self.raw_tbl = es.raw_tbl()
        self.tbl = bytearray(b ^ 0xFF for b in self.raw_tbl)
        self.next_lba = es.sectors
        self.moved: list[str] = []

    def lit(self, data: bytes) -> int:
        at = len(self.literal)
        self.literal += data
        return at

    def alloc(self, sectors: int) -> int:
        lba = self.next_lba
        self.next_lba += sectors
        return lba

    def gap_extents(self, data: bytes, es_bytes: bytes, es_abs: int, a: int, b: int, in_place: bool) -> list[Extent]:
        out: list[Extent] = []
        shared = min(b, len(es_bytes))
        runs: list[tuple[int, int]] = []
        if a < shared:
            diff_runs(memoryview(data), memoryview(es_bytes), a, shared, runs)
        if shared < b:
            runs.append((max(a, shared), b))
        pos = a
        for s, e in runs:
            if s > pos and not in_place:
                out.append(Extent(pos, s - pos, ES, es_abs + pos))
            out.append(Extent(s, e - s, LIT, self.lit(data[s:e])))
            pos = e
        if pos < b and not in_place:
            out.append(Extent(pos, b - pos, ES, es_abs + pos))
        return out

    def shifted_extents(self, new: bytes, old: bytes, dst: SpanMap, src: SpanMap, es_abs: int) -> list[Extent]:
        out: list[Extent] = []
        for a, b, at in shift_diff(new, old):
            for la, dfile, k in dst.pieces(a, b):
                if at < 0:
                    out.append(Extent(dfile, k, LIT, self.lit(new[la:la + k])))
                    continue
                first = at + (la - a)
                for ls, sfile, kk in src.pieces(first, first + k):
                    out.append(Extent(dfile + (ls - first), kk, ES, es_abs + sfile))
        return out

    def part_extents(self, rep: Replacement, es_bytes: bytes, es_abs: int) -> list[Extent]:
        jp_bytes = self.jp.read(rep.name)
        jp_abs = self.jp.offset(rep.name)
        out: list[Extent] = []
        pos = 0
        for off, length, which, src in rep.parts:
            ref, base, kind = (jp_bytes, jp_abs, JP) if which == "jp" else (es_bytes, es_abs, ES)
            if off != pos or rep.data[off:off + length] != ref[src:src + length]:
                raise ValueError(f"{rep.name}: part at {off:#x} does not match its source")
            out.append(Extent(off, length, kind, base + src))
            pos = off + length
        if pos != len(rep.data):
            raise ValueError(f"{rep.name}: parts cover {pos} of {len(rep.data)} bytes")
        return out

    def file_extents(self, rep: Replacement, es_bytes: bytes, es_abs: int, in_place: bool) -> list[Extent]:
        if rep.parts is not None:
            return self.part_extents(rep, es_bytes, es_abs)
        covered: list[Extent] = []
        if rep.jp_audio:
            jp_bytes = self.jp.read(rep.name)
            jp_abs = self.jp.offset(rep.name)
            covered = audio_extents(es_bytes, jp_bytes, jp_abs)
            view = memoryview(rep.data)
            jp_view = memoryview(jp_bytes)
            for e in covered:
                want = jp_view[e.src_off - jp_abs:e.src_off - jp_abs + e.length] if e.src == JP else bytes(e.length)
                if view[e.dst:e.dst + e.length] != want:
                    raise ValueError(f"{rep.name}: audio extent at {e.dst:#x} does not match the build")
        if rep.jp_payload:
            new_spans = data_spans(rep.data)
            old_spans = data_spans(es_bytes)
            new = joined(rep.data, new_spans)
            old = joined(es_bytes, old_spans)
            if new != old:
                covered += self.shifted_extents(new, old, SpanMap(new_spans), SpanMap(old_spans), es_abs)
        elif not rep.jp_audio and rep.data != es_bytes:
            whole = SpanMap([(0, len(rep.data))])
            covered += self.shifted_extents(rep.data, es_bytes, whole, SpanMap([(0, len(es_bytes))]), es_abs)
        out = list(covered)
        for a, b in gaps(covered, len(rep.data)):
            out += self.gap_extents(rep.data, es_bytes, es_abs, a, b, in_place)
        return out

    def add(self, rep: Replacement) -> None:
        entry = self.es.by_name[rep.name]
        es_bytes = self.es.read(rep.name)
        es_abs = entry.lba * SECTOR
        size = len(rep.data)
        sectors = sectors_of(size)
        in_place = sectors <= sectors_of(entry.size)
        lba = entry.lba if in_place else self.alloc(sectors)
        base = lba * SECTOR
        for e in self.file_extents(rep, es_bytes, es_abs, in_place):
            if e.src == ES and e.src_off == base + e.dst:
                continue
            self.extents.append(Extent(base + e.dst, e.length, e.src, e.src_off))
        if sectors * SECTOR > size:
            self.extents.append(Extent(base + size, sectors * SECTOR - size, ZERO, 0))
        if lba != entry.lba or size != entry.size:
            h = self.es.header
            struct.pack_into("<II", self.tbl, h["entries_offset"] + entry.index * h["entry_size"], lba, size)
        if not in_place:
            self.moved.append(rep.name)

    def finish(self) -> Overlay:
        new_raw = bytes(b ^ 0xFF for b in self.tbl)
        runs: list[tuple[int, int]] = []
        diff_runs(memoryview(new_raw), memoryview(self.raw_tbl), 0, len(new_raw), runs)
        tbl_abs = self.es.tbl_file.lba * SECTOR
        for s, e in runs:
            self.extents.append(Extent(tbl_abs + s, e - s, LIT, self.lit(new_raw[s:e])))
        return Overlay(
            es_size=self.es.iso.stat().st_size,
            jp_size=self.jp.iso.stat().st_size,
            es_tbl_crc=zlib.crc32(self.raw_tbl),
            jp_tbl_crc=zlib.crc32(self.jp.raw_tbl()),
            es_tbl=(self.es.tbl_file.lba, self.es.tbl_file.size),
            jp_tbl=(self.jp.tbl_file.lba, self.jp.tbl_file.size),
            extents=coalesce(self.extents),
            literal=bytes(self.literal),
        )


def write_overlay(path: Path, ovl: Overlay) -> None:
    with path.open("wb") as f:
        f.write(HEADER.pack(MAGIC, VERSION, len(ovl.extents), len(ovl.literal), ovl.es_size, ovl.jp_size,
                            ovl.es_tbl_crc, ovl.jp_tbl_crc, *ovl.es_tbl, *ovl.jp_tbl))
        for e in ovl.extents:
            f.write(EXTENT.pack(e.dst, e.length, e.src, e.src_off))
        f.write(ovl.literal)


def read_overlay(path: Path) -> Overlay:
    raw = path.read_bytes()
    magic, version, count, lit_size, es_size, jp_size, es_crc, jp_crc, el, es_, jl, js = HEADER.unpack_from(raw, 0)
    if magic != MAGIC or version != VERSION:
        sys.exit(f"{path}: not a version {VERSION} overlay")
    pos = HEADER.size
    extents = [Extent(*EXTENT.unpack_from(raw, pos + k * EXTENT.size)) for k in range(count)]
    pos += count * EXTENT.size
    literal = raw[pos:pos + lit_size]
    if len(literal) != lit_size:
        sys.exit(f"{path}: truncated")
    return Overlay(es_size, jp_size, es_crc, jp_crc, (el, es_), (jl, js), extents, literal)


class VirtualDisc:
    def __init__(self, ovl: Overlay, es_iso: Path, jp_iso: Path) -> None:
        self.ovl = ovl
        self.es = es_iso.open("rb")
        self.jp = jp_iso.open("rb")
        self.starts = [e.dst for e in ovl.extents]
        for iso, size, (lba, length), crc in ((es_iso, ovl.es_size, ovl.es_tbl, ovl.es_tbl_crc),
                                               (jp_iso, ovl.jp_size, ovl.jp_tbl, ovl.jp_tbl_crc)):
            with iso.open("rb") as f:
                f.seek(lba * SECTOR)
                if iso.stat().st_size != size or zlib.crc32(f.read(length)) != crc:
                    sys.exit(f"{iso}: not the disc this overlay was built from")

    def __enter__(self) -> "VirtualDisc":
        return self

    def __exit__(self, *exc) -> None:
        self.es.close()
        self.jp.close()

    def read(self, off: int, length: int) -> bytes:
        self.es.seek(off)
        out = bytearray(self.es.read(length).ljust(length, b"\x00"))
        i = max(0, bisect.bisect_right(self.starts, off) - 1)
        end = off + length
        for e in self.ovl.extents[i:]:
            if e.dst >= end:
                break
            a = max(off, e.dst)
            b = min(end, e.dst + e.length)
            if a >= b:
                continue
            src = e.src_off + (a - e.dst)
            if e.src == ZERO:
                piece = bytes(b - a)
            elif e.src == LIT:
                piece = self.ovl.literal[src:src + b - a]
            else:
                fp = self.es if e.src == ES else self.jp
                fp.seek(src)
                piece = fp.read(b - a)
            out[a - off:b - off] = piece
        return bytes(out)

    def tbl(self):
        lba, length = self.ovl.es_tbl
        return decode_tbl(self.read(lba * SECTOR, length))


def cmd_build(args) -> None:
    log = (lambda msg: None) if args.quiet else (lambda msg: print(msg, flush=True))
    es = CachedIso(Path(args.es_iso))
    jp = CachedIso(Path(args.jp_iso))
    builder = Builder(es, jp, log)
    for rep in replacements(es, jp, es.entries, args.fmv_only, log):
        builder.add(rep)
    ovl = builder.finish()
    out = Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    write_overlay(out, ovl)
    by_src = {name: 0 for name in SOURCE_NAMES.values()}
    for e in ovl.extents:
        by_src[SOURCE_NAMES[e.src]] += e.length
    print(f"{out}: {len(ovl.extents)} extents, {len(ovl.literal)} literal bytes, "
          f"{len(builder.moved)} files moved past the disc end "
          f"(" + ", ".join(f"{k} {v / 1048576:.1f} MB" for k, v in by_src.items()) + ")")


def cmd_check(args) -> None:
    against = Path(args.against)
    bad = 0
    checked = 0
    with VirtualDisc(read_overlay(Path(args.overlay)), Path(args.es_iso), Path(args.jp_iso)) as disc:
        _, entries = disc.tbl()
        for e in entries:
            path = against / e.name.replace("\\", "/")
            if not path.exists():
                continue
            want = path.read_bytes()
            got = disc.read(e.lba * SECTOR, e.size)
            checked += 1
            if got != want:
                bad += 1
                first = next((k for k in range(min(len(got), len(want))) if got[k] != want[k]), min(len(got), len(want)))
                print(f"MISMATCH {e.name}: size {len(got)} vs {len(want)}, first difference at {first:#x}")
    print(f"checked {checked} files against {against}: {bad} differ")
    sys.exit(1 if bad else 0)


def cmd_extract(args) -> None:
    with VirtualDisc(read_overlay(Path(args.overlay)), Path(args.es_iso), Path(args.jp_iso)) as disc:
        _, entries = disc.tbl()
        e = next((e for e in entries if e.name == args.name), None)
        if e is None:
            sys.exit(f"{args.name}: not in SIREN.TBL")
        Path(args.out).write_bytes(disc.read(e.lba * SECTOR, e.size))
    print(f"{args.out}: lba {e.lba}, {e.size} bytes")


def main() -> None:
    parser = argparse.ArgumentParser(description="Japanese voices for the port: an overlay that turns the "
                                                 "PAL Spain disc into the undub while reading both ISOs.")
    sub = parser.add_subparsers(required=True)
    p = sub.add_parser("build", help="build the overlay from both ISOs")
    p.add_argument("--es-iso", required=True)
    p.add_argument("--jp-iso", required=True)
    p.add_argument("-o", "--out", required=True)
    p.add_argument("--fmv-only", action="store_true")
    p.add_argument("--quiet", action="store_true")
    p.set_defaults(func=cmd_build)
    p = sub.add_parser("check", help="compare the overlaid files with a build.py output directory")
    p.add_argument("overlay")
    p.add_argument("--es-iso", required=True)
    p.add_argument("--jp-iso", required=True)
    p.add_argument("--against", required=True)
    p.set_defaults(func=cmd_check)
    p = sub.add_parser("extract", help="write one file of the overlaid disc")
    p.add_argument("overlay")
    p.add_argument("name")
    p.add_argument("out")
    p.add_argument("--es-iso", required=True)
    p.add_argument("--jp-iso", required=True)
    p.set_defaults(func=cmd_extract)
    args = parser.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
