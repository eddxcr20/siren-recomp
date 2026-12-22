import os
import struct
import tempfile
import unittest
import zipfile

from pcsx2ref import snapshots


def chunk(tag: str, data: bytes) -> bytes:
    return tag.encode().ljust(16, b"\x00") + struct.pack("<Q", len(data)) + data


class PortChunksTest(unittest.TestCase):
    def test_every_chunk_of_a_port_snapshot_is_read_by_tag(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "machine.bin")
            with open(path, "wb") as fp:
                fp.write(b"PS2SNAP1" + chunk("ram", b"\x01\x02")
                         + chunk("vu1_mem", b"\x03" * 4) + chunk("gs_vram", b""))

            self.assertEqual(snapshots.port_chunks(path),
                             {"ram": b"\x01\x02", "vu1_mem": b"\x03" * 4,
                              "gs_vram": b""})

    def test_a_file_without_the_snapshot_magic_is_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "ram.bin")
            with open(path, "wb") as fp:
                fp.write(bytes(64))

            with self.assertRaises(ValueError):
                snapshots.port_chunks(path)


class SavestateTest(unittest.TestCase):
    def test_members_are_read_from_the_p2s_archive(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "slot.p2s")
            with zipfile.ZipFile(path, "w") as z:
                z.writestr("vu1Memory.bin", b"\x05" * 8)
                z.writestr("GS.bin", b"\x06" * 4)

            self.assertEqual(snapshots.savestate_member(path, "GS.bin"),
                             b"\x06" * 4)

    def test_a_p2s_is_told_apart_from_a_port_snapshot(self):
        with tempfile.TemporaryDirectory() as tmp:
            p2s = os.path.join(tmp, "slot.p2s")
            with zipfile.ZipFile(p2s, "w") as z:
                z.writestr("GS.bin", b"")
            port = os.path.join(tmp, "machine.bin")
            with open(port, "wb") as fp:
                fp.write(b"PS2SNAP1")

            self.assertTrue(snapshots.is_savestate(p2s))
            self.assertFalse(snapshots.is_savestate(port))


if __name__ == "__main__":
    unittest.main()
