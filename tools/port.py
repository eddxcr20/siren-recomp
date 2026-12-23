import argparse
import hashlib
import os
import re
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import threading
import time
from concurrent.futures import ThreadPoolExecutor, as_completed
from dataclasses import dataclass
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from siren import SECTOR, list_iso

ROOT = Path(__file__).resolve().parent.parent
TOOLS = ROOT / "tools"
CONFIG = ROOT / "config"
WORK = ROOT / "work"
VU1_FILE = "ps2_vu1_siren_a.c"
VU1_ENTRIES = ("0x10", "0x30", "0x548", "0x5C8")
MUSTTAIL = """#ifdef __clang__
#define TAIL __attribute__((musttail))
#else
#define TAIL [[gnu::musttail]]
#endif
void g(void){}
void f(void){ TAIL return g(); }
int main(void){ f(); return 0; }
"""
JOB_KB = 1 << 20
INCLUDE = ROOT / "runtime" / "include"
MODULE = ROOT / "runtime" / "game" / "ps2_game_module.c"
GAME_LIB = "libsiren_juego.so"
GAME_IMAGE = "ps2_image.bin"
GAME_HEADERS = ("ps2_runtime.h", "ps2_mmi.h", "ps2_vu0.h", "ps2_vu_exec.h", "ps2_vu_recomp.h", "ps2_game.h")
GAME_FLAGS = ("-std=gnu23", "-fPIC", "-fvisibility=hidden", "-fno-strict-aliasing", "-fwrapv", "-frounding-math", "-w")
CODE_FLAGS = ("-O1", "-DPS2_GENERATED_CODE=1")
LINK_FLAGS = ("-shared", "-nostdlib", "-Wl,-Bsymbolic", "-s")
OVERLAY_STAGES = 32
VU1_COST = 1
PER_FILE = 50
RECOMPILE_SHARE = 0.15
PACKAGES = {
    "pacman": "sudo pacman -Syu --needed base-devel cmake ninja pkgconf shaderc sdl3 vulkan-headers vulkan-icd-loader",
    "apt-get": "sudo apt install build-essential clang cmake ninja-build pkg-config glslc libsdl3-dev libvulkan-dev",
    "dnf": "sudo dnf install gcc gcc-c++ cmake ninja-build pkgconf glslc SDL3-devel vulkan-headers vulkan-loader-devel",
}


class PortError(Exception):
    pass


@dataclass(frozen=True)
class Disc:
    title: str
    elf: str
    elf_sha256: str
    image_sha1: str


SPAIN = Disc("Forbidden Siren, PAL España (SCES-52330)", "SCES_523.30",
             "f1a9090d9a3bea40e9b95db9456ff19682b55905640736008d492033b8ac8216",
             "afe95a993fcc066164f9e9f3d08df57d59ffd997")
JAPAN = Disc("SIREN, Japón (SCPS-15053)", "SCPS_150.53",
             "48047fc17b6f9f52ea2b9011ad98a2825f42ff43f2aed53737799db384968460",
             "5f7fef143aa76ffb0902c4ad8587e7fc517b98e7")


def say(text: str) -> None:
    print(text, flush=True)


def read_elf(iso: Path, disc: Disc) -> bytes:
    if not iso.is_file():
        raise PortError(f"{iso}: no existe o no es un archivo")
    try:
        files, _ = list_iso(iso)
    except (SystemExit, OSError, IndexError, ValueError) as e:
        raise PortError(f"{iso}: no se puede leer como imagen ISO de PS2") from e
    entry = next((f for f in files if f.path.upper() == "/" + disc.elf), None)
    if entry is None:
        raise PortError(f"{iso}: no es {disc.title}; le falta {disc.elf}")
    with iso.open("rb") as f:
        f.seek(entry.lba * SECTOR)
        data = f.read(entry.size)
    if hashlib.sha256(data).hexdigest() != disc.elf_sha256:
        raise PortError(f"{iso}: su {disc.elf} no es el original (imagen dañada o parcheada)")
    return data


def image_matches(iso: Path, disc: Disc) -> bool:
    with iso.open("rb") as f:
        return hashlib.file_digest(f, "sha1").hexdigest() == disc.image_sha1


