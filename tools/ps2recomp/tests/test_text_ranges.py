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
from ps2recomp.tests.support import BASE, JR_RA, NOP, addiu_sp, jal, write_elf

CODE = [
    jal(BASE + 0x10), NOP, JR_RA, NOP,
    addiu_sp(-16), addiu_sp(16), JR_RA, NOP,
]
DATA = [addiu_sp(-16), jal(BASE), 0xFFFFFFFF, 0x12345678]
CODE_END = BASE + 4 * len(CODE)
LOAD_END = CODE_END + 4 * len(DATA)


def quiet(*_args):
    return None


class TextRangesTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.elf_path = os.path.join(self.tmp.name, "GAME.ELF")
        write_elf(self.elf_path, CODE + DATA)

    def tearDown(self):
        self.tmp.cleanup()

    def write_config(self, config: dict) -> str:
        path = os.path.join(self.tmp.name, "game.json")
        with open(path, "w") as fp:
            json.dump(config, fp)
        return path

    def test_program_defaults_to_the_elf_text_ranges(self):
        prog = Program(ElfFile(self.elf_path), log=quiet)

        self.assertEqual(prog.text, [(BASE, LOAD_END)])

    def test_program_uses_the_given_text_ranges_instead_of_the_elf_ones(self):
        prog = Program(ElfFile(self.elf_path), log=quiet,
                       text_ranges=[(BASE, CODE_END)])
        prog.seed()
        prog.partition()

        self.assertEqual(prog.text, [(BASE, CODE_END)])
        self.assertNotIn(CODE_END, prog.insns)
        self.assertEqual(prog.stats["text_bytes"], CODE_END - BASE)
        self.assertEqual(prog.stats["coverage"], 100.0)

    def test_game_config_parses_hex_text_ranges(self):
        path = self.write_config({"text_ranges": [["0x00100020", "0x00100040"],
                                                  ["0x00100000", "0x00100010"]]})

        config = game.load(path)

        self.assertEqual(config.text_ranges, [(0x00100000, 0x00100010),
                                              (0x00100020, 0x00100040)])
        self.assertFalse(config.seed_prologues)
        self.assertFalse(config.find_switches)

    def test_game_config_rejects_an_empty_range(self):
        path = self.write_config({"text_ranges": [["0x00100040", "0x00100040"]]})

        with self.assertRaises(ValueError):
            game.load(path)

    def test_game_config_rejects_an_unaligned_range(self):
        path = self.write_config({"text_ranges": [["0x00100000", "0x00100042"]]})

        with self.assertRaises(ValueError):
            game.load(path)

    def test_cli_limits_the_analysis_to_the_game_text_ranges(self):
        config = self.write_config({"text_ranges": [[hex(BASE), hex(CODE_END)]]})
        outdir = os.path.join(self.tmp.name, "out")
        report_path = os.path.join(self.tmp.name, "report.json")

        with contextlib.redirect_stdout(io.StringIO()):
            status = main([self.elf_path, "-o", outdir, "--game", config,
                           "--report", report_path])

        with open(report_path) as fp:
            report = json.load(fp)
        self.assertEqual(status, 0)
        self.assertEqual(report["text_bytes"], CODE_END - BASE)
        self.assertEqual(report["functions"], 2)


if __name__ == "__main__":
    unittest.main()
