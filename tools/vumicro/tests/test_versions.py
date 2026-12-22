import unittest

from vumicro.pipeline import FL_MAC
from vumicro.tests.support import (E_BIT, LOWER_NOP, UPPER_NOP, XYZ, branch,
                                   lower_op, pairs, upper_n)
from vumicro.versions import plan

SUB_3 = upper_n(0x2C, XYZ, 3, 1, 2)
IADDIU_5 = lower_op(0x08, 0, 5, 0, 7)
ISUBIU_1 = lower_op(0x09, 0, 1, 1, 1)
JR_15 = lower_op(0x24, 0, 0, 15)


def nop() -> tuple[int, int]:
    return LOWER_NOP, UPPER_NOP


class StraightLineTest(unittest.TestCase):
    def test_an_e_bit_ends_the_block_after_the_next_pair(self):
        p = plan(pairs((IADDIU_5, UPPER_NOP), (LOWER_NOP, UPPER_NOP | E_BIT),
                       nop(), nop()), [0])
        v = p.versions[p.entry[0]]
        self.assertEqual([x.pc for x in v.pairs], [0, 8, 16])
        self.assertEqual((v.exit.kind, v.exit.pc), ("stop", 24))

    def test_each_pair_carries_its_cycles_and_the_entries_it_publishes(self):
        code = pairs((LOWER_NOP, SUB_3), nop(), nop(), nop(),
                     (LOWER_NOP, UPPER_NOP | E_BIT), nop())
        v = plan(code, [0]).versions[0]
        self.assertEqual([x.cycles for x in v.pairs], [1] * 6)
        self.assertEqual(v.pairs[0].pushed, v.pairs[4].published[0][0])
        self.assertEqual(v.pairs[4].published[0][1], FL_MAC)
        self.assertEqual(v.live_at_exit.fmac, ())

    def test_running_off_the_image_leaves_for_the_interpreter(self):
        v = plan(pairs(nop(), (LOWER_NOP, SUB_3)), [0]).versions[0]
        self.assertEqual((v.exit.kind, v.exit.pc), ("leave", 16))
        self.assertEqual(len(v.live_at_exit.fmac), 1)


class BranchTest(unittest.TestCase):
    def count_loop(self) -> bytes:
        return pairs((ISUBIU_1, UPPER_NOP),
                     (branch(0x29, 0, 1, 8, 0), UPPER_NOP),
                     (LOWER_NOP, SUB_3),
                     (LOWER_NOP, UPPER_NOP | E_BIT), nop())

    def test_a_loop_converges_to_a_version_per_entry_state(self):
        p = plan(self.count_loop(), [0])
        heads = [v for v in p.versions if v.pc == 0]
        self.assertLessEqual(len(heads), 4)
        for v in heads:
            self.assertEqual(v.exit.kind, "cond")
            self.assertIn(p.versions[v.exit.taken].pc, (0,))
            self.assertEqual(p.versions[v.exit.fall].pc, 24)

    def test_the_loop_back_edge_carries_the_fmac_of_the_slot(self):
        p = plan(self.count_loop(), [0])
        again = [v for v in p.versions if v.pc == 0 and v.key[0]]
        self.assertTrue(again)
        self.assertEqual(again[0].entry_names.fmac[0], "e0")

    def test_a_branch_outside_the_image_leaves(self):
        code = pairs((branch(0x20, 0, 0, 0, 0x400), UPPER_NOP), nop())
        v = plan(code, [0]).versions[0]
        self.assertEqual((v.exit.kind, v.exit.pc), ("leave", 0x400))

    def test_jr_dispatches_to_every_return_point_of_a_bal(self):
        code = pairs((branch(0x21, 15, 0, 0, 0x20), UPPER_NOP), nop(),
                     (LOWER_NOP, UPPER_NOP | E_BIT), nop(),
                     (JR_15, UPPER_NOP), (IADDIU_5, UPPER_NOP))
        p = plan(code, [0])
        jr = [v for v in p.versions if v.exit.kind == "jump"]
        self.assertEqual(len(jr), 1)
        self.assertEqual(sorted(jr[0].exit.targets), [16])
        self.assertEqual(p.versions[jr[0].exit.targets[16]].pc, 16)


    def test_jr_also_returns_to_an_address_an_iaddiu_loads_into_its_vi(self):
        load_link = lower_op(0x08, 0, 15, 0, 0x30 // 8)
        code = pairs((load_link, UPPER_NOP),
                     (branch(0x20, 0, 0, 8, 0x40), UPPER_NOP), nop(),
                     (LOWER_NOP, UPPER_NOP | E_BIT), nop(),
                     (LOWER_NOP, UPPER_NOP | E_BIT), nop(), nop(),
                     (JR_15, UPPER_NOP), nop())
        p = plan(code, [0])
        self.assertIn(0x30, p.returns)
        jr = [v for v in p.versions if v.exit.kind == "jump"][0]
        self.assertEqual(p.versions[jr.exit.targets[0x30]].pc, 0x30)

    def test_each_jr_dispatches_only_to_the_returns_of_its_callers(self):
        code = pairs((branch(0x21, 15, 0, 0x00, 0x40), UPPER_NOP), nop(),
                     (branch(0x21, 15, 0, 0x10, 0x60), UPPER_NOP), nop(),
                     (LOWER_NOP, UPPER_NOP | E_BIT), nop(), nop(), nop(),
                     (JR_15, UPPER_NOP), nop(), nop(), nop(),
                     (JR_15, UPPER_NOP), nop())
        p = plan(code, [0])
        jr = {v.pc: sorted(v.exit.targets) for v in p.versions
              if v.exit.kind == "jump"}
        self.assertEqual(p.returns, (0x10, 0x20))
        self.assertEqual(jr, {0x40: [0x10], 0x60: [0x20]})

    def test_a_jr_with_an_unknown_link_dispatches_to_every_return_point(self):
        code = pairs((branch(0x21, 15, 0, 0x00, 0x40), UPPER_NOP), nop(),
                     (branch(0x21, 15, 0, 0x10, 0x40), UPPER_NOP), nop(),
                     (LOWER_NOP, UPPER_NOP | E_BIT), nop(), nop(), nop(),
                     (JR_15, UPPER_NOP), nop())
        p = plan(code, [0, 0x40])
        jr = [sorted(v.exit.targets) for v in p.versions if v.exit.kind == "jump"]
        self.assertEqual(jr, [[0x10, 0x20]])

    def test_an_iaddiu_into_a_vi_no_jr_uses_is_not_a_return_point(self):
        code = pairs((IADDIU_5, UPPER_NOP), (JR_15, UPPER_NOP), nop())
        self.assertEqual(plan(code, [0]).returns, ())


class MovesTest(unittest.TestCase):
    def test_live_entries_are_renamed_oldest_first_at_a_jump(self):
        code = pairs((LOWER_NOP, SUB_3), (branch(0x20, 0, 0, 8, 0x20), SUB_3),
                     nop(), nop(), (LOWER_NOP, UPPER_NOP | E_BIT), nop())
        p = plan(code, [0])
        first = p.versions[p.entry[0]]
        names = [new for new, _ in first.exit.moves.fmac]
        self.assertEqual(names, ["e0", "e1"])
        self.assertEqual([old for _, old in first.exit.moves.fmac],
                         [x.pushed for x in first.pairs if x.pushed])


if __name__ == "__main__":
    unittest.main()