def check_images(discs: list[tuple[Path, Disc]]) -> None:
    with ThreadPoolExecutor() as pool:
        results = list(pool.map(lambda d: image_matches(*d), discs))
    for (iso, disc), same in zip(discs, results):
        if same:
            say(f"  {disc.title}: correcta")
            continue
        say(f"  AVISO: {iso.name} trae el ejecutable correcto, pero la imagen completa no coincide\n"
            f"  con la que se usó para hacer el port. Si el juego falla, vuelve a sacarla de tu disco.")


def has_musttail(cc: str) -> bool:
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / "probe.c"
        source.write_text(MUSTTAIL)
        run = subprocess.run([cc, "-std=c23", "-Werror", "-c", str(source), "-o", str(source.with_suffix(".o"))],
                             capture_output=True)
        return run.returncode == 0


def compiler_pairs() -> list[tuple[str, str]]:
    pairs = [("cc", "c++"), ("gcc", "g++"), ("clang", "clang++")]
    pairs += [(f"gcc-{v}", f"g++-{v}") for v in range(20, 14, -1)]
    pairs += [(f"clang-{v}", f"clang++-{v}") for v in range(25, 18, -1)]
    if os.environ.get("CC"):
        pairs = [(os.environ["CC"], os.environ.get("CXX", "c++"))]
    return pairs


def find_c_compiler() -> str:
    bundled = os.environ.get("PS2_CC")
    if bundled:
        return bundled
    pairs = compiler_pairs()
    if not os.environ.get("CC"):
        pairs.sort(key=lambda pair: not pair[0].startswith("clang"))
    for cc, _ in pairs:
        if shutil.which(cc) and has_musttail(cc):
            return cc
    raise PortError("Falta un compilador de C con musttail (GCC 15+ o Clang 19+)")


def find_compilers() -> tuple[str, str] | None:
    for cc, cxx in compiler_pairs():
        if shutil.which(cc) and shutil.which(cxx) and has_musttail(cc):
            return cc, cxx
    return None


def has_library(name: str) -> bool:
    return subprocess.run(["pkg-config", "--exists", name], capture_output=True).returncode == 0


def check_requirements() -> tuple[str, str]:
    missing = [name for name in ("cmake", "glslc", "pkg-config") if not shutil.which(name)]
    if sys.version_info < (3, 11):
        missing.append("Python 3.11 o más nuevo")
    if not shutil.which("ninja") and not shutil.which("make"):
        missing.append("ninja")
    if "pkg-config" not in missing:
        missing += [label for name, label in (("sdl3", "SDL3"), ("vulkan", "Vulkan (cabeceras y cargador)"))
                    if not has_library(name)]
    compilers = find_compilers()
    if compilers is None:
        missing.append("un compilador de C y C++ con musttail (GCC 15+ o Clang 19+)")
    if missing:
        hint = next((cmd for tool, cmd in PACKAGES.items() if shutil.which(tool)), None)
        raise PortError("Falta instalar: " + ", ".join(missing) + (f"\n\n  {hint}" if hint else ""))
    return compilers


def run_logged(cmd: list[str], log: Path, cwd: Path, progress: bool = False, on_line=None) -> None:
    show = progress and sys.stdout.isatty()
    with log.open("a", encoding="utf-8") as out:
        out.write("$ " + " ".join(cmd) + "\n")
        out.flush()
        proc = subprocess.Popen(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                                errors="replace")
        with proc:
            try:
                for line in proc.stdout:
                    out.write(line)
                    if on_line:
                        on_line(line)
                    step = re.match(r"\[\s*\d+(?:/\d+|%)\]", line)
                    if show and step:
                        print(f"\r  {step.group()} ", end="", flush=True)
            except BaseException:
                proc.terminate()
                raise
    if show:
        print("\r" + " " * 20 + "\r", end="", flush=True)
    if proc.returncode:
        tail = "\n".join(log.read_text(encoding="utf-8").splitlines()[-25:])
        raise PortError(f"{tail}\n\nFalló: {' '.join(cmd[:4])} …\nRegistro completo: {log}")


def diag() -> bool:
    return os.environ.get("PS2_DIAG", "0") not in ("", "0")


