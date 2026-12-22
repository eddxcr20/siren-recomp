import random
import struct
import tempfile
import unittest
from pathlib import Path

import overlay
from build import Replacement
from pss import swap_audio
from pssdata import data_payload, write_payload
from siren import SECTOR, decode_tbl

TBL_LBA = 1


def private_packet(substream: int, payload: bytes) -> bytes:
    body = b"\x81\x80\x00" + bytes([0xFF, substream, 0, 0]) + payload
    return b"\x00\x00\x01\xbd" + len(body).to_bytes(2, "big") + body


def audio_packet(payload: bytes) -> bytes:
    return private_packet(0xA0, payload)


def video_packet(payload: bytes) -> bytes:
    return b"\x00\x00\x01\xe0" + len(payload).to_bytes(2, "big") + payload


def pss(body: bytes, chunk: int, fill: int, data: bytes = b"") -> bytes:
    stream = b"SShd" + struct.pack("<I", 0x18) + struct.pack("<4I", 1, 48000, 2, 0x200) + bytes(8)
    stream += b"SSbd" + struct.pack("<I", len(body)) + body
    out = bytearray()
    for k in range(0, len(stream), chunk):
        out += video_packet(bytes([fill]) * 40)
        out += audio_packet(stream[k:k + chunk])
    for k in range(0, len(data), 700):
        out += private_packet(0x90, data[k:k + 700])
    out += b"\x00\x00\x01\xb9"
    return bytes(out)


def shifted(old: bytes) -> bytes:
    new = old[:5000] + b"XYZ" + old[5010:9000] + b"Q" * 7 + old[9000:]
    return new[:len(old)]


def rebuild(extents, old: bytes, lit: bytes) -> bytes:
    out = bytearray()
    for a, b, src in extents:
        out += old[src:src + b - a] if src >= 0 else lit[a:b]
    return bytes(out)


def tbl(files: list[tuple[str, int, int]]) -> bytes:
    names = bytearray()
    name_offs = []
    for name, _, _ in files:
        name_offs.append(len(names))
        names += name.encode() + b"\x00"
    entries_off = 24
    names_off = entries_off + 12 * len(files)
    data = bytearray(b"STBL" + struct.pack("<5I", len(files), 0, 0, entries_off, names_off))
    for (name, lba, size), off in zip(files, name_offs):
        data += struct.pack("<3I", lba, size, off)
    data += names
    return bytes(b ^ 0xFF for b in data.ljust(SECTOR, b"\x00"))


class FakeIso:
    def __init__(self, path: Path, files: dict[str, bytes]) -> None:
        lba = TBL_LBA + 1
        layout = []
        for name, data in files.items():
            layout.append((name, lba, len(data)))
            lba += overlay.sectors_of(len(data))
        disc = bytearray(SECTOR * TBL_LBA) + tbl(layout)
        for (name, at, _), data in zip(layout, files.values()):
            disc[at * SECTOR:at * SECTOR] = data.ljust(overlay.sectors_of(len(data)) * SECTOR, b"\x00")
        path.write_bytes(disc)
        self.iso = path
        self.header, self.entries = decode_tbl(tbl(layout))
        self.by_name = {e.name: e for e in self.entries}
        self.tbl_file = type("TblFile", (), {"lba": TBL_LBA, "size": SECTOR})()
        self.sectors = len(disc) // SECTOR
        self.files = files

    def offset(self, name: str) -> int:
        return self.by_name[name].lba * SECTOR

    def read(self, name: str) -> bytes:
        return self.files[name]

    def raw_tbl(self) -> bytes:
        return self.iso.read_bytes()[TBL_LBA * SECTOR:(TBL_LBA + 1) * SECTOR]


class AudioExtentsTest(unittest.TestCase):
    def rebuild(self, es: bytes, jp: bytes) -> tuple[bytes, bytes]:
        want = bytearray(es)
        swap_audio(want, jp)
        got = bytearray(es)
        for e in overlay.audio_extents(es, jp, 1000):
            piece = jp[e.src_off - 1000:e.src_off - 1000 + e.length] if e.src == overlay.JP else bytes(e.length)
            got[e.dst:e.dst + e.length] = piece
        return bytes(got), bytes(want)

    def test_longer_japanese_audio_is_cut_to_the_spanish_length(self):
        es = pss(bytes(range(256)) * 3, 100, 1)
        jp = pss(bytes(reversed(range(256))) * 4, 130, 2)
        got, want = self.rebuild(es, jp)
        self.assertEqual(got, want)

    def test_shorter_japanese_audio_ends_in_silence(self):
        es = pss(bytes([7]) * 900, 120, 1)
        jp = pss(bytes([9]) * 300, 70, 2)
        got, want = self.rebuild(es, jp)
        self.assertEqual(got, want)
        self.assertTrue(got.endswith(b"\x00\x00\x01\xb9"))


