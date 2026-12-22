import argparse
import os
import sys

from ps2recomp.elf import ElfFile

from . import vif
from .decode import Pair, disasm
from .hazards import scan
from .recomp import default_entries, unit
from .selftest import include


def program(elf_path: str, at: int) -> list[vif.Mpg]:
    elf = ElfFile(elf_path)
    size = vif.packet_size(elf.read(at, 16))
    return vif.mpgs(vif.dma_packet(elf.read(at, size)))


def pair_line(pair: Pair) -> str:
    return f"   {pair.pc:04X}  {pair.upper.text:40} | {pair.lower.text}"


def dis(loads: list[vif.Mpg]) -> None:
    for m in loads:
        print(f"MPG 0x{m.addr:04X}: {len(m.code) // 8} pares")
    listing = disasm(vif.microcode(loads), 0)
    print(f"{len(loads)} MPG, {len(listing)} pares")
    for pair in listing:
        print(pair.text())


def hazards(loads: list[vif.Mpg]) -> None:
    report = scan(disasm(vif.microcode(loads), 0))
    print("A) lower escribe VF que el upper lee (mismo par): "
          f"{len(report.lower_feeds_upper)}")
    for pair in report.lower_feeds_upper:
        print(pair_line(pair))
    print("B) lower y upper escriben el mismo VF: "
          f"{len(report.both_write_vf)}")
    for pair in report.both_write_vf:
        print(pair_line(pair))
    print("C) salto que lee un VI escrito por el lower anterior: "
          f"{len(report.branch_reads_fresh_vi)}")
    for prev, pair in report.branch_reads_fresh_vi:
        print(f"   {pair.pc:04X}  prev: {prev.lower.text:36} | "
              f"{pair.lower.text}")
    print(f"D) lecturas de banderas: {len(report.flag_reads)}")
    for pair in report.flag_reads:
        print(f"   {pair.pc:04X}  {pair.lower.text}")
    print(f"E) upper con Q: {len(report.q_reads)}  MFP: {len(report.p_reads)}")


def recomp(loads: list[vif.Mpg], args: argparse.Namespace) -> None:
    image = vif.microcode(loads)
    source = f"{os.path.basename(args.elf)} {hex(args.at)}"
    entries = sorted(set(default_entries(image) + args.entry))
    with open(args.output, "w") as f:
        f.write(unit(args.name, image, source, entries))
    print(f"{args.name}: {len(image) // 8} pares, {len(loads)} MPG, "
          f"{len(entries)} entradas -> {args.output}")


def write_selftest(path: str) -> None:
    with open(path, "w") as f:
        f.write(include())


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(
        prog="vumicro",
        description="Microprogramas VU1 de un ELF de PS2: desensamblado, "
                    "riesgos de pares upper/lower y recompilación a C")
    sub = ap.add_subparsers(dest="command", required=True)
    for name, text in (("dis", "desensambla los MPG del paquete DMA"),
                       ("hazards", "pares con riesgos de orden o latencia"),
                       ("recomp", "recompila los MPG a una unidad C del "
                                  "runtime")):
        p = sub.add_parser(name, help=text)
        p.add_argument("elf")
        p.add_argument("--at", required=True, type=lambda s: int(s, 0),
                       help="dirección del paquete DMA ret/end con los MPG "
                            "(Siren: 0x226400)")
        if name == "recomp":
            p.add_argument("-o", "--output", required=True)
            p.add_argument("--name", default="vu1_prog")
            p.add_argument("--entry", action="append", default=[],
                           type=lambda v: int(v, 0),
                           help="dirección de arranque (MSCAL) además de la 0 "
                                "y de las que siguen a cada bit E; repetible "
                                "(el censo PS2_VU_CENSUS las lista)")
    p = sub.add_parser("selftest", help="escribe los programas de los "
                                        "contratos de --vu-test")
    p.add_argument("-o", "--output", required=True)
    args = ap.parse_args(argv)
    if args.command == "selftest":
        write_selftest(args.output)
        return 0
    loads = program(args.elf, args.at)
    if args.command == "dis":
        dis(loads)
        return 0
    if args.command == "recomp":
        recomp(loads, args)
        return 0
    hazards(loads)
    return 0


if __name__ == "__main__":
    sys.exit(main())
