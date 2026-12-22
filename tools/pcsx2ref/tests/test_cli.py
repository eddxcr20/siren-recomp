import contextlib
import io
import os
import struct
import tempfile
import unittest
import zipfile
from unittest import mock

from pcsx2ref import gsmem, trace, vu1
from pcsx2ref.__main__ import main
from pcsx2ref.tests.test_vu1 import giftag, xyzf2


def chunk(tag: str, data: bytes) -> bytes:
    return tag.encode().ljust(16, b"\x00") + struct.pack("<Q", len(data)) + data


def vu_mem() -> bytes:
    mem = bytearray(vu1.VU1_MEM_SIZE)
    packet = giftag(1, 0x07B, [2, 1, 4]) + bytes(32) + xyzf2(1.5, -2.0, 0x42)
    mem[16:16 + len(packet)] = packet
    return bytes(mem)


def vram_with_pixel() -> bytes:
    vram = bytearray(gsmem.VRAM_SIZE)
    word = gsmem.psmct32_word(1, 0, 0x80 * 32, 8)
    struct.pack_into("<I", vram, word * 4, 0x00C08040)
    return bytes(vram)


def run(argv: list[str]) -> str:
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        main(argv)
    return out.getvalue()


class FrameCommandTest(unittest.TestCase):
    def test_a_savestate_frame_buffer_becomes_a_png(self):
        with tempfile.TemporaryDirectory() as tmp:
            p2s = os.path.join(tmp, "slot.p2s")
            with zipfile.ZipFile(p2s, "w") as z:
                z.writestr("GS.bin", bytes(gsmem.GS_BIN_VRAM_OFFSET)
                           + vram_with_pixel() + bytes(76))
            png = os.path.join(tmp, "fbp80.png")

            text = run(["frame", p2s, "-o", png, "--size", "4x2"])

            with open(png, "rb") as fp:
                self.assertEqual(fp.read(), gsmem.png(
                    bytes(3) + bytes([0x40, 0x80, 0xC0]) + bytes(18), 4, 2))
            self.assertIn("4x2", text)
            self.assertIn("máximo 192", text)

    def test_a_port_snapshot_frame_buffer_becomes_a_png(self):
        with tempfile.TemporaryDirectory() as tmp:
            port = os.path.join(tmp, "machine.bin")
            with open(port, "wb") as fp:
                fp.write(b"PS2SNAP1" + chunk("gs_vram", vram_with_pixel()))
            png = os.path.join(tmp, "fbp80.png")

            run(["frame", port, "-o", png, "--size", "2x1"])

            with open(png, "rb") as fp:
                self.assertEqual(fp.read(), gsmem.png(
                    bytes(3) + bytes([0x40, 0x80, 0xC0]), 2, 1))


class Vu1CommandTest(unittest.TestCase):
    def test_the_last_batch_is_summarised_from_a_port_snapshot(self):
        with tempfile.TemporaryDirectory() as tmp:
            port = os.path.join(tmp, "machine.bin")
            with open(port, "wb") as fp:
                fp.write(b"PS2SNAP1" + chunk("vu1_mem", vu_mem()))

            text = run(["vu1", port])

            self.assertIn("qw    1 nloop   1 prim 07B regs 214", text)
            self.assertIn("1 vértices", text)
            self.assertIn("Z 000042/000042/000042", text)
            self.assertIn("ADC 0", text)

    def test_the_last_batch_is_summarised_from_a_savestate(self):
        with tempfile.TemporaryDirectory() as tmp:
            p2s = os.path.join(tmp, "slot.p2s")
            with zipfile.ZipFile(p2s, "w") as z:
                z.writestr("vu1Memory.bin", vu_mem())

            text = run(["vu1", p2s])

            self.assertIn("x 1.5..1.5", text)



class PlayCommandTest(unittest.TestCase):
    def test_play_passes_the_sink_its_sound_goes_to(self):
        seen = []
        with mock.patch.object(trace, "play",
                               lambda iso, workdir, workspace, sink=None:
                               seen.append((iso, workspace, sink)) or []):
            run(["play", "/i.iso", "--workspace", "6", "--sink", "game_sink"])
            run(["play", "/i.iso"])

        self.assertEqual(seen, [("/i.iso", "6", "game_sink"), ("/i.iso", None, None)])


if __name__ == "__main__":
    unittest.main()