class DiffRunsTest(unittest.TestCase):
    def test_close_differences_merge_into_one_run(self):
        a = bytearray(1000)
        b = bytearray(1000)
        b[10] = 1
        b[20] = 1
        b[900] = 1
        runs: list[tuple[int, int]] = []
        overlay.diff_runs(memoryview(a), memoryview(b), 0, 1000, runs)
        self.assertEqual(runs, [(10, 21), (900, 901)])


class ShiftDiffTest(unittest.TestCase):
    def test_bytes_shifted_by_a_recoded_region_come_from_the_old_stream(self):
        old = random.Random(1).randbytes(20000)
        new = shifted(old)
        extents = overlay.shift_diff(new, old)
        self.assertEqual(rebuild(extents, old, new), new)
        literal = sum(b - a for a, b, src in extents if src < 0)
        self.assertLess(literal, 64)

    def test_unrelated_bytes_are_all_literal(self):
        old = random.Random(2).randbytes(3000)
        new = random.Random(3).randbytes(3000)
        self.assertEqual(overlay.shift_diff(new, old), [(0, 3000, -1)])


class OverlayRoundTripTest(unittest.TestCase):
    def test_virtual_disc_serves_each_replacement_and_moves_grown_files_past_the_end(self):
        es_movie = pss(bytes([3]) * 2000, 200, 1)
        jp_movie = pss(bytes([4]) * 2100, 180, 2)
        payload = random.Random(4).randbytes(12000)
        es_stage = pss(bytes([8]) * 1500, 150, 1, payload)
        jp_stage = pss(bytes([9]) * 1500, 160, 2, random.Random(5).randbytes(12000))
        es_files = {"movie\\a.pss": es_movie, "str\\s.bin": bytes([5]) * SECTOR,
                    "data\\d.pac": random.Random(6).randbytes(20000), "movie\\data01.pss": es_stage}
        jp_files = {"movie\\a.pss": jp_movie, "str\\s.bin": bytes([6]) * 3 * SECTOR, "data\\d.pac": bytes(5120),
                    "movie\\data01.pss": jp_stage}
        with tempfile.TemporaryDirectory() as tmp:
            es = FakeIso(Path(tmp) / "es.iso", es_files)
            jp = FakeIso(Path(tmp) / "jp.iso", jp_files)
            movie = bytearray(es_movie)
            swap_audio(movie, jp_movie)
            pac = shifted(es_files["data\\d.pac"])
            stage = bytearray(es_stage)
            write_payload(stage, shifted(data_payload(es_stage)))
            swap_audio(stage, jp_stage)
            grown = jp_files["str\\s.bin"] + es_files["str\\s.bin"]
            reps = [
                Replacement("movie\\a.pss", bytes(movie), jp_audio=True),
                Replacement("str\\s.bin", grown, parts=[(0, 3 * SECTOR, "jp", 0), (3 * SECTOR, SECTOR, "es", 0)]),
                Replacement("data\\d.pac", pac),
                Replacement("movie\\data01.pss", bytes(stage), jp_audio=True, jp_payload=True),
            ]
            builder = overlay.Builder(es, jp, lambda msg: None)
            for rep in reps:
                builder.add(rep)
            path = Path(tmp) / "x.ovl"
            overlay.write_overlay(path, builder.finish())
            with overlay.VirtualDisc(overlay.read_overlay(path), es.iso, jp.iso) as disc:
                _, entries = disc.tbl()
                by_name = {e.name: e for e in entries}
                for rep in reps:
                    e = by_name[rep.name]
                    self.assertEqual(disc.read(e.lba * SECTOR, e.size), rep.data, rep.name)
            self.assertEqual(builder.moved, ["str\\s.bin"])
            self.assertLess(len(builder.literal), 200)
            self.assertGreaterEqual(by_name["str\\s.bin"].lba, es.sectors)
            self.assertEqual(by_name["movie\\a.pss"].lba, es.by_name["movie\\a.pss"].lba)


if __name__ == "__main__":
    unittest.main()
