import contextlib
import io
import json
import os
import tempfile
import unittest

from ps2recomp import game
from ps2recomp.__main__ import main
from ps2recomp.analysis import Program
from ps2recomp.elf import ElfFile
from ps2recomp.tests.support import (BASE, JR_RA, NOP, addiu, jal, lui, lw, ori,
                                     write_elf)

A0 = 4
GETTER = [JR_RA, lw(2, 0x14, A0)]


def hi(addr: int) -> int:
    return ((addr + 0x8000) >> 16) & 0xFFFF


def lo(addr: int) -> int:
    return addr & 0xFFFF


def builder(addr: int) -> list:
    return [jal(BASE + 0x18), NOP, lui(A0, hi(addr)), addiu(A0, A0, lo(addr)),
            JR_RA, NOP]


def quiet(*_args):
    return None


class CodePointerSeedsTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.elf_path = os.path.join(self.tmp.name, "GAME.ELF")

    def tearDown(self):
        self.tmp.cleanup()

    def program(self, words: list) -> Program:
        write_elf(self.elf_path, words)
        prog = Program(ElfFile(self.elf_path), log=quiet)
        prog.seed()
        prog.partition()
        return prog

    def test_seeds_a_leaf_that_starts_a_gap_and_a_lui_addiu_pair_builds(self):
        prog = self.program(builder(BASE + 0x20) + [JR_RA, NOP] + GETTER)

        added = prog.seed_code_pointers()

        self.assertEqual(added, 1)
        self.assertIn(BASE + 0x20, prog.functions)
        self.assertEqual(prog.stats["seed_code_pointer_extra"], 1)
        self.assertEqual(prog.stats["seed_code_pointer_rounds"], [1])
        self.assertEqual(prog.uncovered_ranges(), [])

    def test_seeds_a_pointer_whose_addiu_sits_in_a_call_delay_slot(self):
        words = [jal(BASE + 0x10), lui(A0, hi(BASE + 0x18)), JR_RA,
                 addiu(A0, A0, lo(BASE + 0x18)), JR_RA, NOP] + GETTER

        added = self.program(words).seed_code_pointers()

        self.assertEqual(added, 1)

    def test_seeds_a_pointer_built_with_lui_ori(self):
        words = [jal(BASE + 0x18), NOP, lui(A0, BASE >> 16), ori(A0, A0, 0x20),
                 JR_RA, NOP, JR_RA, NOP] + GETTER
        prog = self.program(words)

        prog.seed_code_pointers()

        self.assertIn(BASE + 0x20, prog.functions)

    def test_sign_extends_the_addiu_half_of_the_pair(self):
        target = BASE + 0x8020
        code = builder(target) + [JR_RA, NOP]
        prog = self.program(code + [NOP] * ((0x8020 - 4 * len(code)) // 4) + GETTER)

        prog.seed_code_pointers()

        self.assertEqual(hi(target), 0x0011)
        self.assertIn(target, prog.functions)

    def test_ignores_a_built_address_in_the_middle_of_a_gap(self):
        prog = self.program(builder(BASE + 0x24) + [JR_RA, NOP] + GETTER)

        added = prog.seed_code_pointers()

        self.assertEqual(added, 0)
        self.assertNotIn(BASE + 0x24, prog.functions)

    def test_ignores_a_lui_whose_register_is_reloaded_before_the_addiu(self):
        words = [jal(BASE + 0x1C), NOP, lui(A0, hi(BASE + 0x28)), lui(A0, 0x7000),
                 addiu(A0, A0, lo(BASE + 0x28)), JR_RA, NOP, JR_RA, NOP] + [NOP] + GETTER
        prog = self.program(words)

        added = prog.seed_code_pointers()

        self.assertEqual(added, 0)

    def test_repeats_while_newly_recovered_code_builds_more_pointers(self):
        second = BASE + 0x30
        words = (builder(BASE + 0x20) + [JR_RA, NOP]
                 + [lui(A0, hi(second)), addiu(A0, A0, lo(second)), JR_RA, NOP]
                 + GETTER)
        prog = self.program(words)

        added = prog.seed_code_pointers()

        self.assertEqual(added, 2)
        self.assertIn(second, prog.functions)
        self.assertEqual(prog.stats["seed_code_pointer_rounds"], [1, 1])

    def test_game_config_reads_the_code_pointer_switch(self):
        path = os.path.join(self.tmp.name, "game.json")
        with open(path, "w") as fp:
            json.dump({"seed_code_pointers": True}, fp)

        self.assertTrue(game.load(path).seed_code_pointers)

    def test_cli_seeds_code_pointers_when_the_game_config_asks_for_it(self):
        code = builder(BASE + 0x20) + [JR_RA, NOP] + GETTER
        write_elf(self.elf_path, code)
        config = os.path.join(self.tmp.name, "game.json")
        with open(config, "w") as fp:
            json.dump({"seed_code_pointers": True}, fp)
        report_path = os.path.join(self.tmp.name, "report.json")

        with contextlib.redirect_stdout(io.StringIO()):
            main([self.elf_path, "-o", os.path.join(self.tmp.name, "out"),
                  "--game", config, "--report", report_path])

        with open(report_path) as fp:
            report = json.load(fp)
        self.assertEqual(report["functions"], 3)
        self.assertEqual(report["seed_code_pointer_extra"], 1)


if __name__ == "__main__":
    unittest.main()
