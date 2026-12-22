import unittest

from vumicro.decode import disasm
from vumicro.links import (Clobber, Copy, Kill, Load, Set, Shift, Store, Use,
                           effects, jump_targets, live_links)
from vumicro.tests.support import (E_BIT, LOWER_NOP, UPPER_NOP, X, XYZW, Y,
                                   branch, lower_ialu, lower_op, lower_special,
                                   pairs)

JR_15 = lower_op(0x24, 0, 0, 15)
JR_1 = lower_op(0x24, 0, 0, 1)
PUSH = lower_ialu(0x32, 0x1F, 14, 14)
POP = lower_ialu(0x32, 1, 14, 14)
SAVE_15 = lower_op(0x05, X, 15, 14, 0)
RESTORE_15 = lower_op(0x04, X, 15, 14, 0)
RESTORE_1 = lower_op(0x04, X, 1, 14, 0)
KEEP_15 = lower_op(0x05, Y, 15, 0, 46)
RELOAD_15 = lower_op(0x04, Y, 15, 0, 46)
TO_4 = lower_ialu(0x30, 4, 0, 15)
FROM_4 = lower_ialu(0x30, 15, 0, 4)


def nop() -> tuple[int, int]:
    return LOWER_NOP, UPPER_NOP


def stop() -> tuple[int, int]:
    return LOWER_NOP, UPPER_NOP | E_BIT


def low(word: int) -> tuple[int, int]:
    return word, UPPER_NOP


def bal(pc: int, target: int) -> tuple[int, int]:
    return low(branch(0x21, 15, 0, pc, target))


def b(pc: int, target: int) -> tuple[int, int]:
    return low(branch(0x20, 0, 0, pc, target))


