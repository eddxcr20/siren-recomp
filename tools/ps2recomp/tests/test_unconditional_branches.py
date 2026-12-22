import contextlib
import glob
import io
import os
import tempfile
import unittest

from ps2recomp.__main__ import main
from ps2recomp.analysis import Program
from ps2recomp.elf import ElfFile
from ps2recomp.tests.support import (BASE, JR_RA, NOP, addiu_sp, beq, beql,
                                     bgez, blez, bne, jal, write_elf)

CALLER = [jal(BASE + 0x10), NOP, JR_RA, NOP]
LOOP = BASE + 0x10
BRANCH = BASE + 0x14
NEXT = BASE + 0x20
FRAME = [addiu_sp(-16), addiu_sp(16), JR_RA, NOP]


def quiet(*_args):
    return None


class UnconditionalBranchesTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.elf_path = os.path.join(self.tmp.name, "GAME.ELF")

    def tearDown(self):
        self.tmp.cleanup()

    def program(self, branch: int) -> Program:
        write_elf(self.elf_path, CALLER + [addiu_sp(-16), branch, NOP, NOP] + FRAME)
        prog = Program(ElfFile(self.elf_path), log=quiet)
        prog.seed()
        prog.partition()
        return prog

    def test_an_always_taken_branch_does_not_fall_through_into_the_next_function(self):
        always = {"beq zero, zero": beq(0, 0, BRANCH, LOOP),
                  "beq a0, a0": beq(4, 4, BRANCH, LOOP),
                  "beql a0, a0": beql(4, 4, BRANCH, LOOP),
                  "bgez zero": bgez(0, BRANCH, LOOP),
                  "blez zero": blez(0, BRANCH, LOOP)}
        for name, branch in always.items():
            with self.subTest(name):
                prog = self.program(branch)

                self.assertIsNone(prog.owner.get(NEXT))
                self.assertEqual(prog.functions[LOOP].addrs, [LOOP, BRANCH])
                self.assertEqual(prog.uncovered_ranges(), [(BASE + 0x1C, BASE + 0x30)])

    def test_the_prologue_after_an_always_taken_branch_becomes_its_own_function(self):
        prog = self.program(beq(0, 0, BRANCH, LOOP))

        prog.seed_prologues()

        self.assertIn(NEXT, prog.functions)
        self.assertEqual(prog.functions[LOOP].tail_calls, set())

    def test_a_conditional_branch_still_falls_through(self):
        conditional = {"beq a0, a1": beq(4, 5, BRANCH, LOOP),
                       "bne a0, a0": bne(4, 4, BRANCH, LOOP),
                       "bgez a0": bgez(4, BRANCH, LOOP),
                       "blez a0": blez(4, BRANCH, LOOP)}
        for name, branch in conditional.items():
            with self.subTest(name):
                prog = self.program(branch)

                self.assertEqual(prog.owner.get(NEXT), LOOP)

    def test_the_emitter_adds_no_fall_through_after_an_always_taken_branch(self):
        write_elf(self.elf_path, CALLER + [addiu_sp(-16), beq(4, 4, BRANCH, LOOP),
                                           NOP, NOP] + FRAME)
        outdir = os.path.join(self.tmp.name, "out")

        with contextlib.redirect_stdout(io.StringIO()):
            main([self.elf_path, "-o", outdir])

        code = ""
        for path in glob.glob(os.path.join(outdir, "ps2_code_*.c")):
            with open(path) as fp:
                code += fp.read()
        body = code.split("void func_%08X(" % LOOP)[1].split("\n}\n")[0]
        self.assertNotIn("%08X" % (BASE + 0x1C), body)
        self.assertIn("int _c = (1);", body)


if __name__ == "__main__":
    unittest.main()
