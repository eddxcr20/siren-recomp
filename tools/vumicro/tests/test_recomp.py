import unittest

from vumicro.recomp import RecompError, default_entries, function, unit
from vumicro.tests.support import (E_BIT, I_BIT, LOWER_NOP, UPPER_NOP, XYZ,
                                   XYZW, branch, lower_field, lower_op, pairs,
                                   upper_n)

ADD = upper_n(0x28, XYZW, 3, 1, 2)
ADD_FROM_3 = upper_n(0x28, XYZW, 4, 3, 2)
SUB = upper_n(0x2C, XYZ, 3, 1, 2)
IADDIU_5 = lower_op(0x08, 0, 5, 0, 7)
IADDIU_6 = lower_op(0x08, 0, 6, 0, 3)
JR_15 = lower_op(0x24, 0, 0, 15)
LQ_3 = lower_op(0x00, XYZW, 3, 0, 0)
LQ_1 = lower_op(0x00, XYZW, 1, 0, 0)
DIV = lower_field(0x3BC, 1, 0, 2, 0)
WAITQ = lower_field(0x3BF, 0, 0)


def nop() -> tuple[int, int]:
    return LOWER_NOP, UPPER_NOP


def stop_pair() -> tuple[int, int]:
    return LOWER_NOP, UPPER_NOP | E_BIT


def lines(code: bytes, entries: list[int] | None = None) -> list[str]:
    return function("prog", code, entries).splitlines()


def version(text: list[str], label: str) -> list[str]:
    start = text.index(f"{label}:")
    end = next(i for i in range(start + 1, len(text))
               if text[i].endswith(":") and not text[i].startswith(" "))
    return text[start + 1:end]


class EntryTest(unittest.TestCase):
    def test_entries_are_pc_zero_and_the_pairs_after_each_e_bit(self):
        code = pairs(nop(), stop_pair(), nop(), nop(), stop_pair(), nop(), nop())
        self.assertEqual(default_entries(code), [0, 24, 48])

    def test_the_entry_table_sends_other_pcs_to_the_interpreter(self):
        text = lines(pairs(stop_pair(), nop(), nop()), [0])
        self.assertIn("        &&v0, &&rc_none, &&rc_none,", text)
        self.assertIn("    if (!ps2_vu_rc_idle(rc_vu)) goto rc_none;", text)
        self.assertIn("    goto *rc_tab[rc_st->pc >> 3];", text)

    def test_a_version_checks_the_run_limit_once_for_its_pairs(self):
        body = version(lines(pairs(nop(), stop_pair(), nop())), "v0")
        self.assertEqual(body[:4], [
            "    if (PS2_UNLIKELY(rc_g + 3u > rc_limit)) {",
            "        PS2_VU_RC_LEAVE(0x0000u);",
            "    }",
            "    rc_g += 3u;",
        ])


