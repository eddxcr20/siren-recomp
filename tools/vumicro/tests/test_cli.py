import contextlib
import io
import os
import struct
import tempfile
import unittest

from ps2recomp.tests.support import BASE, write_elf
from vumicro.__main__ import main
from vumicro.selftest import include
from vumicro.tests.support import (E_BIT, LOWER_NOP, UPPER_NOP, XYZW, dma_tag,
                                   lower_op, mpg, pairs, upper_s, vif)

FLUSHA = 0x13000000
BASE_114 = 0x03000114
OFFSET_A5 = 0x020000A5
PROGRAM_AT = BASE + 0x10


def program() -> bytes:
    code = pairs((lower_op(0x00, XYZW, 5, 0, 8), upper_s(0x18, XYZW, 5, 4)),
                 (LOWER_NOP, UPPER_NOP | E_BIT), (LOWER_NOP, UPPER_NOP))
    body = vif(OFFSET_A5) + mpg(0, code) + vif(0, 0)
    return dma_tag(6, len(body) // 16, vif(FLUSHA, BASE_114)) + body


def run(argv: list[str]) -> str:
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        status = main(argv)
    if status != 0:
        raise AssertionError(f"main devolvió {status}")
    return out.getvalue()


class CommandsTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.elf = os.path.join(self.tmp.name, "GAME.ELF")
        blob = bytes(0x10) + program() + bytes(0x10)
        write_elf(self.elf, list(struct.unpack(f"<{len(blob) // 4}I", blob)))

    def tearDown(self):
        self.tmp.cleanup()

    def test_dis_lists_the_mpgs_and_every_pair(self):
        out = run(["dis", self.elf, "--at", hex(PROGRAM_AT)])

        self.assertEqual(out.splitlines(), [
            "MPG 0x0000: 3 pares",
            "1 MPG, 3 pares",
            "0000 [   0]    MULAx.xyzw ACC, vf05, vf04x              "
            "| LQ.xyzw vf05, 8(vi00)",
            "0008 [   1] E  NOP" + " " * 38 + "| NOP",
            "0010 [   2]    NOP" + " " * 38 + "| NOP",
        ])

    def test_recomp_writes_a_unit_that_registers_the_program(self):
        out_path = os.path.join(self.tmp.name, "ps2_vu1_a.c")

        out = run(["recomp", self.elf, "--at", hex(PROGRAM_AT), "-o", out_path,
                   "--name", "game_a"])

        with open(out_path) as f:
            text = f.read()
        self.assertEqual(out.splitlines(), [
            f"game_a: 3 pares, 1 MPG, 1 entradas -> {out_path}"])
        self.assertTrue(text.startswith(
            f"/* vumicro recomp: GAME.ELF {hex(PROGRAM_AT)} */\n"))
        self.assertIn("    ps2_vu1_recomp_register(&game_a_prog);\n", text)

    def test_recomp_adds_the_entries_given_to_the_default_ones(self):
        out_path = os.path.join(self.tmp.name, "ps2_vu1_a.c")

        out = run(["recomp", self.elf, "--at", hex(PROGRAM_AT), "-o", out_path,
                   "--name", "game_a", "--entry", "0x8"])

        with open(out_path) as f:
            text = f.read()
        self.assertIn("static const u16 game_a_entries[2] = {0x0000u, 0x0008u};",
                      text)
        self.assertEqual(out.splitlines(), [
            f"game_a: 3 pares, 1 MPG, 2 entradas -> {out_path}"])

    def test_selftest_writes_the_runtime_include(self):
        out_path = os.path.join(self.tmp.name, "selftest.inc")

        run(["selftest", "-o", out_path])

        with open(out_path) as f:
            self.assertEqual(f.read(), include())

    def test_hazards_lists_the_lower_writes_the_upper_reads(self):
        out = run(["hazards", self.elf, "--at", hex(PROGRAM_AT)])

        self.assertEqual(out.splitlines(), [
            "A) lower escribe VF que el upper lee (mismo par): 1",
            "   0000  MULAx.xyzw ACC, vf05, vf04x              "
            "| LQ.xyzw vf05, 8(vi00)",
            "B) lower y upper escriben el mismo VF: 0",
            "C) salto que lee un VI escrito por el lower anterior: 0",
            "D) lecturas de banderas: 0",
            "E) upper con Q: 0  MFP: 0",
        ])


if __name__ == "__main__":
    unittest.main()
