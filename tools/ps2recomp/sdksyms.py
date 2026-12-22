import argparse
import collections
import hashlib
import json
import re
import struct
import sys
from dataclasses import dataclass, field
from typing import Dict, List, Optional, Set, Tuple

from . import game
from .elf import ElfFile

MIN_STATIC_BITS = 256
FULL = 0xFFFFFFFF
RELOCATIONS = {
    "MIPS_26": (0xFC000000, 26), "MIPS26": (0xFC000000, 26),
    "MIPS_HI16": (0xFFFF0000, 16), "MIPSHI16": (0xFFFF0000, 16), "HI16": (0xFFFF0000, 16),
    "MIPS_LO16": (0xFFFF0000, 16), "MIPSLO16": (0xFFFF0000, 16), "LO16": (0xFFFF0000, 16),
    "MIPS_GPREL16": (0xFFFF0000, 16), "MIPSGPREL16": (0xFFFF0000, 16),
    "MIPS_LITERAL": (0xFFFF0000, 16), "MIPSLITERAL": (0xFFFF0000, 16),
    "MIPS_32": (0x00000000, 32), "MIPS32": (0x00000000, 32),
}
CHUNK = re.compile(r'R"PS2SDB\((.*?)\)PS2SDB"', re.S)

Key = Tuple[str, str, str, int]


@dataclass(frozen=True)
class Signature:
    library: str
    name: str
    digest: bytes
    size: int
    masks: Tuple[Tuple[int, int], ...]


@dataclass
class _Node:
    offset: int
    symbols: List[Key]
    edges: Dict[int, Dict[int, List["_Node"]]] = field(default_factory=dict)


def _relocation(kind) -> Tuple[int, int]:
    return RELOCATIONS.get(str(kind or "").upper(), (FULL, 0))


def _array(text: str, name: str):
    start = text.index(name)
    end = text.index("};", start)
    return json.loads("".join(CHUNK.findall(text[start:end])))


def read_header(path: str) -> Tuple[dict, dict]:
    with open(path, encoding="utf-8") as fp:
        text = fp.read()
    return _array(text, "kSymbolsJsonChunks"), _array(text, "kTreeJsonChunks")


def _signature(library: str, name: str, digest: str, raw: dict) -> Optional[Signature]:
    size = int(raw.get("size", 0))
    if str(raw.get("type", "")).upper() not in ("FUNCTION", "FUNC") or size < 8 or size & 3:
        return None
    masks: List[Tuple[int, int]] = []
    relocated = 0
    for offset, reloc in raw.get("relocations", {}).items():
        at = int(offset, 0)
        mask, bits = _relocation(reloc.get("type"))
        if at + 4 <= size:
            masks.append((at, mask))
            relocated += bits
    if size * 8 - relocated < MIN_STATIC_BITS:
        return None
    return Signature(library, name, bytes.fromhex(digest), size, tuple(sorted(masks)))


def signatures(db: dict) -> Dict[Key, Signature]:
    out: Dict[Key, Signature] = {}
    for library, names in db.items():
        for name, digests in names.items():
            for digest, variants in digests.items():
                for variant, raw in variants.items():
                    sig = _signature(library, name, digest, raw)
                    if sig is not None:
                        out[(library, name, digest, int(variant, 16))] = sig
    return out


def _compile(raw: dict) -> _Node:
    node = _Node(int(raw.get("offset", 0)),
                 [(s.get("library", ""), s.get("name", ""), s.get("hash", ""),
                   int(s.get("variant", 0))) for s in raw.get("symbols", ())])
    for edge in raw.get("next", ()):
        match = edge["match"]
        mask, _bits = _relocation((match.get("relocation") or {}).get("type"))
        table = node.edges.setdefault(mask, {})
        table.setdefault(int(match.get("value", 0)) & mask, []).append(_compile(edge["child"]))
    return node


def _candidates(root: _Node, words: Tuple[int, ...], index: int) -> Set[Key]:
    found: Set[Key] = set()
    stack = [root]
    while stack:
        node = stack.pop()
        at = index + node.offset // 4
        if at >= len(words):
            continue
        word = words[at]
        for mask, table in node.edges.items():
            for child in table.get(word & mask, ()):
                found.update(child.symbols)
                if child.edges:
                    stack.append(child)
    return found


def _matches(sig: Signature, words: Tuple[int, ...], index: int) -> bool:
    count = sig.size // 4
    if index + count > len(words):
        return False
    body = list(words[index:index + count])
    for at, mask in sig.masks:
        body[at // 4] &= mask
    return hashlib.sha1(struct.pack("<%dI" % count, *body)).digest() == sig.digest


def scan(blocks: List[Tuple[int, bytes]], tree: dict,
         sigs: Dict[Key, Signature]) -> Dict[int, Tuple[str, str]]:
    root = _compile(tree)
    out: Dict[int, Tuple[str, str]] = {}
    for base, data in blocks:
        count = len(data) // 4
        words = struct.unpack("<%dI" % count, data[:count * 4])
        for index in range(count):
            identities = {(sigs[key].library, sigs[key].name)
                          for key in _candidates(root, words, index)
                          if key in sigs and _matches(sigs[key], words, index)}
            if len(identities) == 1:
                out[base + 4 * index] = identities.pop()
    return out


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(prog="ps2recomp.sdksyms")
    ap.add_argument("elf", help="PS2 EE ELF executable")
    ap.add_argument("--db", required=True,
                    help="sce_symbol_database_data.h from PS2Recomp's ps2xAnalyzer")
    ap.add_argument("--game", help="JSON per-game settings; its text_ranges are scanned")
    ap.add_argument("-o", "--output", required=True,
                    help="JSON {addr: {name, lib}} for ps2recomp --symbols")
    args = ap.parse_args(argv)

    elf = ElfFile(args.elf)
    ranges = game.load(args.game).text_ranges if args.game else []
    blocks = [(lo, elf.read(lo, hi - lo)) for lo, hi in (ranges or elf.text_ranges())]
    db, tree = read_header(args.db)
    sigs = signatures(db)
    matches = scan(blocks, tree, sigs)
    with open(args.output, "w") as fp:
        json.dump({"0x%08X" % a: {"name": n, "lib": lib}
                   for a, (lib, n) in sorted(matches.items())}, fp, indent=1)
        fp.write("\n")
    per_lib = collections.Counter(lib for lib, _n in matches.values())
    print("sdksyms: %d signatures, %d functions named" % (len(sigs), len(matches)))
    for lib, count in sorted(per_lib.items()):
        print("   %-14s %d" % (lib, count))
    return 0


if __name__ == "__main__":
    sys.exit(main())