class PairTest(unittest.TestCase):
    def test_a_pair_adds_its_cycles_and_runs_upper_then_lower(self):
        body = version(lines(pairs((IADDIU_5, ADD), stop_pair(), nop())), "v0")
        self.assertEqual(body[4:7], [
            "    rc_vu->cycle += 1u;",
            f"    vu_upper(rc_vu, 0x{ADD:08X}u);",
            f"    (void)vu_lower(rc_vu, 0x{IADDIU_5:08X}u, 0x0008u);",
        ])

    def test_a_stall_is_folded_into_the_cycles_of_the_pair(self):
        body = version(lines(pairs((LOWER_NOP, ADD), (LOWER_NOP, ADD_FROM_3),
                                   stop_pair(), nop())), "v0")
        self.assertIn("    rc_vu->cycle += 4u;", body)

    def test_an_fmac_is_snapshotted_and_published_four_pairs_later(self):
        body = version(lines(pairs((LOWER_NOP, SUB), nop(), nop(), nop(),
                                   stop_pair(), nop())), "v0")
        snap = body.index("    PS2_VU_RC_SNAP_FMAC(v0p0);")
        publish = body.index("    PS2_VU_RC_PUBLISH_MAC(v0p0);")
        self.assertEqual(body[snap - 1], f"    vu_upper(rc_vu, 0x{SUB:08X}u);")
        self.assertEqual(body[publish - 1], "    rc_vu->cycle += 1u;")
        self.assertEqual(body[:publish].count("    rc_vu->cycle += 1u;"), 5)

    def test_waitq_publishes_q_after_its_stall(self):
        body = version(lines(pairs((DIV, UPPER_NOP), (WAITQ, UPPER_NOP),
                                   stop_pair(), nop())), "v0")
        self.assertIn("    PS2_VU_RC_SNAP_Q(v0p0);", body)
        at = body.index("    rc_vu->cycle += 7u;")
        self.assertEqual(body[at + 1], "    PS2_VU_RC_PUBLISH_Q(v0p0);")

    def test_a_lower_reading_the_vf_its_upper_writes_sees_the_old_value(self):
        sq = lower_op(0x01, XYZW, 0, 3, 0)
        body = version(lines(pairs((sq, ADD), stop_pair(), nop())), "v0")
        self.assertIn(f"    PS2_VU_RC_SAVED(3, 0x{ADD:08X}u, 0x{sq:08X}u, "
                      "0x0008u, rc_br);", body)

    def test_a_lower_writing_the_vf_its_upper_writes_is_discarded(self):
        body = version(lines(pairs((LQ_3, ADD), stop_pair(), nop())), "v0")
        self.assertNotIn(f"    (void)vu_lower(rc_vu, 0x{LQ_3:08X}u, 0x0008u);",
                         body)

    def test_an_i_bit_pair_loads_i_instead_of_running_a_lower(self):
        body = version(lines(pairs((JR_15, UPPER_NOP | I_BIT), stop_pair(),
                                   nop())), "v0")
        self.assertIn(f"    PS2_VU_RC_LOI(0x{UPPER_NOP:08X}u, 0x{JR_15:08X}u);",
                      body)

    def test_the_vi_backup_count_is_stored_when_it_runs_down(self):
        body = version(lines(pairs((IADDIU_5, UPPER_NOP), nop(), stop_pair(),
                                   nop())), "v0")
        self.assertIn("    rc_vu->vib_cycles = 1u;", body)
        self.assertIn("    rc_vu->vib_cycles = 0u;", body)


class ExitTest(unittest.TestCase):
    def test_an_e_bit_writes_the_live_pipeline_and_stops(self):
        body = version(lines(pairs((LOWER_NOP, SUB), stop_pair(), nop())), "v0")
        self.assertEqual(body[-4:], [
            "    PS2_VU_RC_MOVE_FMAC(e0, v0p0);",
            "    PS2_VU_RC_RING(1u);",
            f"    PS2_VU_RC_FMAC(0u, e0, 2u, 0x{1 << 17:05X}u, 3u, {XYZ}u, 0u, 0u);",
            "    PS2_VU_RC_STOP(0x0018u);",
        ])

    def test_a_conditional_branch_goes_to_the_version_of_each_successor(self):
        code = pairs((IADDIU_5, UPPER_NOP),
                     (branch(0x29, 0, 5, 8, 0x28), UPPER_NOP), nop(),
                     stop_pair(), nop(), stop_pair(), nop())
        body = version(lines(code), "v0")
        self.assertEqual(body[-2:], ["    if (rc_tk >= 0) goto v1;",
                                     "    goto v2;"])
        self.assertIn("    rc_tk = rc_br;", body)

    def test_a_branch_out_of_the_image_leaves_with_the_live_pipeline(self):
        code = pairs((LOWER_NOP, SUB), (branch(0x20, 0, 0, 8, 0x400), UPPER_NOP),
                     nop())
        body = version(lines(code), "v0")
        self.assertEqual(body[-1], "    PS2_VU_RC_LEAVE(0x0400u);")
        self.assertIn("    PS2_VU_RC_RING(1u);", body)

    def test_jr_switches_on_the_return_points(self):
        code = pairs((branch(0x21, 15, 0, 0, 0x20), UPPER_NOP), nop(),
                     stop_pair(), nop(), (JR_15, UPPER_NOP), (IADDIU_6, UPPER_NOP))
        text = lines(code)
        jr = next(label for label in (f"v{i}" for i in range(4))
                  if f"{label}:" in text
                  and "    switch ((u32)rc_tk & PS2_VU_RC_MASK) {"
                  in version(text, label))
        body = version(text, jr)
        self.assertIn("    case 0x0010u: goto v2;", body)
        self.assertEqual(body[-1],
                         "    PS2_VU_RC_LEAVE((u32)rc_tk & PS2_VU_RC_MASK);")


