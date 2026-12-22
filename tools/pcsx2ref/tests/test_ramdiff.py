import os
import struct
import tempfile
import unittest

from pcsx2ref import ramdiff


def snap(ram: bytes) -> bytes:
    tag = b"ram".ljust(16, b"\x00")
    return b"PS2SNAP1" + tag + struct.pack("<Q", len(ram)) + ram


class PortStateTest(unittest.TestCase):
    def test_the_ram_chunk_of_a_port_snapshot_is_extracted(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "state.bin")
            with open(path, "wb") as fp:
                fp.write(snap(b"\x01\x02\x03\x04") + b"spr".ljust(16, b"\0"))

            self.assertEqual(ramdiff.port_ram(path), b"\x01\x02\x03\x04")

    def test_a_file_that_is_not_a_port_snapshot_is_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "ram.bin")
            with open(path, "wb") as fp:
                fp.write(b"\x00" * 64)

            with self.assertRaises(ValueError):
                ramdiff.port_ram(path)


class DiffRangesTest(unittest.TestCase):
    def test_close_differences_merge_and_distant_ones_split(self):
        a = bytearray(64)
        b = bytearray(64)
        b[2] = 1
        b[5] = 1
        b[40] = 1

        self.assertEqual(ramdiff.diff_ranges(a, b, 0, 64, gap=4),
                         [(2, 6), (40, 41)])

    def test_identical_memory_has_no_ranges(self):
        self.assertEqual(ramdiff.diff_ranges(b"abc", b"abc", 0, 3), [])

    def test_ranges_are_clipped_to_the_window(self):
        a = bytes(16)
        b = bytes([1] * 16)

        self.assertEqual(ramdiff.diff_ranges(a, b, 4, 8), [(4, 8)])


if __name__ == "__main__":
    unittest.main()
