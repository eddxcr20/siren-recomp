import unittest

from vumicro.decode import Op, decode_lower, decode_pair, decode_upper, disasm
from vumicro.tests.support import (E_BIT, I_BIT, LOWER_NOP, UPPER_NOP, W, X,
                                   XYZ, XYZW, Y, Z, branch, lower_field,
                                   lower_ialu, lower_op, lower_special, pairs,
                                   upper_bc, upper_n, upper_s)


XY = X | Y


class UpperTest(unittest.TestCase):
    def check(self, cases: list[tuple[int, Op]]) -> None:
        for word, expected in cases:
            with self.subTest(expected.text):
                self.assertEqual(decode_upper(word), expected)

    def test_broadcast_ops_read_one_field_of_ft(self):
        self.check([
            (upper_bc(0x08, XYZW, 23, 8, 4, 3),
             Op("MADDw.xyzw vf23, vf08, vf04w", vf_reads=((8, XYZW), (4, W)),
                vf_write=(23, XYZW), acc_read=True, mac=True)),
            (upper_bc(0x00, XYZ, 1, 2, 3, 0),
             Op("ADDx.xyz vf01, vf02, vf03x", vf_reads=((2, XYZ), (3, X)),
                vf_write=(1, XYZ), mac=True)),
            (upper_bc(0x10, XYZW, 1, 2, 3, 1),
             Op("MAXy.xyzw vf01, vf02, vf03y", vf_reads=((2, XYZW), (3, Y)),
                vf_write=(1, XYZW))),
        ])

    def test_broadcast_ops_into_acc(self):
        self.check([
            (upper_s(0x09, XYZW, 6, 4),
             Op("MADDAy.xyzw ACC, vf06, vf04y", vf_reads=((6, XYZW), (4, Y)),
                acc_read=True, acc_write=True, mac=True)),
            (upper_s(0x18, XYZW, 5, 4),
             Op("MULAx.xyzw ACC, vf05, vf04x", vf_reads=((5, XYZW), (4, X)),
                acc_write=True, mac=True)),
        ])

    def test_vector_ops_read_the_same_fields_of_fs_and_ft(self):
        self.check([
            (upper_n(0x2A, XYZ, 3, 2, 7),
             Op("MUL.xyz vf03, vf02, vf07", vf_reads=((2, XYZ), (7, XYZ)),
                vf_write=(3, XYZ), mac=True)),
            (upper_n(0x2D, XYZW, 3, 2, 7),
             Op("MSUB.xyzw vf03, vf02, vf07", vf_reads=((2, XYZW), (7, XYZW)),
                vf_write=(3, XYZW), acc_read=True, mac=True)),
            (upper_n(0x2F, Z, 3, 2, 7),
             Op("MINI.z vf03, vf02, vf07", vf_reads=((2, Z), (7, Z)),
                vf_write=(3, Z))),
            (upper_s(0x2A, XYZW, 2, 7),
             Op("MULA.xyzw ACC, vf02, vf07", vf_reads=((2, XYZW), (7, XYZW)),
                acc_write=True, mac=True)),
            (upper_s(0x2D, X, 2, 7),
             Op("MSUBA.x ACC, vf02, vf07", vf_reads=((2, X), (7, X)),
                acc_read=True, acc_write=True, mac=True)),
        ])

    def test_q_and_i_forms_read_the_q_and_i_registers(self):
        self.check([
            (upper_n(0x1C, XYZW, 1, 2, 0),
             Op("MULq.xyzw vf01, vf02, Q", vf_reads=((2, XYZW),),
                vf_write=(1, XYZW), q_read=True, mac=True)),
            (upper_n(0x22, XYZ, 1, 2, 0),
             Op("ADDi.xyz vf01, vf02, I", vf_reads=((2, XYZ),),
                vf_write=(1, XYZ), i_read=True, mac=True)),
            (upper_n(0x1D, XYZW, 1, 2, 0),
             Op("MAXi.xyzw vf01, vf02, I", vf_reads=((2, XYZW),),
                vf_write=(1, XYZW), i_read=True)),
            (upper_s(0x1C, XYZW, 2, 0),
             Op("MULAq.xyzw ACC, vf02, Q", vf_reads=((2, XYZW),),
                acc_write=True, q_read=True, mac=True)),
            (upper_s(0x23, XYZW, 2, 0),
             Op("MADDAi.xyzw ACC, vf02, I", vf_reads=((2, XYZW),),
                acc_read=True, acc_write=True, i_read=True, mac=True)),
        ])

    def test_outer_products_use_xyz(self):
        self.check([
            (upper_n(0x2E, XYZ, 4, 5, 6),
             Op("OPMSUB.xyz vf04, vf05, vf06", vf_reads=((5, XYZ), (6, XYZ)),
                vf_write=(4, XYZ), acc_read=True, mac=True)),
            (upper_s(0x2E, XYZ, 5, 6),
             Op("OPMULA.xyz ACC, vf05, vf06", vf_reads=((5, XYZ), (6, XYZ)),
                acc_write=True, mac=True)),
        ])

    def test_conversions_abs_and_clip(self):
        self.check([
            (upper_s(0x10, XYZW, 1, 2),
             Op("ITOF0.xyzw vf02, vf01", vf_reads=((1, XYZW),),
                vf_write=(2, XYZW))),
            (upper_s(0x15, XY, 1, 2),
             Op("FTOI4.xy vf02, vf01", vf_reads=((1, XY),), vf_write=(2, XY))),
            (upper_s(0x1D, XYZ, 1, 2),
             Op("ABS.xyz vf02, vf01", vf_reads=((1, XYZ),), vf_write=(2, XYZ))),
            (upper_s(0x1F, XYZ, 5, 6),
             Op("CLIPw.xyz vf05, vf06w", vf_reads=((5, XYZ), (6, W)),
                clip_write=True)),
        ])

    def test_nop_and_unknown_codes(self):
        self.check([
            (UPPER_NOP, Op("NOP")),
            (upper_s(0x2B, XYZW, 1, 2), Op("?S2B")),
        ])

    def test_the_flag_bits_do_not_change_the_operation(self):
        self.assertEqual(decode_upper(UPPER_NOP | E_BIT | I_BIT), Op("NOP"))