class RejectedFlowTest(unittest.TestCase):
    def check(self, code: bytes, message: str) -> None:
        with self.assertRaises(RecompError) as raised:
            function("prog", code)
        self.assertEqual(str(raised.exception), message)

    def test_branch_in_a_delay_slot(self):
        self.check(pairs((JR_15, UPPER_NOP), (JR_15, UPPER_NOP), nop()),
                   "0008: salto en la ranura de retardo de 0000")

    def test_e_bit_in_a_delay_slot(self):
        self.check(pairs((JR_15, UPPER_NOP), (LOWER_NOP, UPPER_NOP | E_BIT),
                         nop()),
                   "0008: bit E en la ranura de retardo de 0000")

    def test_e_bit_on_a_branch(self):
        self.check(pairs((JR_15, UPPER_NOP | E_BIT), nop(), nop()),
                   "0000: bit E en un salto")

    def test_branch_right_after_an_e_bit(self):
        self.check(pairs((LOWER_NOP, UPPER_NOP | E_BIT), (JR_15, UPPER_NOP),
                         nop()),
                   "0008: salto justo después del bit E de 0000")

    def test_last_pair_needs_its_successor(self):
        self.check(pairs(nop(), (JR_15, UPPER_NOP)),
                   "0008: el último par necesita el siguiente")
        self.check(pairs(nop(), (LOWER_NOP, UPPER_NOP | E_BIT)),
                   "0008: el último par necesita el siguiente")


class UnitTest(unittest.TestCase):
    def test_unit_embeds_the_image_and_entries_and_registers_the_program(self):
        code = pairs(stop_pair(), nop())

        text = unit("siren_a", code, "SCES_523.30 0x226400").splitlines()

        self.assertEqual(text[:7], [
            "/* vumicro recomp: SCES_523.30 0x226400 */",
            "#define VU_EXEC_FN static inline __attribute__((always_inline))",
            '#include "ps2_vu_exec.h"',
            '#include "ps2_vu_recomp.h"',
            '#pragma GCC diagnostic ignored "-Wunused-but-set-variable"',
            "",
            "static const u8 siren_a_image[16] __attribute__((aligned(16))) = {",
        ])
        self.assertIn("static const u16 siren_a_entries[1] = {0x0000u};", text)
        self.assertEqual(text[-6:], [
            "static const ps2_vu_recomp_prog siren_a_prog = {",
            '    "siren_a", siren_a_image, 16u, siren_a_run, siren_a_entries, 1u};',
            "",
            "__attribute__((constructor)) static void siren_a_register(void) {",
            "    ps2_vu1_recomp_register(&siren_a_prog);",
            "}",
        ])

    def test_image_must_be_whole_pairs_inside_micro_memory(self):
        with self.assertRaises(RecompError):
            function("prog", bytes(12))
        with self.assertRaises(RecompError):
            function("prog", bytes(16 * 1024 + 8))


if __name__ == "__main__":
    unittest.main()
