import contextlib
import io
import json
import os
import tempfile
import unittest

from ps2recomp.__main__ import main
from ps2recomp.analysis import Program
from ps2recomp.elf import ElfFile
from ps2recomp.tests.support import (BASE, JR_RA, NOP, addiu, addiu_sp, j, jal,
                                     write_elf)

CALLER = [jal(BASE + 0x10), NOP, JR_RA, NOP]
LEAF = [JR_RA, NOP]


def frame(size: int) -> list:
    return [addiu_sp(-size), addiu_sp(size), JR_RA, NOP]


def quiet(*_args):
    return None


class PrologueSeedsTest(unittest.TestCase):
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

    def test_seeds_the_prologue_that_starts_a_gap_and_the_one_after_its_return(self):
        prog = self.program(CALLER + frame(16) + frame(16) + [NOP, NOP] + frame(32))

        added = prog.seed_prologues()

        self.assertEqual(added, 2)
        self.assertIn(BASE + 0x20, prog.functions)
        self.assertIn(BASE + 0x38, prog.functions)
        self.assertEqual(prog.stats["seed_prologue_extra"], 2)
        self.assertEqual(prog.stats["seed_prologue_rounds"], [2])
        self.assertEqual(prog.uncovered_ranges(), [(BASE + 0x30, BASE + 0x38)])

    def test_seeds_the_prologue_after_a_covered_function_that_ends_in_a_tail_call(self):
        tail = [addiu_sp(-16), addiu_sp(16), j(BASE), NOP]
        prog = self.program(CALLER + tail + frame(16))

        added = prog.seed_prologues()

        self.assertEqual(added, 1)
        self.assertIn(BASE + 0x20, prog.functions)

    def test_ignores_a_prologue_that_is_not_the_first_word_after_a_return(self):
        prog = self.program(CALLER + LEAF + [addiu(6, 6, 19)] + frame(16))

        added = prog.seed_prologues()

        self.assertEqual(added, 0)
        self.assertNotIn(BASE + 0x1C, prog.functions)

    def test_ignores_a_stack_release_at_the_start_of_a_gap(self):
        prog = self.program(CALLER + LEAF + [addiu_sp(16), JR_RA, NOP])

        added = prog.seed_prologues()

        self.assertEqual(added, 0)
        self.assertNotIn(BASE + 0x18, prog.functions)

    def test_repeats_until_no_gap_starts_with_a_new_prologue(self):
        tail = [addiu_sp(-16), addiu_sp(16), j(BASE), NOP]
        prog = self.program(CALLER + LEAF + tail + frame(16))

        added = prog.seed_prologues()

        self.assertEqual(added, 2)
        self.assertIn(BASE + 0x18, prog.functions)
        self.assertIn(BASE + 0x28, prog.functions)
        self.assertEqual(prog.stats["seed_prologue_rounds"], [1, 1])

    def test_cli_seeds_prologues_when_the_game_config_asks_for_it(self):
        write_elf(self.elf_path, CALLER + frame(16) + frame(16))
        config = os.path.join(self.tmp.name, "game.json")
        with open(config, "w") as fp:
            json.dump({"text_ranges": [[hex(BASE), hex(BASE + 0x30)]],
                       "seed_prologues": True}, fp)
        report_path = os.path.join(self.tmp.name, "report.json")

        with contextlib.redirect_stdout(io.StringIO()):
            main([self.elf_path, "-o", os.path.join(self.tmp.name, "out"),
                  "--game", config, "--report", report_path])

        with open(report_path) as fp:
            report = json.load(fp)
        self.assertEqual(report["functions"], 3)
        self.assertEqual(report["seed_prologue_extra"], 1)


if __name__ == "__main__":
    unittest.main()
