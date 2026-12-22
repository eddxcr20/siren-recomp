import contextlib
import hashlib
import io
import json
import os
import struct
import tempfile
import unittest

from ps2recomp import sdksyms
from ps2recomp.__main__ import main as recompile
from ps2recomp.tests.support import (BASE, JR_RA, NOP, addiu, jal, lui, lw,
                                     write_elf)

CALLER = [jal(BASE + 0x10), NOP, JR_RA, NOP]
SCE_FOO = [lui(2, 0x0023), addiu(2, 2, 0x1234), jal(BASE), NOP,
           lw(3, 0, 2), lw(4, 4, 2), lw(5, 8, 2), lw(6, 12, 2),
           lw(7, 16, 2), lw(8, 20, 2), lw(9, 24, 2), JR_RA, NOP]
SCE_FOO_MASKED = [0x3C020000, 0x24420000, 0x0C000000, NOP] + SCE_FOO[4:]
SCE_FOO_RELOCATIONS = {"0": {"type": "MIPS_HI16"}, "4": {"type": "MIPS_LO16"},
                       "8": {"type": "MIPS_26", "symbol": "FlushCache"}}
FOO_AT = BASE + 0x10
VARIANT = 0x0BADF00D


def digest(words: list) -> str:
    return hashlib.sha1(b"".join(struct.pack("<I", w) for w in words)).hexdigest()


def database(entries: list) -> tuple:
    symbols: dict = {}
    edges = []
    for library, name, masked, relocations in entries:
        symbols.setdefault(library, {})[name] = {digest(masked): {"%08x" % VARIANT: {
            "type": "FUNCTION", "size": 4 * len(masked), "library": library,
            "relocations": relocations}}}
        match = {"value": masked[0]}
        if "0" in relocations:
            match["relocation"] = relocations["0"]
        edges.append({"match": match, "child": {"offset": 4, "symbols": [
            {"library": library, "name": name, "hash": digest(masked),
             "variant": VARIANT}]}})
    return symbols, {"skip": 0, "offset": 0, "next": edges, "symbols": []}


FOO = ("libfoo", "sceFoo", SCE_FOO_MASKED, SCE_FOO_RELOCATIONS)


def blocks(words: list) -> list:
    return [(BASE, b"".join(struct.pack("<I", w) for w in words))]


def scan(words: list, entries: list) -> dict:
    symbols, tree = database(entries)
    return sdksyms.scan(blocks(words), tree, sdksyms.signatures(symbols))


def header(symbols: dict, tree: dict) -> str:
    text = json.dumps(symbols)
    return ('inline constexpr std::string_view kSymbolsJsonChunks[] = {\n'
            '    std::string_view{R"PS2SDB(%s)PS2SDB", 1},\n'
            '    std::string_view{R"PS2SDB(%s)PS2SDB", 2},\n};\n'
            'inline constexpr std::string_view kTreeJsonChunks[] = {\n'
            '    std::string_view{R"PS2SDB(%s)PS2SDB", 3},\n};\n'
            % (text[:40], text[40:], json.dumps(tree)))


class SdkSymbolsTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()

    def tearDown(self):
        self.tmp.cleanup()

    def test_names_a_function_whose_masked_body_matches_the_digest(self):
        self.assertEqual(scan(CALLER + SCE_FOO, [FOO]), {FOO_AT: ("libfoo", "sceFoo")})

    def test_relocated_fields_do_not_take_part_in_the_match(self):
        relinked = [lui(2, 0x0031), addiu(2, 2, -0x40), jal(BASE + 0x400)] + SCE_FOO[3:]

        self.assertEqual(scan(CALLER + relinked, [FOO]), {FOO_AT: ("libfoo", "sceFoo")})

    def test_ignores_a_body_that_differs_outside_its_relocations(self):
        patched = SCE_FOO[:5] + [lw(4, 0x44, 2)] + SCE_FOO[6:]

        self.assertEqual(scan(CALLER + patched, [FOO]), {})

    def test_ignores_a_body_that_runs_past_the_end_of_the_text(self):
        self.assertEqual(scan(CALLER + SCE_FOO[:-1], [FOO]), {})

    def test_drops_signatures_with_fewer_than_256_static_bits(self):
        masked = [lw(2, 0, 4), NOP, NOP, NOP, NOP, 0x0C000000, NOP, 0x0C000000, JR_RA]
        symbols, _tree = database([("libfoo", "sceShort", masked,
                                    {"20": {"type": "MIPS_26"}, "28": {"type": "MIPS_26"}})])

        self.assertEqual(sdksyms.signatures(symbols), {})

    def test_leaves_unnamed_an_address_that_two_identities_claim(self):
        bar = ("libbar", "sceBar", SCE_FOO_MASKED, SCE_FOO_RELOCATIONS)

        self.assertEqual(scan(CALLER + SCE_FOO, [FOO, bar]), {})

    def test_reads_the_symbols_and_the_tree_embedded_in_the_header(self):
        symbols, tree = database([FOO])
        path = os.path.join(self.tmp.name, "db.h")
        with open(path, "w") as fp:
            fp.write(header(symbols, tree))

        self.assertEqual(sdksyms.read_header(path), (symbols, tree))

    def test_cli_writes_names_that_the_recompiler_loads(self):
        elf_path = os.path.join(self.tmp.name, "GAME.ELF")
        write_elf(elf_path, CALLER + SCE_FOO)
        db_path = os.path.join(self.tmp.name, "db.h")
        with open(db_path, "w") as fp:
            fp.write(header(*database([FOO])))
        symbols_path = os.path.join(self.tmp.name, "symbols.json")
        report_path = os.path.join(self.tmp.name, "report.json")

        with contextlib.redirect_stdout(io.StringIO()):
            status = sdksyms.main([elf_path, "--db", db_path, "-o", symbols_path])
            recompile([elf_path, "-o", os.path.join(self.tmp.name, "out"),
                       "--symbols", symbols_path, "--report", report_path])

        with open(symbols_path) as fp:
            symbols = json.load(fp)
        with open(report_path) as fp:
            report = json.load(fp)
        expected = {"0x%08X" % FOO_AT: {"name": "sceFoo", "lib": "libfoo"}}
        self.assertEqual(status, 0)
        self.assertEqual(symbols, expected)
        self.assertEqual(report["symbol_provenance"], expected)


if __name__ == "__main__":
    unittest.main()
