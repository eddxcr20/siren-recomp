import argparse
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
from concurrent.futures import ThreadPoolExecutor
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


def run_logged(cmd: list[str], log: Path, cwd: Path, progress: bool = False) -> None:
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


def recompile_stamp(elf: bytes) -> str:
    h = hashlib.sha256(elf)
    sources = sorted(CONFIG.glob("SCES_523.30*.json"))
    sources += sorted((TOOLS / "ps2recomp").glob("*.py")) + sorted((TOOLS / "vumicro").glob("*.py"))
    for path in sources + [Path(__file__).resolve()]:
        h.update(path.name.encode() + b"\0" + path.read_bytes())
    return h.hexdigest()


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


def recompile(elf: bytes, work: Path, log: Path) -> bool:
    dest = work / "generated"
    stamp = dest / "stamp"
    want = recompile_stamp(elf)
    if stamp.exists() and stamp.read_text() == want:
        return False
    elf_path = work / SPAIN.elf
    if not elf_path.exists() or elf_path.read_bytes() != elf:
        elf_path.write_bytes(elf)
    with tempfile.TemporaryDirectory(dir=work, prefix="generated-") as tmp:
        ee, vu = Path(tmp) / "ee", Path(tmp) / "vu"
        ee.mkdir()
        vu.mkdir()
        name = str(CONFIG / SPAIN.elf)
        ee_cmd = [sys.executable, "-m", "ps2recomp", str(elf_path), "-o", str(ee), "--game", name + ".json",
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
        stamp.unlink(missing_ok=True)
        sync_generated(ee, dest)
    stamp.write_text(want)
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


def build_overlay(path: Path, es: Path, jp: Path, log: Path) -> bool:
    if overlay_ready(path, es, jp):
        return False
    path.parent.mkdir(parents=True, exist_ok=True)
    fresh = path.with_name(path.name + ".tmp")
    run_logged([sys.executable, str(TOOLS / "overlay.py"), "build", "--es-iso", str(es), "--jp-iso", str(jp),
                "-o", str(fresh)], log, TOOLS)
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

    stage = Stage("Traducir el código del juego a C")
    stage.done("listo" if recompile(elf, WORK, logs / "recompilar.log") else "sin cambios")

    stage = Stage("Compilar el port")
    compile_port(build, compilers, logs / "compilar.log")
    stage.done("listo")

    if worker:
        say("Voces japonesas (la primera vez tardan unos minutos)")
        worker.join()
        if overlay_error:
            raise overlay_error[0]
        say(f"  {'listas' if overlay_built[0] else 'sin cambios'} ({time.monotonic() - overlay_start:.0f} s)")

    save_discs(ini, es, jp)
    say("\nPara jugar: ./jugar.sh")


def main() -> int:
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
