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
from ps2recomp.tests.support import BASE, JR_RA, NOP, j, jal, write_elf

CODE = [jal(BASE + 0x10), NOP, JR_RA, NOP,
        j(BASE + 0x18), NOP,
        JR_RA, NOP]
TAIL_CALLED = BASE + 0x18
CODE_END = BASE + 4 * len(CODE)


def quiet(*_args):
    return None


class SymbolSeedsTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.elf_path = os.path.join(self.tmp.name, "GAME.ELF")
        write_elf(self.elf_path, CODE)

    def tearDown(self):
        self.tmp.cleanup()

    def program(self) -> Program:
        prog = Program(ElfFile(self.elf_path), log=quiet)
        prog.seed()
        return prog

    def test_a_tail_called_body_is_absorbed_when_nothing_names_it(self):
        prog = self.program()
        prog.partition()

        self.assertNotIn(TAIL_CALLED, prog.functions)
        self.assertEqual(prog.owner[TAIL_CALLED], BASE + 0x10)

    def test_named_addresses_inside_the_text_become_function_entries(self):
        prog = self.program()

        added = prog.seed_symbols([TAIL_CALLED, CODE_END + 0x1000, BASE + 0x0E])
        prog.partition()

        self.assertEqual(added, 1)
        self.assertIn(TAIL_CALLED, prog.functions)
        self.assertIn(TAIL_CALLED, prog.functions[BASE + 0x10].tail_calls)
        self.assertEqual(prog.stats["seed_symbol_extra"], 1)

    def test_game_config_reads_the_symbol_seed_switch(self):
        path = os.path.join(self.tmp.name, "game.json")
        with open(path, "w") as fp:
            json.dump({"seed_symbols": True}, fp)

        self.assertTrue(game.load(path).seed_symbols)

    def run_cli(self, config: dict) -> dict:
        config_path = os.path.join(self.tmp.name, "game.json")
        with open(config_path, "w") as fp:
            json.dump(config, fp)
        symbols_path = os.path.join(self.tmp.name, "symbols.json")
        with open(symbols_path, "w") as fp:
            json.dump({"0x%08X" % TAIL_CALLED: {"name": "sceTail", "lib": "libfoo"}}, fp)
        report_path = os.path.join(self.tmp.name, "report.json")

        with contextlib.redirect_stdout(io.StringIO()):
            main([self.elf_path, "-o", os.path.join(self.tmp.name, "out"),
                  "--game", config_path, "--symbols", symbols_path,
                  "--report", report_path])

        with open(report_path) as fp:
            return json.load(fp)

    def test_cli_seeds_named_addresses_when_the_game_config_asks_for_it(self):
        report = self.run_cli({"seed_symbols": True})

        self.assertEqual(report["functions"], 3)
        self.assertEqual(report["seed_symbol_extra"], 1)

    def test_cli_only_names_functions_without_the_switch(self):
        report = self.run_cli({})

        self.assertEqual(report["functions"], 2)
        self.assertNotIn("seed_symbol_extra", report)


if __name__ == "__main__":
    unittest.main()
