import contextlib
import io
import json
import os
import tempfile
import unittest

from ps2recomp.__main__ import main
from ps2recomp.analysis import Program
from ps2recomp.elf import ElfFile
from ps2recomp.tests.support import (BASE, JR_RA, NOP, addiu, addu, beq, jal, jr,
                                     lui, lw, sll, sltiu, sw, write_elf)

AT, V0, V1, A0, T9, SP = 1, 2, 3, 4, 25, 29
CALLER = [jal(BASE + 0x10), NOP, JR_RA, NOP]
FUNC = BASE + 0x10
CASES = 3


class Layout:
    def __init__(self, body):
        size = len(body(BASE, BASE, BASE, 0))
        self.jr = FUNC + 4 * (size - 2)
        self.cases = [FUNC + 4 * size + 8 * i for i in range(CASES)]
        self.default = FUNC + 4 * size + 8 * CASES
        self.code_end = self.default + 8
        self.table = self.code_end
        self.words = CALLER + body(FUNC, self.default, self.table, size)
        for i in range(CASES):
            self.words += [JR_RA, addiu(V0, 0, 10 + i)]
        self.words += [JR_RA, addiu(V0, 0, -1)]

    def with_table(self, entries=None):
        return self.words + (entries if entries is not None else self.cases)


def lui_addiu_body(here, default, table, _size):
    return [sltiu(AT, A0, CASES),
            beq(AT, 0, here + 4, default),
            lui(V1, table >> 16),
            sll(V0, A0, 2),
            addiu(V1, V1, table & 0xFFFF),
            addu(V0, V0, V1),
            lw(V0, 0, V0),
            jr(V0),
            NOP]


def load_offset_body(here, default, table, _size):
    return [sltiu(AT, A0, CASES),
            beq(AT, 0, here + 4, default),
            sll(V0, A0, 2),
            lui(V1, table >> 16),
            addu(V1, V1, V0),
            lw(V1, table & 0xFFFF, V1),
            jr(V1),
            NOP]


def stack_slot_body(here, default, table, _size):
    return [sw(A0, 8, SP),
            lw(V1, 8, SP),
            sltiu(V0, V1, CASES),
            beq(V0, 0, here + 12, default),
            NOP,
            lw(A0, 8, SP),
            sll(V0, A0, 2),
            lui(V1, table >> 16),
            addu(V1, V1, V0),
            lw(V1, table & 0xFFFF, V1),
            jr(V1),
            NOP]


def overwritten_index_body(here, default, table, _size):
    return [sltiu(AT, A0, CASES),
            beq(AT, 0, here + 4, default),
            lw(A0, 0, A0),
            sll(V0, A0, 2),
            lui(V1, table >> 16),
            addu(V1, V1, V0),
            lw(V1, table & 0xFFFF, V1),
            jr(V1),
            NOP]


def pointer_call_body(_here, _default, _table, _size):
    return [lw(T9, 0, A0),
            lw(T9, 24, T9),
            jr(T9),
            NOP]


def quiet(*_args):
    return None


class SwitchesTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.elf_path = os.path.join(self.tmp.name, "GAME.ELF")

    def tearDown(self):
        self.tmp.cleanup()

    def program(self, layout: Layout, entries=None) -> Program:
        write_elf(self.elf_path, layout.with_table(entries))
        prog = Program(ElfFile(self.elf_path), log=quiet,
                       text_ranges=[(BASE, layout.code_end)])
        prog.seed()
        prog.find_switches()
        prog.partition()
        return prog

    def assert_resolved(self, layout: Layout, prog: Program):
        func = prog.functions[FUNC]
        self.assertEqual(prog.switches[layout.jr], layout.cases)
        self.assertEqual(func.indirect_jumps, [])
        self.assertTrue(set(layout.cases) <= func.labels)
        self.assertEqual(sorted(prog.functions), [BASE, FUNC])

    def test_resolves_a_bounded_table_addressed_with_lui_and_addiu(self):
        layout = Layout(lui_addiu_body)

        prog = self.program(layout)

        self.assert_resolved(layout, prog)
        self.assertEqual(prog.stats["switches_found"], 1)

    def test_resolves_a_table_addressed_through_the_load_offset(self):
        layout = Layout(load_offset_body)

        self.assert_resolved(layout, self.program(layout))

    def test_resolves_an_index_reloaded_from_the_bounded_stack_slot(self):
        layout = Layout(stack_slot_body)

        self.assert_resolved(layout, self.program(layout))

    def test_ignores_a_bound_on_an_index_overwritten_before_the_shift(self):
        layout = Layout(overwritten_index_body)

        prog = self.program(layout)

        self.assertNotIn(layout.jr, prog.switches)
        self.assertEqual(prog.functions[FUNC].indirect_jumps, [layout.jr])

    def test_rejects_a_table_with_an_entry_outside_the_text(self):
        layout = Layout(lui_addiu_body)

        prog = self.program(layout, entries=layout.cases[:2] + [layout.table])

        self.assertNotIn(layout.jr, prog.switches)

    def test_leaves_a_jump_through_a_function_pointer_unresolved(self):
        layout = Layout(pointer_call_body)

        prog = self.program(layout, entries=[])

        self.assertEqual(prog.switches, {})
        self.assertEqual(prog.stats["switches_found"], 0)
        self.assertEqual(prog.functions[FUNC].indirect_jumps, [layout.jr])

    def test_cli_resolves_switches_when_the_game_config_asks_for_it(self):
        layout = Layout(lui_addiu_body)
        write_elf(self.elf_path, layout.with_table())
        config = os.path.join(self.tmp.name, "game.json")
        with open(config, "w") as fp:
            json.dump({"text_ranges": [[hex(BASE), hex(layout.code_end)]],
                       "find_switches": True}, fp)
        report_path = os.path.join(self.tmp.name, "report.json")

        with contextlib.redirect_stdout(io.StringIO()):
            main([self.elf_path, "-o", os.path.join(self.tmp.name, "out"),
                  "--game", config, "--report", report_path])

        with open(report_path) as fp:
            report = json.load(fp)
        self.assertEqual(report["switches_found"], 1)
        self.assertEqual(report["unresolved_indirect"], [])


if __name__ == "__main__":
    unittest.main()
