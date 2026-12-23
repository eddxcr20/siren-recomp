import hashlib
import struct
import tempfile
import unittest
from pathlib import Path

import port
from siren import SECTOR


def record(name: bytes, lba: int, size: int, flags: int = 0) -> bytes:
    length = 33 + len(name) + (len(name) + 1) % 2
    out = bytearray(length)
    out[0] = length
    struct.pack_into("<I", out, 2, lba)
    struct.pack_into("<I", out, 10, size)
    out[25] = flags
    out[32] = len(name)
    out[33:33 + len(name)] = name
    return bytes(out)


def iso(name: bytes, data: bytes) -> bytes:
    pvd = bytearray(SECTOR)
    pvd[1:6] = b"CD001"
    root = record(b"\0", 17, SECTOR, 2)
    pvd[156:156 + len(root)] = root
    directory = root + record(name + b";1", 18, len(data))
    return bytes(16 * SECTOR) + bytes(pvd) + directory.ljust(SECTOR, b"\0") + data


class Discs(unittest.TestCase):
    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name) / "disc.iso"
        self.elf = b"\x7fELF" + bytes(3000)
        self.disc = port.Disc("test", "SCES_523.30", hashlib.sha256(self.elf).hexdigest(), "")

    def test_reads_the_executable(self) -> None:
        self.path.write_bytes(iso(b"SCES_523.30", self.elf))
        self.assertEqual(port.read_elf(self.path, self.disc), self.elf)

    def test_rejects_other_discs_patches_and_files(self) -> None:
        for data, reason in ((iso(b"SCES_519.20", self.elf), "no es test"),
                             (iso(b"SCES_523.30", self.elf[:-1] + b"x"), "no es el original"),
                             (b"", "no se puede leer"), (b"zip" * 20000, "no se puede leer")):
            self.path.write_bytes(data)
            with self.assertRaisesRegex(port.PortError, reason):
                port.read_elf(self.path, self.disc)

    def test_missing_file(self) -> None:
        with self.assertRaisesRegex(port.PortError, "no existe"):
            port.read_elf(self.path, self.disc)


class Settings(unittest.TestCase):
    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.ini = Path(tmp.name) / "siren_settings.ini"

    def test_new_file(self) -> None:
        port.save_discs(self.ini, Path("/a b/es.iso"), Path("/jp.iso"))
        text = self.ini.read_text()
        self.assertEqual(text.count("[game]"), 1)
        self.assertEqual([port.setting(text, k) for k in ("spanish_disc", "japanese_disc", "voices")],
                         ["/a b/es.iso", "/jp.iso", "1"])

    def test_keeps_what_the_player_chose(self) -> None:
        old = "[game]\nspanish_disc = /mine.iso\nvoices = 0 ; x\njapanese_disc = /j.iso\n\n[graphics]\npreset = 3\n"
        self.ini.write_text(old)
        port.save_discs(self.ini, Path("/es.iso"), Path("/jp.iso"))
        self.assertEqual(self.ini.read_text(), old)

    def test_fills_empty_paths_and_turns_the_voices_on(self) -> None:
        self.ini.write_text("[game]\nspanish_disc    = \nvoices = 0 ; x\njapanese_disc = \n\n[graphics]\npreset = 3\n")
        port.save_discs(self.ini, Path("/es.iso"), Path("/jp.iso"))
        text = self.ini.read_text()
        self.assertEqual([port.setting(text, k) for k in ("spanish_disc", "japanese_disc", "voices", "preset")],
                         ["/es.iso", "/jp.iso", "1", "3"])
        self.assertLess(text.index("voices"), text.index("[graphics]"))


class Generated(unittest.TestCase):
    def test_sync_touches_only_what_changed(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fresh, dest = Path(tmp) / "fresh", Path(tmp) / "dest"
            fresh.mkdir()
            dest.mkdir()
            for name, new, old in (("ps2_a.c", "same", "same"), ("ps2_b.c", "new", "old"), ("ps2_c.c", None, "stale")):
                (dest / name).write_text(old)
                if new:
                    (fresh / name).write_text(new)
            before = (dest / "ps2_a.c").stat().st_ino
            self.assertEqual(port.sync_generated(fresh, dest), 2)
            self.assertEqual((dest / "ps2_a.c").stat().st_ino, before)
            self.assertEqual((dest / "ps2_b.c").read_text(), "new")
            self.assertFalse((dest / "ps2_c.c").exists())


if __name__ == "__main__":
    unittest.main()