def link(reg: int, pc: int) -> tuple[int, int]:
    return low(lower_op(0x08, 0, reg, 0, pc // 8))


def targets(code: bytes, entries: list[int]) -> dict:
    listing = disasm(code, 0)
    returns = tuple(sorted({pair.pc + 16 for pair in listing
                            if pair.lower.branch
                            and (pair.lower_word >> 25) & 0x7F in (0x21, 0x25)}))
    return jump_targets(listing, returns, entries)


def first(word: int, pc: int = 0):
    pair = disasm(bytes(pc) + pairs(low(word)), 0)[pc // 8]
    return effects(pair)


class EffectsTest(unittest.TestCase):
    def test_a_bal_sets_its_link_to_the_pair_after_the_delay_slot(self):
        self.assertEqual(first(branch(0x21, 15, 0, 0x20, 0x80), 0x20),
                         (Set(15, 0x30 // 8),))

    def test_a_jr_uses_its_register(self):
        self.assertEqual(first(JR_15), (Use(15),))

    def test_an_iaddiu_from_vi00_sets_a_constant(self):
        self.assertEqual(first(lower_op(0x08, 0, 15, 0, 0xC2)), (Set(15, 0xC2),))

    def test_an_iadd_with_vi00_copies(self):
        self.assertEqual(first(TO_4), (Copy(4, 15),))
        self.assertEqual(first(lower_ialu(0x35, 4, 0, 0)), (Set(4, 0),))

    def test_iaddi_on_vi14_moves_the_stack(self):
        self.assertEqual(first(PUSH), (Shift(-1),))
        self.assertEqual(first(POP), (Shift(1),))

    def test_isw_and_ilw_on_vi14_use_stack_slots_per_field(self):
        self.assertEqual(first(lower_op(0x05, X, 15, 14, -1)),
                         (Store(("s", -1, X), 15),))
        self.assertEqual(first(RESTORE_15), (Load(15, ("s", 0, X)),))

    def test_isw_and_ilw_on_vi00_use_absolute_slots(self):
        self.assertEqual(first(KEEP_15), (Store(("a", 46, Y), 15),))
        self.assertEqual(first(RELOAD_15), (Load(15, ("a", 46, Y)),))

    def test_sqd_on_vi14_pushes_and_clobbers_the_whole_qword(self):
        self.assertEqual(first(lower_special(0x37F, XYZW, 14, 8)),
                         (Shift(-1), Clobber(("s", 0, 8)), Clobber(("s", 0, 4)),
                          Clobber(("s", 0, 2)), Clobber(("s", 0, 1))))

    def test_any_other_vi_write_kills_the_register(self):
        self.assertEqual(first(lower_ialu(0x34, 15, 15, 2)), (Kill(15),))

    def test_a_vi14_write_that_is_not_a_shift_kills_it(self):
        self.assertEqual(first(lower_op(0x08, 0, 14, 0, 0x400)), (Kill(14),))
        self.assertEqual(first(lower_ialu(0x34, 14, 14, 2)), (Kill(14),))


class TargetsTest(unittest.TestCase):
    def test_each_subroutine_returns_only_to_its_own_caller(self):
        code = pairs(bal(0x00, 0x40), nop(), bal(0x10, 0x60), nop(),
                     stop(), nop(), nop(), nop(),
                     low(JR_15), nop(), nop(), nop(),
                     low(JR_15), nop())
        self.assertEqual(targets(code, [0]),
                         {0x40: frozenset({0x10}), 0x60: frozenset({0x20})})

    def test_a_shared_subroutine_returns_to_every_caller(self):
        code = pairs(bal(0x00, 0x40), nop(), bal(0x10, 0x40), nop(),
                     stop(), nop(), nop(), nop(),
                     low(JR_15), nop())
        self.assertEqual(targets(code, [0]), {0x40: frozenset({0x10, 0x20})})

    def test_a_link_saved_on_the_stack_survives_a_nested_call(self):
        code = pairs(bal(0x00, 0x30), nop(), stop(), nop(), nop(), nop(),
                     low(PUSH), low(SAVE_15), bal(0x40, 0x70), nop(),
                     low(RESTORE_15), low(JR_15), low(POP), nop(),
                     low(JR_15), nop())
        self.assertEqual(targets(code, [0]),
                         {0x58: frozenset({0x10}), 0x70: frozenset({0x50})})

    def test_a_link_saved_in_an_absolute_slot_survives_a_nested_call(self):
        code = pairs(bal(0x00, 0x30), nop(), stop(), nop(), nop(), nop(),
                     low(KEEP_15), bal(0x38, 0x68), nop(),
                     low(RELOAD_15), nop(), low(JR_15), nop(),
                     low(JR_15), nop())
        self.assertEqual(targets(code, [0]),
                         {0x58: frozenset({0x10}), 0x68: frozenset({0x48})})

    def test_a_link_copied_to_another_register_survives_a_nested_call(self):
        code = pairs(bal(0x00, 0x30), nop(), stop(), nop(), nop(), nop(),
                     low(TO_4), bal(0x38, 0x68), nop(),
                     low(FROM_4), nop(), low(JR_15), nop(),
                     low(JR_15), nop())
        self.assertEqual(targets(code, [0]),
                         {0x58: frozenset({0x10}), 0x68: frozenset({0x48})})

    def test_a_link_loaded_into_another_register_reaches_its_jr(self):
        code = pairs(bal(0x00, 0x30), nop(), stop(), nop(), nop(), nop(),
                     low(PUSH), low(SAVE_15), low(RESTORE_1), low(JR_1), low(POP),
                     nop())
        self.assertEqual(targets(code, [0]), {0x48: frozenset({0x10})})

    def test_an_iaddiu_link_returns_where_it_points(self):
        code = pairs(link(15, 0x20), b(0x08, 0x40), nop(), nop(),
                     stop(), nop(), nop(), nop(), low(JR_15), nop())
        self.assertEqual(targets(code, [0]), {0x40: frozenset({0x20})})

    def test_the_link_stays_in_its_register_after_the_return(self):
        again = branch(0x29, 0, 2, 0x10, 0x40)
        code = pairs(link(15, 0x10), nop(), low(again), nop(),
                     stop(), nop(), nop(), nop(), low(JR_15), nop())
        self.assertEqual(targets(code, [0]), {0x40: frozenset({0x10})})

    def test_a_jr_reached_without_a_link_is_unknown(self):
        code = pairs(bal(0x00, 0x30), nop(), stop(), nop(), nop(), nop(),
                     low(JR_15), nop())
        self.assertEqual(targets(code, [0, 0x30]), {0x30: None})

    def test_a_jr_right_after_its_register_is_set_reads_the_new_value(self):
        code = pairs(link(15, 0x20), low(JR_15), nop(), nop(),
                     stop(), nop())
        self.assertEqual(targets(code, [0]), {0x08: frozenset({0x20})})

    def test_a_jr_after_a_delay_slot_that_copies_its_link_reads_the_copy(self):
        code = pairs(bal(0x00, 0x20), nop(), stop(), nop(),
                     low(lower_op(0x08, 0, 4, 0, 0x38 // 8)),
                     low(branch(0x20, 0, 0, 0x28, 0x50)), low(FROM_4), stop(),
                     nop(), nop(), low(JR_15), nop())
        self.assertEqual(targets(code, [0]), {0x50: frozenset({0x38})})

    def test_an_unknown_jr_does_not_carry_its_state_anywhere(self):
        code = pairs(low(JR_15), nop(), stop(), nop(),
                     bal(0x20, 0x40), nop(), low(JR_15), nop(),
                     low(JR_15), nop())
        self.assertEqual(targets(code, [0, 0x20]),
                         {0x00: None, 0x30: frozenset({0x30}),
                          0x40: frozenset({0x30})})

    def test_too_many_states_give_every_jr_up(self):
        code = pairs(bal(0x00, 0x30), nop(), stop(), nop(), nop(), nop(),
                     low(JR_15), nop())
        self.assertEqual(jump_targets(disasm(code, 0), (0x10,), [0], limit=2),
                         {})


class LiveTest(unittest.TestCase):
    def test_a_register_only_a_jr_reads_is_live_until_its_definition(self):
        code = pairs(link(15, 0x20), nop(), low(JR_15), nop(), stop(), nop())
        live = live_links(disasm(code, 0), (0x20,))
        self.assertNotIn(15, live[0x00])
        self.assertIn(15, live[0x08])
        self.assertIn(15, live[0x10])
        self.assertNotIn(15, live[0x18])

    def test_a_register_no_jr_needs_is_never_live(self):
        code = pairs(link(1, 0x20), low(lower_special(0x6FC, 0, 0, 1)), nop(),
                     low(JR_15), nop(), stop(), nop())
        live = live_links(disasm(code, 0), (0x20,))
        self.assertTrue(all(1 not in regs for regs in live.values()))

    def test_a_store_of_a_field_some_jr_loads_keeps_its_source_live(self):
        code = pairs(low(SAVE_15), low(RESTORE_1), low(JR_1), nop(),
                     stop(), nop())
        live = live_links(disasm(code, 0), ())
        self.assertIn(15, live[0x00])


if __name__ == "__main__":
    unittest.main()
