import unittest
from pathlib import Path

from vumicro.decode import disasm
from vumicro.selftest import PROGRAMS, include

RUNTIME_INCLUDE = (Path(__file__).resolve().parents[3]
                   / "runtime" / "src" / "ps2_vu_rc_selftest.inc")


class SelftestTest(unittest.TestCase):
    def test_runtime_include_is_the_current_generator_output(self):
        self.assertEqual(RUNTIME_INCLUDE.read_text(), include())

    def test_programs_disassemble_as_written(self):
        listings = {p.name: [pair.lower.text for pair in disasm(p.image(), 0)]
                    for p in PROGRAMS}

        self.assertEqual(listings["vu_rc_loop"][1], "B 0000")
        self.assertEqual(listings["vu_rc_call"][0], "BAL vi15, 0020")
        self.assertEqual(listings["vu_rc_call"][5], "JR vi15")
        self.assertEqual(listings["vu_rc_count"][1],
                         "ISUBIU vi01, vi01, 0x1")
        self.assertEqual(listings["vu_rc_count"][3],
                         "IBNE vi00, vi01, 0008")


if __name__ == "__main__":
    unittest.main()
