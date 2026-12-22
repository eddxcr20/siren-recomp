import argparse
import sys

from . import gsmem, ramdiff, snapshots, trace, vu1


def main(argv=None):
    ap = argparse.ArgumentParser(
        prog="pcsx2ref",
        description="Traza de referencia en PCSX2 (PINE) para contrastar el port")
    sub = ap.add_subparsers(dest="command", required=True)
    t = sub.add_parser("trace", help="corre la ISO en PCSX2 y registra "
                                     "lecturas de CD y cambios de memoria")
    t.add_argument("iso")
    t.add_argument("-o", "--out", required=True)
    t.add_argument("--watch", action="append", default=[],
                   help="ADDR[:WIDTH] a vigilar; repetible")
    t.add_argument("--until", help="ADDR=VALUE que marca el punto de corte")
    t.add_argument("--snapshot", action="store_true",
                   help="al cumplirse --until guarda la RAM del EE en ram.bin "
                        "y el cuadro mostrado en screen.png")
    t.add_argument("--linger", type=float, default=5.0,
                   help="segundos que sigue registrando tras --until")
    t.add_argument("--timeout", type=float, default=120.0)
    t.add_argument("--workdir", default="../work/pcsx2ref")
    t.add_argument("--renderer", choices=("null", "sw"), default="null",
                   help="null traza más rápido; sw dibuja el cuadro que "
                        "guarda --snapshot")
    t.add_argument("--state", help="savestate .p2s desde el que arranca "
                                   "(los de play quedan en WORKDIR/states)")
    t.add_argument("--audio", help="graba la salida del SPU2 en este archivo "
                                   "(PCM s16 estéreo crudo) con el driver "
                                   "disk de SDL, sin abrir un dispositivo")
    p = sub.add_parser("play", help="abre PCSX2 visible con la config aislada "
                                    "para jugar a mano; al cerrarlo copia los "
                                    "savestates a WORKDIR/states")
    p.add_argument("iso")
    p.add_argument("--workdir", default="../work/pcsx2ref")
    p.add_argument("--workspace", help="solo con Hyprland: workspace donde "
                                       "abre (por omisión, el activo); sin "
                                       "Hyprland PCSX2 se abre directo")
    p.add_argument("--sink", help="sink de PipeWire/Pulse al que se mueve su "
                                  "sonido (por omisión, el que elija el "
                                  "servidor)")
    d = sub.add_parser("diff", help="rangos de RAM del EE que difieren entre "
                                    "PCSX2 (ram.bin) y el port (--dump-state)")
    d.add_argument("ref")
    d.add_argument("port")
    d.add_argument("--from", dest="start", type=lambda s: int(s, 0),
                   default=0x100000)
    d.add_argument("--to", dest="end", type=lambda s: int(s, 0),
                   default=0x2000000)
    d.add_argument("--gap", type=int, default=16)
    f = sub.add_parser("frame", help="un frame buffer PSMCT32 de la VRAM del GS "
                                     "(savestate .p2s o volcado del port) "
                                     "como PNG")
    f.add_argument("source")
    f.add_argument("-o", "--out", required=True)
    f.add_argument("--fbp", type=lambda s: int(s, 0), default=0x80)
    f.add_argument("--fbw", type=lambda s: int(s, 0), default=8)
    f.add_argument("--size", default="512x512", help="ANCHOxALTO")
    v = sub.add_parser("vu1", help="paquetes GIF PACKED con XYZF2 en la memoria "
                                   "del VU1 y resumen de sus vértices")
    v.add_argument("source")
    v.add_argument("--regs", action="store_true",
                   help="también VF y VI del VU1")
    args = ap.parse_args(argv)
    if args.command == "diff":
        return diff(args)
    if args.command == "frame":
        return frame(args)
    if args.command == "vu1":
        return vu1_batch(args)
    if args.command == "play":
        for path in trace.play(args.iso, args.workdir, args.workspace,
                               sink=args.sink):
            print(path)
        return 0
    result = trace.run(
        args.iso, args.out, [trace.parse_watch(w) for w in args.watch],
        trace.parse_until(args.until) if args.until else None,
        args.linger, args.timeout, args.snapshot, args.workdir,
        args.renderer, args.state, args.audio)
    for tr in result["transitions"]:
        print(f"{tr['t']:9.4f}  {tr['addr']} = {tr['value']}")
    print(f"{len(result['cd_reads'])} lecturas de CD; until_hit = "
          f"{result['until_hit']}; ram = {result['ram']}; "
          f"screen = {result['screen']}")
    return 0