class LowerTest(unittest.TestCase):
    def check(self, cases: list[tuple[int, Op]], pc: int = 0) -> None:
        for word, expected in cases:
            with self.subTest(expected.text):
                self.assertEqual(decode_lower(word, pc), expected)

    def test_loads_and_stores(self):
        self.check([
            (lower_op(0x00, XYZW, 5, 0, 8),
             Op("LQ.xyzw vf05, 8(vi00)", vf_write=(5, XYZW), vi_reads=(0,))),
            (lower_op(0x00, X, 5, 2, -1),
             Op("LQ.x vf05, -1(vi02)", vf_write=(5, X), vi_reads=(2,))),
            (lower_op(0x01, XYZ, 4, 3, 2),
             Op("SQ.xyz vf03, 2(vi04)", vf_reads=((3, XYZ),), vi_reads=(4,))),
            (lower_op(0x04, X, 15, 14, 0),
             Op("ILW.x vi15, 0(vi14)", vi_reads=(14,), vi_write=15)),
            (lower_op(0x05, X, 1, 2, 3),
             Op("ISW.x vi01, 3(vi02)", vi_reads=(2, 1))),
            (lower_special(0x37C, XYZ, 7, 4),
             Op("LQI.xyz vf07, (vi04++)", vf_write=(7, XYZ), vi_reads=(4,),
                vi_write=4)),
            (lower_special(0x37E, XYZW, 7, 4),
             Op("LQD.xyzw vf07, (--vi04)", vf_write=(7, XYZW), vi_reads=(4,),
                vi_write=4)),
            (lower_special(0x37D, XYZW, 5, 3),
             Op("SQI.xyzw vf03, (vi05++)", vf_reads=((3, XYZW),),
                vi_reads=(5,), vi_write=5)),
            (lower_special(0x37F, Y, 5, 3),
             Op("SQD.y vf03, (--vi05)", vf_reads=((3, Y),), vi_reads=(5,),
                vi_write=5)),
            (lower_special(0x3FE, X, 1, 2),
             Op("ILWR.x vi01, (vi02)", vi_reads=(2,), vi_write=1)),
            (lower_special(0x3FF, X, 1, 2),
             Op("ISWR.x vi01, (vi02)", vi_reads=(2, 1))),
        ])

    def test_integer_ops(self):
        self.check([
            (lower_op(0x08, 0x7FFF >> 11, 1, 2, 0x7FF),
             Op("IADDIU vi01, vi02, 0x7fff", vi_reads=(2,), vi_write=1)),
            (lower_op(0x09, 0, 1, 2, 0x10),
             Op("ISUBIU vi01, vi02, 0x10", vi_reads=(2,), vi_write=1)),
            (lower_ialu(0x30, 3, 1, 2),
             Op("IADD vi03, vi01, vi02", vi_reads=(1, 2), vi_write=3)),
            (lower_ialu(0x35, 3, 1, 2),
             Op("IOR vi03, vi01, vi02", vi_reads=(1, 2), vi_write=3)),
            (lower_ialu(0x32, 0x1F, 1, 4),
             Op("IADDI vi04, vi01, -1", vi_reads=(1,), vi_write=4)),
            (lower_ialu(0x32, 5, 1, 4),
             Op("IADDI vi04, vi01, 5", vi_reads=(1,), vi_write=4)),
        ])

    def test_moves_between_register_files(self):
        self.check([
            (lower_special(0x33C, XYZW, 8, 4),
             Op("MOVE.xyzw vf08, vf04", vf_reads=((4, XYZW),),
                vf_write=(8, XYZW))),
            (LOWER_NOP, Op("NOP")),
            (lower_special(0x33D, XYZ, 1, 2),
             Op("MR32.xyz vf01, vf02", vf_reads=((2, Y | Z | W),),
                vf_write=(1, XYZ))),
            (lower_special(0x33D, W, 1, 2),
             Op("MR32.w vf01, vf02", vf_reads=((2, X),), vf_write=(1, W))),
            (lower_field(0x3FC, 2, 1, 1),
             Op("MTIR vi01, vf02y", vf_reads=((2, Y),), vi_write=1)),
            (lower_special(0x3FD, XYZW, 3, 4),
             Op("MFIR.xyzw vf03, vi04", vf_write=(3, XYZW), vi_reads=(4,))),
        ])

    def test_fdiv_and_efu_write_q_and_p(self):
        self.check([
            (lower_field(0x3BC, 1, 0, 2, 3),
             Op("DIV Q, vf01x, vf02w", vf_reads=((1, X), (2, W)),
                q_write=True)),
            (lower_field(0x3BD, 0, 0, 2, 3),
             Op("SQRT Q, vf02w", vf_reads=((2, W),), q_write=True)),
            (lower_field(0x3BE, 1, 2, 2, 1),
             Op("RSQRT Q, vf01z, vf02y", vf_reads=((1, Z), (2, Y)),
                q_write=True)),
            (lower_special(0x3BF), Op("WAITQ")),
            (lower_field(0x77E, 5, 0), Op("ESUM P, vf05",
                                          vf_reads=((5, XYZW),), p_write=True)),
            (lower_field(0x73E, 5, 0), Op("ELENG P, vf05",
                                          vf_reads=((5, XYZ),), p_write=True)),
            (lower_field(0x77C, 5, 0), Op("EATANxy P, vf05",
                                          vf_reads=((5, X | Y),),
                                          p_write=True)),
            (lower_field(0x77D, 5, 0), Op("EATANxz P, vf05",
                                          vf_reads=((5, X | Z),),
                                          p_write=True)),
            (lower_field(0x7BD, 5, 3), Op("ERSQRT P, vf05w",
                                          vf_reads=((5, W),), p_write=True)),
            (lower_special(0x7BF), Op("WAITP")),
            (lower_special(0x67C, XYZW, 4),
             Op("MFP.xyzw vf04, P", vf_write=(4, XYZW), p_read=True)),
        ])

    def test_flag_instructions(self):
        self.check([
            ((0x12 << 25) | 0x03FFFF,
             Op("FCAND vi01, 0x03ffff", vi_write=1, flag_read="clip")),
            ((0x10 << 25) | 0x000040,
             Op("FCEQ vi01, 0x000040", vi_write=1, flag_read="clip")),
            ((0x11 << 25), Op("FCSET 0x000000", clip_write=True)),
            (lower_op(0x1C, 0, 3), Op("FCGET vi03", vi_write=3,
                                      flag_read="clip")),
            (lower_op(0x16, 0, 1, 0, 0x080),
             Op("FSAND vi01, 0x080", vi_write=1, flag_read="status")),
            (lower_op(0x17, 1, 2, 0, 0x0C0),
             Op("FSOR vi02, 0x8c0", vi_write=2, flag_read="status")),
            (lower_op(0x15, 1, 0, 0, 0), Op("FSSET 0x800")),
            (lower_op(0x1A, 0, 2, 3),
             Op("FMAND vi02, vi03", vi_reads=(3,), vi_write=2,
                flag_read="mac")),
        ])

    def test_branches_resolve_their_targets(self):
        self.check([
            (branch(0x20, 0, 0, 0x100, 0x80),
             Op("B 0080", branch=True, target=0x80)),
            (branch(0x21, 15, 0, 0x100, 0x200),
             Op("BAL vi15, 0200", vi_write=15, branch=True, target=0x200)),
            (lower_op(0x24, 0, 0, 15), Op("JR vi15", vi_reads=(15,),
                                          branch=True)),
            (lower_op(0x25, 0, 14, 15),
             Op("JALR vi14, vi15", vi_reads=(15,), vi_write=14, branch=True)),
            (branch(0x29, 1, 0, 0x100, 0x120),
             Op("IBNE vi01, vi00, 0120", vi_reads=(0, 1), branch=True,
                target=0x120)),
            (branch(0x28, 2, 5, 0x100, 0x100),
             Op("IBEQ vi02, vi05, 0100", vi_reads=(5, 2), branch=True,
                target=0x100)),
            (branch(0x2C, 0, 3, 0x100, 0x108),
             Op("IBLTZ vi03, 0108", vi_reads=(3,), branch=True,
                target=0x108)),
        ], pc=0x100)

    def test_misc_and_unknown_codes(self):
        self.check([
            (lower_special(0x6BC, 0, 2), Op("XTOP vi02", vi_write=2)),
            (lower_special(0x6BD, 0, 2), Op("XITOP vi02", vi_write=2)),
            (lower_special(0x6FC, 0, 0, 3), Op("XGKICK vi03", vi_reads=(3,))),
            (lower_special(0x43C, XYZW, 4), Op("RNEXT.xyzw vf04, R",
                                               vf_write=(4, XYZW))),
            (lower_special(0x43D, X, 4), Op("RGET.x vf04, R",
                                            vf_write=(4, X))),
            (lower_field(0x43E, 5, 1), Op("RINIT R, vf05y",
                                          vf_reads=((5, Y),))),
            (lower_field(0x43F, 5, 3), Op("RXOR R, vf05w",
                                          vf_reads=((5, W),))),
            (lower_op(0x02), Op("?L02")),
            (lower_special(0x47C), Op("?LS47C")),
        ])


