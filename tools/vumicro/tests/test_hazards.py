import unittest

from vumicro.decode import disasm
from vumicro.hazards import scan
from vumicro.tests.support import (I_BIT, LOWER_NOP, UPPER_NOP, X, XYZW, Y,
                                   branch, lower_op, lower_special, pairs,
                                   upper_n, upper_s)

MULAX_VF05_VF04X = upper_s(0x18, XYZW, 5, 4)
LQ_VF05 = lower_op(0x00, XYZW, 5, 0, 8)
MULQ_VF01_VF02 = upper_n(0x1C, XYZW, 1, 2, 0)
MFP_VF04 = lower_special(0x67C, XYZW, 4)
FMAND_VI01 = lower_op(0x1A, 0, 1, 1)
FCGET_VI03 = lower_op(0x1C, 0, 3)


def pcs(found: tuple) -> list[int]:
    return [p.pc for p in found]


class LowerFeedsUpperTest(unittest.TestCase):
    def test_a_lower_write_to_a_field_the_upper_reads_is_reported(self):
        listing = disasm(pairs((LQ_VF05, MULAX_VF05_VF04X)), 0x150)

        self.assertEqual(pcs(scan(listing).lower_feeds_upper), [0x150])

    def test_disjoint_fields_vf00_and_other_registers_are_not(self):
        listing = disasm(pairs(
            (lower_op(0x00, X, 5, 0, 8), upper_s(0x18, Y, 5, 4)),
            (lower_op(0x00, XYZW, 0, 0, 8), upper_s(0x18, XYZW, 0, 4)),
            (lower_op(0x00, XYZW, 6, 0, 8), MULAX_VF05_VF04X),
            (0x3FC00000, UPPER_NOP | I_BIT)), 0)

        self.assertEqual(scan(listing).lower_feeds_upper, ())


class SameVfWrittenTest(unittest.TestCase):
    def test_both_units_writing_one_vf_is_reported(self):
        listing = disasm(pairs(
            (lower_special(0x33C, XYZW, 3, 4), upper_n(0x2A, X, 3, 2, 7)),
            (lower_special(0x33C, XYZW, 3, 4), upper_n(0x2A, X, 8, 2, 7))),
            0x40)

        self.assertEqual(pcs(scan(listing).both_write_vf), [0x40])


class BranchAfterViWriteTest(unittest.TestCase):
    def test_a_branch_reading_the_vi_the_previous_lower_wrote(self):
        listing = disasm(pairs(
            (FMAND_VI01, UPPER_NOP),
            (branch(0x29, 1, 0, 0x108, 0x200), UPPER_NOP),
            (lower_op(0x04, X, 0, 14, 0), UPPER_NOP),
            (branch(0x29, 0, 0, 0x118, 0x200), UPPER_NOP),
            (0x00000001, UPPER_NOP | I_BIT),
            (branch(0x29, 1, 0, 0x128, 0x200), UPPER_NOP)), 0x100)

        found = scan(listing).branch_reads_fresh_vi

        self.assertEqual([(prev.pc, br.pc) for prev, br in found],
                         [(0x100, 0x108)])


class CensusTest(unittest.TestCase):
    def test_flag_reads_q_reads_and_p_reads_are_listed(self):
        listing = disasm(pairs(
            (FCGET_VI03, UPPER_NOP),
            (LOWER_NOP, MULQ_VF01_VF02),
            (MFP_VF04, UPPER_NOP),
            (FMAND_VI01, MULQ_VF01_VF02)), 0)

        report = scan(listing)

        self.assertEqual(pcs(report.flag_reads), [0x00, 0x18])
        self.assertEqual(pcs(report.q_reads), [0x08, 0x18])
        self.assertEqual(pcs(report.p_reads), [0x10])


if __name__ == "__main__":
    unittest.main()