def game_id() -> str:
    """What the game library depends on besides the disc. The launcher is built with the same id."""
    h = hashlib.sha256(repr((GAME_FLAGS, CODE_FLAGS, LINK_FLAGS, VU1_ENTRIES, PER_FILE, diag())).encode())
    sources = sorted(CONFIG.glob("SCES_523.30*.json"))
    sources += sorted((TOOLS / "ps2recomp").glob("*.py")) + sorted((TOOLS / "vumicro").glob("*.py"))
    sources += [INCLUDE / name for name in GAME_HEADERS] + [MODULE]
    for path in sources:
        h.update(path.name.encode() + b"\0" + path.read_bytes())
    return h.hexdigest()[:32]


def sync_generated(fresh: Path, dest: Path) -> int:
    dest.mkdir(parents=True, exist_ok=True)
    names = {p.name for p in fresh.iterdir()}
    changed = 0
    for old in dest.glob("ps2_*"):
        if old.name not in names:
            old.unlink()
            changed += 1
    for path in sorted(fresh.iterdir()):
        target = dest / path.name
        if target.exists() and target.read_bytes() == path.read_bytes():
            continue
        os.replace(path, target)
        changed += 1
    return changed


def recompile(elf: bytes, dest: Path, log: Path) -> None:
    dest.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=dest, prefix="tmp-") as tmp:
        ee, vu, elf_path = Path(tmp) / "ee", Path(tmp) / "vu", Path(tmp) / SPAIN.elf
        ee.mkdir()
        vu.mkdir()
        elf_path.write_bytes(elf)
        name = str(CONFIG / SPAIN.elf)
        ee_cmd = [sys.executable, "-m", "ps2recomp", str(elf_path), "-o", str(ee), "--per-file", str(PER_FILE),
                  "--game", name + ".json",
                  "--symbols", name + ".sdk_symbols.json", "--symbols", name + ".manual_symbols.json",
                  "--overrides", name + ".overrides.json"]
        vu_cmd = [sys.executable, "-m", "vumicro", "recomp", str(elf_path), "--at", "0x226400",
                  "-o", str(vu / VU1_FILE), "--name", "siren_vu1_a"]
        for entry in VU1_ENTRIES:
            vu_cmd += ["--entry", entry]
        with ThreadPoolExecutor() as pool:
            jobs = [pool.submit(run_logged, ee_cmd, log.with_name("recompilar-ee.log"), TOOLS),
                    pool.submit(run_logged, vu_cmd, log.with_name("recompilar-vu1.log"), TOOLS)]
            for job in jobs:
                job.result()
        os.replace(vu / VU1_FILE, ee / VU1_FILE)
        sync_generated(ee, dest)


def game_ready(dest: Path) -> bool:
    ident = dest / (GAME_LIB + ".id")
    return (ident.is_file() and ident.read_text() == game_id()
            and (dest / GAME_LIB).is_file() and (dest / GAME_IMAGE).is_file())


def compile_unit(cc: str, source: Path, obj: Path, flags: list[str]) -> None:
    fresh = obj.with_suffix(".part")
    run = subprocess.run([cc, *flags, "-c", str(source), "-o", str(fresh)], capture_output=True, text=True,
                         errors="replace")
    if run.returncode:
        raise PortError(f"{run.stderr[-3000:]}\n\nFalló la compilación de {source.name}")
    os.replace(fresh, obj)