class PairTest(unittest.TestCase):
    def test_the_upper_flag_bits_are_named(self):
        pair = decode_pair(LOWER_NOP, UPPER_NOP | E_BIT, 0x2C48)

        self.assertEqual(pair.bits, "E")
        self.assertEqual(pair.text(),
                         "2C48 [1417] E  NOP" + " " * 38 + "| NOP")

    def test_an_i_bit_turns_the_lower_word_into_a_float_for_loi(self):
        pair = decode_pair(0x3FC00000, UPPER_NOP | I_BIT, 0x10)

        self.assertEqual(pair.bits, "I")
        self.assertEqual(pair.lower, Op("LOI 1.5 (0x3FC00000)"))

    def test_disasm_walks_the_pairs_from_the_base_address(self):
        code = pairs((lower_op(0x00, XYZW, 5, 0, 8), upper_s(0x18, XYZW, 5, 4)),
                     (LOWER_NOP, UPPER_NOP | E_BIT))

        listing = disasm(code, 0x150)

        self.assertEqual([(p.pc, p.upper.text, p.lower.text, p.bits)
                          for p in listing],
                         [(0x150, "MULAx.xyzw ACC, vf05, vf04x",
                           "LQ.xyzw vf05, 8(vi00)", ""),
                          (0x158, "NOP", "NOP", "E")])


if __name__ == "__main__":
    unittest.main()
