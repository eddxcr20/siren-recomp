import unittest

from ps2recomp.emit import Emitter
from ps2recomp.r5900 import decode

FMT_S = 0x10
FMT_W = 0x14
FD, FS, FT = 3, 1, 2


def cop1(fmt: int, funct: int) -> int:
    return (0x11 << 26) | (fmt << 21) | (FT << 16) | (FS << 11) | (FD << 6) | funct


class FpuOpsTest(unittest.TestCase):
    def emitted(self, word: int) -> str:
        out = []
        Emitter(None).emit_insn(decode(word, 0x00100000), out)
        return "\n".join(line.strip() for line in out)

    def test_add_and_sub_go_through_the_ee_adder_that_drops_the_guard_bits(self):
        self.assertEqual(self.emitted(cop1(FMT_S, 0x00)),
                         "ctx->f[3].f = ps2_fpu_add(ctx->f[1].f, ctx->f[2].f);")
        self.assertEqual(self.emitted(cop1(FMT_S, 0x01)),
                         "ctx->f[3].f = ps2_fpu_sub(ctx->f[1].f, ctx->f[2].f);")
        self.assertEqual(self.emitted(cop1(FMT_S, 0x18)),
                         "ctx->acc = ps2_fpu_add(ctx->f[1].f, ctx->f[2].f);")
        self.assertEqual(self.emitted(cop1(FMT_S, 0x19)),
                         "ctx->acc = ps2_fpu_sub(ctx->f[1].f, ctx->f[2].f);")

    def test_multiply_accumulate_adds_the_rounded_product_with_the_ee_adder(self):
        self.assertEqual(self.emitted(cop1(FMT_S, 0x1C)),
                         "ctx->f[3].f = ps2_fpu_add(ctx->acc, ps2_fmul(ctx->f[1].f, ctx->f[2].f));")
        self.assertEqual(self.emitted(cop1(FMT_S, 0x1D)),
                         "ctx->f[3].f = ps2_fpu_sub(ctx->acc, ps2_fmul(ctx->f[1].f, ctx->f[2].f));")
        self.assertEqual(self.emitted(cop1(FMT_S, 0x1E)),
                         "ctx->acc = ps2_fpu_add(ctx->acc, ps2_fmul(ctx->f[1].f, ctx->f[2].f));")
        self.assertEqual(self.emitted(cop1(FMT_S, 0x1F)),
                         "ctx->acc = ps2_fpu_sub(ctx->acc, ps2_fmul(ctx->f[1].f, ctx->f[2].f));")

    def test_division_and_roots_use_the_ee_fpu_primitives_not_the_vu_ones(self):
        self.assertEqual(self.emitted(cop1(FMT_S, 0x03)),
                         "ctx->f[3].f = ps2_fpu_div(ctx->f[1].f, ctx->f[2].f);")
        self.assertEqual(self.emitted(cop1(FMT_S, 0x04)),
                         "ctx->f[3].f = ps2_fpu_sqrt(ctx->f[2].f);")
        self.assertEqual(self.emitted(cop1(FMT_S, 0x16)),
                         "ctx->f[3].f = ps2_fpu_rsqrt(ctx->f[1].f, ctx->f[2].f);")

    def test_word_to_single_uses_the_runtime_conversion(self):
        self.assertEqual(self.emitted(cop1(FMT_W, 0x20)),
                         "ctx->f[3].f = ps2_cvt_s_w(ctx->f[1].u);")


if __name__ == "__main__":
    unittest.main()