def compile_game(dest: Path, report) -> None:
    cc = find_c_compiler()
    ident = game_id()
    version = subprocess.run([cc, "--version"], capture_output=True, text=True).stdout
    common = [*GAME_FLAGS, *os.environ.get("PS2_CC_FLAGS", "").split(), f"-I{INCLUDE}", f"-I{dest}",
              f'-DPS2_GAME_ID="{ident}"', f"-DPS2_DIAG={int(diag())}"]
    headers = b"".join((INCLUDE / name).read_bytes() for name in GAME_HEADERS) + (dest / "ps2_funcs.h").read_bytes()
    objects = dest / "obj"
    objects.mkdir(exist_ok=True)
    units = []
    for source in [*sorted(dest.glob("ps2_*.c")), MODULE]:
        flags = common + (["-O2"] if source.name == VU1_FILE or source == MODULE else [*CODE_FLAGS])
        key = hashlib.sha256(repr((version, flags)).encode() + headers + source.read_bytes()).hexdigest()[:16]
        units.append((source, objects / f"{source.stem}-{key}.o", flags))
    keep = {obj.name for _, obj, _ in units}
    for old in objects.iterdir():
        if old.name not in keep:
            old.unlink()
    pending = sorted((u for u in units if not u[1].exists()), key=lambda u: unit_cost(u[0]), reverse=True)
    total = sum(unit_cost(source) for source, _, _ in units)
    done = total - sum(unit_cost(source) for source, _, _ in pending)
    pool = ThreadPoolExecutor(job_count())
    try:
        jobs = {pool.submit(compile_unit, cc, *unit): unit[0] for unit in pending}
        for job in as_completed(jobs):
            job.result()
            done += unit_cost(jobs[job])
            report(done / total)
    finally:
        pool.shutdown(cancel_futures=True)
    fresh = dest / (GAME_LIB + ".part")
    run = subprocess.run([cc, *os.environ.get("PS2_CC_FLAGS", "").split(), *LINK_FLAGS, "-o", str(fresh),
                          *(str(obj) for _, obj, _ in units)], capture_output=True, text=True, errors="replace")
    if run.returncode:
        raise PortError(f"{run.stderr[-3000:]}\n\nFalló el enlace del juego")
    os.replace(fresh, dest / GAME_LIB)
    (dest / (GAME_LIB + ".id")).write_text(ident)


def unit_cost(source: Path) -> int:
    return source.stat().st_size * (VU1_COST if source.name == VU1_FILE else 1)


def prepare_game(elf: bytes, dest: Path, log: Path, report) -> bool:
    if game_ready(dest):
        report(1.0, "El juego ya está preparado")
        return False
    (dest / (GAME_LIB + ".id")).unlink(missing_ok=True)
    finished = threading.Event()
    start = time.monotonic()

    def tick() -> None:
        while not finished.is_set():
            report(0.0, f"Traduciendo el código del juego ({time.monotonic() - start:.0f} s)")
            finished.wait(1.0)
    ticker = threading.Thread(target=tick, daemon=True)
    ticker.start()
    try:
        recompile(elf, dest, log)
    finally:
        finished.set()
        ticker.join()
    report(RECOMPILE_SHARE, "Compilando el juego")
    compile_game(dest, lambda f: report(RECOMPILE_SHARE + (1 - RECOMPILE_SHARE) * f, "Compilando el juego"))
    return True


