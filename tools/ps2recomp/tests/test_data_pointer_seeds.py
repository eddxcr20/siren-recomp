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
from ps2recomp.tests.support import BASE, JR_RA, NOP, j, jal, lw, write_elf

CALLER = [jal(BASE + 0x10), NOP, JR_RA, NOP]
LEAF = [JR_RA, NOP]
GETTER = [JR_RA, lw(2, 0x14, 4)]


def quiet(*_args):
    return None


class DataPointerSeedsTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.elf_path = os.path.join(self.tmp.name, "GAME.ELF")

    def tearDown(self):
        self.tmp.cleanup()

    def program(self, code: list, data: list) -> Program:
        write_elf(self.elf_path, code + data)
        prog = Program(ElfFile(self.elf_path), log=quiet,
                       text_ranges=[(BASE, BASE + 4 * len(code))])
        prog.seed()
        prog.partition()
        return prog

    def test_seeds_a_leaf_that_starts_a_gap_and_a_data_word_points_to(self):
        prog = self.program(CALLER + LEAF + GETTER, [BASE + 0x18])

        added = prog.seed_data_pointers()

        self.assertEqual(added, 1)
        self.assertIn(BASE + 0x18, prog.functions)
        self.assertEqual(prog.stats["seed_pointer_extra"], 1)
        self.assertEqual(prog.stats["seed_pointer_rounds"], [1])
        self.assertEqual(prog.uncovered_ranges(), [])

    def test_seeds_a_pointed_leaf_that_follows_a_return_inside_a_gap(self):
        prog = self.program(CALLER + LEAF + LEAF + GETTER, [BASE + 0x20])

        added = prog.seed_data_pointers()

        self.assertEqual(added, 1)
        self.assertIn(BASE + 0x20, prog.functions)
        self.assertNotIn(BASE + 0x18, prog.functions)

    def test_ignores_a_data_pointer_into_the_middle_of_a_gap(self):
        prog = self.program(CALLER + LEAF + [lw(2, 0x14, 4)] + GETTER,
                            [BASE + 0x1C])

        added = prog.seed_data_pointers()

        self.assertEqual(added, 0)
        self.assertNotIn(BASE + 0x1C, prog.functions)

    def test_ignores_pointer_shaped_words_inside_the_text(self):
        prog = self.program(CALLER + LEAF + [BASE + 0x18] + GETTER, [])

        added = prog.seed_data_pointers()

        self.assertEqual(added, 0)
        self.assertNotIn(BASE + 0x18, prog.functions)

    def test_repeats_until_no_pointed_leaf_starts_a_gap(self):
        tail = [lw(2, 0x14, 4), j(BASE), NOP]
        prog = self.program(CALLER + LEAF + tail + GETTER,
                            [BASE + 0x18, BASE + 0x24])

        added = prog.seed_data_pointers()

        self.assertEqual(added, 2)
        self.assertIn(BASE + 0x18, prog.functions)
        self.assertIn(BASE + 0x24, prog.functions)
        self.assertEqual(prog.stats["seed_pointer_rounds"], [1, 1])

    def test_game_config_reads_the_data_pointer_switch(self):
        path = os.path.join(self.tmp.name, "game.json")
        with open(path, "w") as fp:
            json.dump({"seed_data_pointers": True}, fp)

        self.assertTrue(game.load(path).seed_data_pointers)

    def test_cli_seeds_data_pointers_when_the_game_config_asks_for_it(self):
        code = CALLER + LEAF + GETTER
        write_elf(self.elf_path, code + [BASE + 0x18])
        config = os.path.join(self.tmp.name, "game.json")
        with open(config, "w") as fp:
            json.dump({"text_ranges": [[hex(BASE), hex(BASE + 4 * len(code))]],
                       "seed_data_pointers": True}, fp)
        report_path = os.path.join(self.tmp.name, "report.json")

        with contextlib.redirect_stdout(io.StringIO()):
            main([self.elf_path, "-o", os.path.join(self.tmp.name, "out"),
                  "--game", config, "--report", report_path])

        with open(report_path) as fp:
            report = json.load(fp)
        self.assertEqual(report["functions"], 3)
        self.assertEqual(report["seed_pointer_extra"], 1)


if __name__ == "__main__":
    unittest.main()
