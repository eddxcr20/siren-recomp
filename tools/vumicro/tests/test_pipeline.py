import unittest

from vumicro.pipeline import Pipeline
from vumicro.tests.support import (I_BIT, LOWER_NOP, UPPER_NOP, XYZ, XYZW,
                                   lower_field, lower_ialu, lower_op,
                                   upper_n)

SUB_3 = upper_n(0x2C, XYZ, 3, 1, 2)
SUB_4 = upper_n(0x2C, XYZ, 4, 1, 2)
ADD_3 = upper_n(0x28, XYZW, 3, 1, 2)
ADD_4_FROM_3 = upper_n(0x28, XYZW, 4, 3, 2)
MAX_5 = upper_n(0x2B, XYZ, 5, 2, 2)
DIV = lower_field(0x3BC, 1, 0, 2, 0)
WAITQ = lower_field(0x3BF, 0, 0)
ESQRT = lower_field(0x7BC, 1, 0)
WAITP = lower_field(0x7BF, 0, 0)
ILW_5 = lower_op(0x04, XYZW, 5, 0)
IBNE_5 = lower_op(0x29, 0, 5, 0, 2)
IADDIU_5 = lower_op(0x08, 0, 5, 0, 1)
IADD_6 = lower_ialu(0x30, 6, 5, 0)


def run(pairs: list[tuple[int, int]]) -> tuple[Pipeline, list]:
    pipe = Pipeline()
    steps = [pipe.step(lo, up, f"p{i}") for i, (lo, up) in enumerate(pairs)]
    return pipe, steps


def nops(n: int) -> list[tuple[int, int]]:
    return [(LOWER_NOP, UPPER_NOP)] * n


class FlagPipelineTest(unittest.TestCase):
    def test_fmac_flags_become_visible_four_pairs_after_the_fmac(self):
        _, steps = run(nops(1) + [(LOWER_NOP, SUB_3)] + nops(5))
        self.assertEqual([s.published for s in steps[2:5]], [(), (), ()])
        self.assertEqual(steps[5].published, (("p1", 1 << 17),))

    def test_two_fmacs_publish_in_issue_order(self):
        _, steps = run(nops(1) + [(LOWER_NOP, SUB_3)] + nops(1)
                       + [(LOWER_NOP, SUB_4)] + nops(4))
        self.assertEqual(steps[5].published, (("p1", 1 << 17),))
        self.assertEqual(steps[7].published, (("p3", 1 << 17),))

    def test_an_fmac_that_sets_no_flags_still_publishes_the_mac(self):
        _, steps = run([(LOWER_NOP, MAX_5)] + nops(4))
        self.assertEqual(steps[4].published, (("p0", 0),))

    def test_live_entries_are_drained_in_order(self):
        pipe, _ = run([(LOWER_NOP, SUB_3), (LOWER_NOP, SUB_4)])
        self.assertEqual(pipe.live_fmac(), ["p0", "p1"])


class StallTest(unittest.TestCase):
    def test_an_upper_reading_a_vf_in_flight_waits_for_its_write(self):
        pipe, steps = run([(LOWER_NOP, ADD_3), (LOWER_NOP, ADD_4_FROM_3)])
        self.assertEqual(steps[1].stall, 3)
        self.assertEqual(pipe.cycle, 5)

    def test_a_branch_waits_for_an_integer_load_it_reads(self):
        _, steps = run([(ILW_5, UPPER_NOP), (IBNE_5, UPPER_NOP)])
        self.assertEqual(steps[1].stall, 3)

    def test_a_branch_right_after_an_iaddiu_reads_the_backed_up_vi(self):
        _, steps = run([(IADDIU_5, UPPER_NOP), (IBNE_5, UPPER_NOP),
                        (LOWER_NOP, UPPER_NOP)])
        self.assertEqual(steps[0].vib_after, (2, 5))
        self.assertEqual(steps[1].vib_before, (1, 5))
        self.assertEqual(steps[2].vib_before, (0, 5))

    def test_a_backup_of_the_same_vi_only_restarts_the_count(self):
        _, steps = run([(IADDIU_5, UPPER_NOP), (IADDIU_5, UPPER_NOP)])
        self.assertEqual(steps[1].vib_before, (1, 5))
        self.assertEqual(steps[1].vib_after, (2, 5))

    def test_iadd_backs_up_its_destination(self):
        _, steps = run([(IADD_6, UPPER_NOP)])
        self.assertEqual(steps[0].vib_after, (2, 6))


class QPTest(unittest.TestCase):
    def test_q_is_published_seven_cycles_after_div(self):
        _, steps = run([(DIV, UPPER_NOP)] + nops(7))
        self.assertEqual([s.q for s in steps[1:7]], [None] * 6)
        self.assertEqual(steps[7].q, "p0")

    def test_waitq_stalls_until_q_and_publishes_it(self):
        pipe, steps = run([(DIV, UPPER_NOP), (WAITQ, UPPER_NOP)])
        self.assertEqual(steps[1].stall, 6)
        self.assertEqual(steps[1].q, "p0")
        self.assertEqual(pipe.cycle, 8)

    def test_p_is_published_twelve_cycles_after_esqrt(self):
        _, steps = run([(ESQRT, UPPER_NOP)] + nops(12))
        self.assertEqual(steps[11].p, None)
        self.assertEqual(steps[12].p, "p0")

    def test_waitp_takes_one_cycle_off_the_efu_like_pcsx2(self):
        pipe, steps = run([(ESQRT, UPPER_NOP), (WAITP, UPPER_NOP)])
        self.assertEqual(steps[1].stall, 10)
        self.assertEqual(steps[1].p, "p0")
        self.assertEqual(pipe.cycle, 12)


class IBitTest(unittest.TestCase):
    def test_an_i_bit_pair_runs_no_lower_pipeline(self):
        _, steps = run([(DIV, UPPER_NOP | I_BIT)] + nops(8))
        self.assertTrue(all(s.q is None for s in steps))


class KeyTest(unittest.TestCase):
    def test_the_state_is_the_same_at_any_absolute_cycle(self):
        a, _ = run([(LOWER_NOP, SUB_3)])
        b, _ = run(nops(9) + [(LOWER_NOP, SUB_3)])
        self.assertEqual(a.key(), b.key())

    def test_the_age_of_an_entry_is_part_of_the_state(self):
        a, _ = run([(LOWER_NOP, ADD_3)])
        b, _ = run([(LOWER_NOP, ADD_3)] + nops(1))
        self.assertNotEqual(a.key(), b.key())

    def test_a_stall_publishes_the_entry_it_waited_for(self):
        a, steps = run([(LOWER_NOP, ADD_3), (LOWER_NOP, ADD_4_FROM_3)])
        self.assertEqual(steps[1].published, (("p0", 1 << 17),))
        self.assertEqual(a.live_fmac(), ["p1"])

    def test_a_pipeline_rebuilt_from_its_key_steps_the_same(self):
        a, _ = run([(DIV, ADD_3), (IADDIU_5, UPPER_NOP)])
        b = Pipeline.from_key(a.key(), ["e0"], "q0", None)
        sa = a.step(WAITQ, ADD_4_FROM_3, "x")
        sb = b.step(WAITQ, ADD_4_FROM_3, "x")
        self.assertEqual((sa.stall, sa.q is not None, len(sa.published)),
                         (sb.stall, sb.q is not None, len(sb.published)))
        self.assertEqual(a.key(), b.key())


if __name__ == "__main__":
    unittest.main()