def job_count() -> int:
    cpus = len(os.sched_getaffinity(0))
    for line in Path("/proc/meminfo").read_text().splitlines():
        if line.startswith("MemAvailable:"):
            return max(1, min(cpus, int(line.split()[1]) // JOB_KB))
    return cpus


def compile_port(build: Path, compilers: tuple[str, str], log: Path) -> None:
    configure = ["cmake", "-S", str(ROOT / "runtime"), "-B", str(build)]
    if not (build / "CMakeCache.txt").exists():
        configure += [f"-DCMAKE_C_COMPILER={compilers[0]}", f"-DCMAKE_CXX_COMPILER={compilers[1]}"]
        if shutil.which("ninja"):
            configure += ["-G", "Ninja"]
    run_logged(configure, log, ROOT)
    run_logged(["cmake", "--build", str(build), "-j", str(job_count())], log, ROOT, progress=True)


def overlay_ready(path: Path, es: Path, jp: Path) -> bool:
    from overlay import VirtualDisc, read_overlay
    if not path.is_file():
        return False
    try:
        with VirtualDisc(read_overlay(path), es, jp):
            return True
    except (SystemExit, OSError, struct.error):
        return False


def build_overlay(path: Path, es: Path, jp: Path, log: Path, report=None) -> bool:
    if overlay_ready(path, es, jp):
        return False
    path.parent.mkdir(parents=True, exist_ok=True)
    fresh = path.with_name(path.name + ".tmp")

    def on_line(line: str) -> None:
        stage = re.search(r"stage (\d+)", line)
        if stage and report:
            report(min(1.0, int(stage.group(1)) / OVERLAY_STAGES))
    run_logged([sys.executable, "-u", str(TOOLS / "overlay.py"), "build", "--es-iso", str(es), "--jp-iso", str(jp),
                "-o", str(fresh)], log, TOOLS, on_line=on_line)
    os.replace(fresh, path)
    return True


def fill_settings(text: str, values: dict[str, str]) -> str:
    """Set the [game] keys that are missing or empty; what the player already chose stays."""
    lines = text.splitlines()
    start = next((i for i, line in enumerate(lines) if line.strip() == "[game]"), None)
    if start is None:
        lines = ["[game]"] + lines
        start = 0
    end = next((i for i in range(start + 1, len(lines)) if lines[i].lstrip().startswith("[")), len(lines))
    for key, value in values.items():
        at = next((i for i in range(start + 1, end) if lines[i].split("=")[0].strip() == key), None)
        if at is None:
            lines.insert(start + 1, f"{key} = {value}")
            end += 1
        elif not lines[at].partition("=")[2].strip():
            lines[at] = f"{lines[at].partition('=')[0]}= {value}"
    return "\n".join(lines) + "\n"


def setting(text: str, key: str) -> str:
    match = re.search(rf"^\s*{key}\s*=[ \t]*(.*?)\s*$", text, re.M)
    return match.group(1) if match else ""


def save_discs(ini: Path, es: Path, jp: Path | None) -> None:
    old = ini.read_text(encoding="utf-8") if ini.exists() else ""
    values = {"spanish_disc": str(es)}
    if jp:
        values["japanese_disc"] = str(jp)
    new = fill_settings(old, values)
    if jp and not setting(old, "japanese_disc"):
        new = re.sub(r"^\s*voices\s*=.*\n", "", new, flags=re.M)
        new = fill_settings(new, {"voices": "1"})
    if new != old:
        ini.write_text(new, encoding="utf-8")


class Stage:
    def __init__(self, title: str) -> None:
        say(title)
        self.start = time.monotonic()

    def done(self, text: str) -> None:
        say(f"  {text} ({time.monotonic() - self.start:.0f} s)")


def run(es: Path, jp: Path | None) -> None:
    logs = WORK / "compilar"
    logs.mkdir(parents=True, exist_ok=True)
    for old in logs.glob("*.log"):
        old.unlink()
    build = WORK / "runtime-build"
    ini = build / "siren_settings.ini"

    say("Requisitos")
    compilers = check_requirements()
    say(f"  completos (compilador: {compilers[0]})")

    stage = Stage("Discos")
    elf = read_elf(es, SPAIN)
    discs = [(es, SPAIN)]
    if jp:
        read_elf(jp, JAPAN)
        discs.append((jp, JAPAN))
    check_images(discs)
    stage.done("revisados")

    overlay_error: list[BaseException] = []
    overlay_built: list[bool] = []
    worker = None
    overlay_start = time.monotonic()
    if jp:
        saved = setting(ini.read_text(encoding="utf-8"), "undub_overlay") if ini.exists() else ""
        overlay = Path(saved) if saved else build / "undub.ovl"

        def prepare() -> None:
            try:
                overlay_built.append(build_overlay(overlay, es, jp, logs / "voces.log"))
            except BaseException as e:
                overlay_error.append(e)
        worker = threading.Thread(target=prepare, daemon=True)
        worker.start()

    stage = Stage("Compilar el lanzador")
    compile_port(build, compilers, logs / "compilar.log")
    stage.done("listo")

    stage = Stage("Traducir y compilar el juego")
    show = sys.stdout.isatty()

    def report(fraction: float, text: str) -> None:
        if show:
            print(f"\r  {fraction * 100:3.0f} % ", end="", flush=True)
    changed = prepare_game(elf, WORK / "generated", logs / "recompilar.log", report)
    if show:
        print("\r", end="")
    stage.done("listo" if changed else "sin cambios")

    if worker:
        say("Voces japonesas (la primera vez tardan unos minutos)")
        worker.join()
        if overlay_error:
            raise overlay_error[0]
        say(f"  {'listas' if overlay_built[0] else 'sin cambios'} ({time.monotonic() - overlay_start:.0f} s)")

    save_discs(ini, es, jp)
    say("\nPara jugar: ./jugar.sh")


class Progress:
    """One bar for the game and the voices, printed as '@ fraction text' for the launcher."""

    def __init__(self, voices: bool) -> None:
        self.lock = threading.Lock()
        self.parts = {"game": 0.0, "voices": 0.0 if voices else 1.0}
        self.weights = {"game": 0.6 if voices else 1.0, "voices": 0.4 if voices else 0.0}
        self.text = ""

    def __call__(self, part: str, fraction: float, text: str = "") -> None:
        with self.lock:
            self.parts[part] = fraction
            self.text = text or self.text
            total = sum(self.parts[k] * w for k, w in self.weights.items())
            say(f"@ {total:.3f} {self.text}")


def prepare(es: Path, jp: Path | None, overlay: Path | None, dest: Path) -> None:
    dest.mkdir(parents=True, exist_ok=True)
    logs = dest / "registros"
    logs.mkdir(exist_ok=True)
    for old in logs.glob("*.log"):
        old.unlink()
    say("@ 0.000 Revisando los discos")
    elf = read_elf(es, SPAIN)
    if jp:
        read_elf(jp, JAPAN)
    progress = Progress(jp is not None)
    if game_ready(dest):
        progress.weights = {"game": 0.0, "voices": 1.0}
    with ThreadPoolExecutor() as pool:
        jobs = [pool.submit(prepare_game, elf, dest, logs / "recompilar.log",
                            lambda f, text="": progress("game", f, text))]
        if jp and overlay:
            def voices() -> None:
                build_overlay(overlay, es, jp, logs / "voces.log", lambda f: progress("voices", f))
                progress("voices", 1.0, "Preparando las voces japonesas" if progress.parts["game"] >= 1 else "")
            jobs.append(pool.submit(voices))
        if jp:
            jobs[0].add_done_callback(lambda job: progress("game", 1.0, "Preparando las voces japonesas"))
        for job in as_completed(jobs):
            job.result()
    shutil.rmtree(dest / "obj", ignore_errors=True)
    for path in [*dest.glob("ps2_*.c"), *dest.glob("ps2_*.h")]:
        path.unlink()
    say("@ 1.000 Listo")


def launcher_main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(prog="port.py preparar", description="Prepara el juego para el lanzador.")
    parser.add_argument("--es", type=Path, required=True)
    parser.add_argument("--jp", type=Path)
    parser.add_argument("--overlay", type=Path)
    parser.add_argument("--salida", type=Path, required=True)
    args = parser.parse_args(argv)
    signal.signal(signal.SIGTERM, lambda *_: os._exit(143))
    os.nice(10)
    try:
        prepare(args.es, args.jp, args.overlay, args.salida.resolve())
    except PortError as e:
        lines = [line for line in str(e).splitlines() if line.strip()]
        (args.salida / "registros" / "error.log").write_text(str(e), encoding="utf-8")
        say(f"! {lines[-1] if len(lines) == 1 or 'Falló' in lines[-1] else lines[-2]}")
        return 1
    return 0


def main() -> int:
    if sys.argv[1:2] == ["preparar"]:
        return launcher_main(sys.argv[2:])
    if sys.argv[1:2] == ["id"]:
        text = f'#define PS2_GAME_ID "{game_id()}"\n'
        Path(sys.argv[2]).write_text(text)
        return 0
    parser = argparse.ArgumentParser(
        prog="compilar.sh",
        description="Revisa tus discos y compila el port. Al repetirlo solo rehace lo que cambió.")
    parser.add_argument("es_iso", type=Path, help="ISO de Forbidden Siren, PAL España (SCES-52330)")
    parser.add_argument("jp_iso", type=Path, nargs="?",
                        help="ISO de SIREN, Japón (SCPS-15053), para jugar con las voces japonesas")
    args = parser.parse_args()
    try:
        run(args.es_iso.expanduser().resolve(), args.jp_iso.expanduser().resolve() if args.jp_iso else None)
    except PortError as e:
        print(f"\n{e}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print("\nCancelado", file=sys.stderr)
        return 130
    return 0


if __name__ == "__main__":
    sys.exit(main())