def diff(args) -> int:
    with open(args.ref, "rb") as fp:
        ref = fp.read()
    port = ramdiff.port_ram(args.port)
    ranges = ramdiff.diff_ranges(ref, port, args.start, args.end, args.gap)
    total = 0
    for s, e in ranges:
        total += e - s
        n = min(e - s, 16)
        print(f"0x{s:07X}+{e - s:<5d} pcsx2={ref[s:s + n].hex()}  "
              f"port={port[s:s + n].hex()}")
    print(f"{len(ranges)} rangos, {total} bytes en "
          f"0x{args.start:X}-0x{args.end:X}")
    return 0


def vram(source: str) -> bytes:
    if snapshots.is_savestate(source):
        return gsmem.vram_from_gs_bin(snapshots.savestate_member(source, "GS.bin"))
    return snapshots.port_chunks(source)["gs_vram"]


def frame(args) -> int:
    width, height = (int(n) for n in args.size.lower().split("x"))
    rgb = gsmem.decode_psmct32(vram(args.source), args.fbp, args.fbw,
                               width, height)
    with open(args.out, "wb") as fp:
        fp.write(gsmem.png(rgb, width, height))
    print(f"{args.out}: FBP 0x{args.fbp:X} FBW {args.fbw} {width}x{height}, "
          f"máximo {max(rgb)}, media {sum(rgb) / len(rgb):.2f}")
    return 0


def vu1_sources(source: str) -> tuple[bytes, vu1.Registers | None]:
    if snapshots.is_savestate(source):
        mem = snapshots.savestate_member(source, "vu1Memory.bin")
        try:
            internal = snapshots.savestate_member(
                source, "PCSX2 Internal Structures.dat")
        except KeyError:
            return mem, None
        return mem, vu1.pcsx2_registers(internal)
    chunks = snapshots.port_chunks(source)
    regs = chunks.get("vu1_regs")
    return chunks["vu1_mem"], vu1.port_registers(regs) if regs else None


def vu1_batch(args) -> int:
    mem, regs = vu1_sources(args.source)
    tags = vu1.packed_xyzf2_tags(mem)
    verts = []
    for tag in tags:
        vs = vu1.vertices(mem, tag)
        verts += vs
        first = vs[0]
        print(f"qw {tag.qw:4d} nloop {tag.nloop:3d} prim {tag.prim:03X} "
              f"regs {''.join(f'{r:X}' for r in tag.regs)}  primero "
              f"({first.x:.1f}, {first.y:.1f}) Z {first.z:06X} ADC {first.adc}")
    if verts:
        s = vu1.summary(verts)
        print(f"{s.count} vértices  x {s.x[0]:.1f}..{s.x[2]:.1f} "
              f"(mediana {s.x[1]:.1f})  y {s.y[0]:.1f}..{s.y[2]:.1f}  "
              f"Z {s.z[0]:06X}/{s.z[1]:06X}/{s.z[2]:06X}  ADC {s.adc}")
    else:
        print("ningún paquete PACKED con XYZF2")
    if args.regs and regs:
        for i, vf in enumerate(regs.vf):
            print(f"VF{i:02d} " + " ".join(f"{c:.6g}" for c in vf))
        print("VI " + " ".join(f"{i}:{v}" for i, v in enumerate(regs.vi)))
        print("ACC " + " ".join(f"{c:.6g}" for c in regs.acc))
    return 0


if __name__ == "__main__":
    sys.exit(main())
