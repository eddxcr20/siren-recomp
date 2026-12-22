import glob
import json
import os
import shlex
import shutil
import signal
import subprocess
import time
import zipfile
from typing import NamedTuple

from . import config, emulog, pine

PCSX2 = "pcsx2-qt"
USER_DIR = os.path.expanduser("~/.config/PCSX2")
WORKSPACE = "special:pcsx2ref"


class Watch(NamedTuple):
    addr: int
    width: int


def parse_watch(spec: str) -> Watch:
    addr, _, width = spec.partition(":")
    return Watch(int(addr, 0), int(width or "4"))


def parse_until(spec: str) -> tuple[int, int]:
    addr, value = spec.split("=")
    return int(addr, 0), int(value, 0)


class Recorder:
    def __init__(self, watches: list[Watch]):
        self.watches = watches
        self.last: list[int | None] = [None] * len(watches)
        self.transitions: list[dict] = []

    def sample(self, t: float, words: list[int]):
        for i, (watch, word) in enumerate(zip(self.watches, words)):
            value = word & ((1 << (8 * watch.width)) - 1)
            if value != self.last[i]:
                self.last[i] = value
                self.transitions.append(
                    {"t": round(t, 4), "addr": f"0x{watch.addr:X}",
                     "value": f"0x{value:X}"})


def read_watches(client: pine.Pine, watches: list[Watch]) -> list[int]:
    words = client.read_many([w.addr & ~3 for w in watches])
    return [word >> (8 * (w.addr & 3)) for w, word in zip(watches, words)]


def prepare_config(workdir: str, renderer: str = "null",
                   audio: bool = False) -> str:
    cfg = os.path.join(workdir, "cfg")
    root = os.path.join(cfg, "PCSX2")
    for sub in ("memcards", "sstates", "logs"):
        shutil.rmtree(os.path.join(root, sub), ignore_errors=True)
    os.makedirs(os.path.join(root, "inis"), exist_ok=True)
    with open(os.path.join(USER_DIR, "inis", "PCSX2.ini")) as fp:
        user_ini = fp.read()
    ini = config.isolated_ini(user_ini, os.path.join(USER_DIR, "bios"),
                              renderer=renderer, audio=audio)
    with open(os.path.join(root, "inis", "PCSX2.ini"), "w") as fp:
        fp.write(ini)
    return cfg


def hyprland_env() -> dict[str, str]:
    env = dict(os.environ)
    if env.get("HYPRLAND_INSTANCE_SIGNATURE"):
        return env
    hypr = os.path.join(env.get("XDG_RUNTIME_DIR", "/tmp"), "hypr")
    newest = max(os.listdir(hypr),
                 key=lambda d: os.path.getmtime(os.path.join(hypr, d)))
    env["HYPRLAND_INSTANCE_SIGNATURE"] = newest
    return env


def command_line(cfg: str, iso: str, pidfile: str,
                 state: str | None = None, audio: str | None = None) -> str:
    load = f"-statefile {shlex.quote(state)} " if state else ""
    sound = (f"SDL_AUDIO_DRIVER=disk "
             f"SDL_AUDIO_DISK_OUTPUT_FILE={shlex.quote(audio)} " if audio else "")
    return (f"echo $$ > {shlex.quote(pidfile)}; exec env {sound}"
            f"XDG_CONFIG_HOME={shlex.quote(cfg)} {PCSX2} -nogui -batch "
            f"-fastboot {load}-- {shlex.quote(iso)}")


def dispatch_expr(command: str, workspace: str | None) -> str:
    if workspace is None:
        return f"hl.dsp.exec_cmd([==[{command}]==])"
    return (f'hl.dsp.exec_cmd([==[{command}]==], '
            f'{{ workspace = "{workspace} silent" }})')


def hyprland_available() -> bool:
    if not shutil.which("hyprctl"):
        return False
    if os.environ.get("HYPRLAND_INSTANCE_SIGNATURE"):
        return True
    hypr = os.path.join(os.environ.get("XDG_RUNTIME_DIR", "/tmp"), "hypr")
    return os.path.isdir(hypr) and bool(os.listdir(hypr))


def launch(cfg: str, iso: str, pidfile: str, state: str | None = None,
           workspace: str | None = WORKSPACE, audio: str | None = None) -> int:
    if os.path.exists(pidfile):
        os.remove(pidfile)
    command = command_line(cfg, iso, pidfile, state, audio)
    if hyprland_available():
        subprocess.run(["hyprctl", "dispatch", dispatch_expr(command, workspace)],
                       env=hyprland_env(), check=True, capture_output=True)
    else:
        subprocess.Popen(["sh", "-c", command], start_new_session=True,
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        if os.path.exists(pidfile):
            with open(pidfile) as fp:
                text = fp.read().strip()
            if text:
                return int(text)
        time.sleep(0.05)
    raise RuntimeError("PCSX2 no arrancó (sin pidfile)")


def collect_states(cfg: str, dest: str) -> list[str]:
    os.makedirs(dest, exist_ok=True)
    saved = []
    for p2s in sorted(glob.glob(os.path.join(cfg, "PCSX2", "sstates", "*.p2s"))):
        target = os.path.join(dest, os.path.basename(p2s))
        shutil.copy(p2s, target)
        saved.append(target)
    return saved


def sink_input_of(streams: list[dict], clients: list[dict], pid: int) -> int | None:
    owners = {str(client["index"]) for client in clients
              if client.get("properties", {}).get("application.process.id") == str(pid)}
    for stream in streams:
        if (stream.get("properties", {}).get("application.process.id") == str(pid)
                or str(stream.get("client")) in owners):
            return stream["index"]
    return None


def pactl_json(*what: str) -> list[dict]:
    out = subprocess.run(["pactl", "-f", "json", "list", *what],
                         check=True, capture_output=True, text=True).stdout
    return json.loads(out)


def route_audio(pid: int, sink: str, timeout: float = 20.0) -> int | None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline and os.path.exists(f"/proc/{pid}"):
        index = sink_input_of(pactl_json("sink-inputs"), pactl_json("clients"), pid)
        if index is not None:
            subprocess.run(["pactl", "move-sink-input", str(index), sink],
                           check=True, capture_output=True)
            return index
        time.sleep(0.25)
    return None


def play(iso: str, workdir: str, workspace: str | None = None,
         sink: str | None = None) -> list[str]:
    iso, workdir = os.path.abspath(iso), os.path.abspath(workdir)
    cfg = prepare_config(workdir, "user", audio=True)
    pid = launch(cfg, iso, os.path.join(workdir, "pcsx2.pid"),
                 workspace=workspace)
    if sink:
        route_audio(pid, sink)
    while os.path.exists(f"/proc/{pid}"):
        time.sleep(0.5)
    return collect_states(cfg, os.path.join(workdir, "states"))


def connect(path: str, timeout: float) -> pine.Pine:
    deadline = time.monotonic() + timeout
    while True:
        try:
            client = pine.Pine(path)
            if client.status() == pine.RUNNING:
                return client
            client.close()
        except (OSError, pine.PineError):
            if time.monotonic() > deadline:
                raise
        time.sleep(0.1)


SAVESTATE_FILES = {"ram": ("eeMemory.bin", "ram.bin"),
                   "screen": ("Screenshot.png", "screen.png")}


def extract_savestate(p2s: str, out: str) -> dict[str, str]:
    files = {}
    with zipfile.ZipFile(p2s) as z:
        for key, (member, name) in SAVESTATE_FILES.items():
            path = os.path.join(out, name)
            with open(path, "wb") as fp:
                fp.write(z.read(member))
            files[key] = path
    return files


def snapshot(client: pine.Pine, cfg: str, out: str, slot: int = 1) -> dict[str, str]:
    pattern = os.path.join(cfg, "PCSX2", "sstates", f"*.{slot:02d}.p2s")
    for old in glob.glob(pattern):
        os.remove(old)
    client.save_state(slot)
    deadline = time.monotonic() + 30
    while time.monotonic() < deadline:
        found = glob.glob(pattern)
        if found:
            time.sleep(0.5)
            return extract_savestate(found[0], out)
        time.sleep(0.05)
    raise RuntimeError("PCSX2 no escribió el savestate")


def run(iso: str, out: str, watches: list[Watch],
        until: tuple[int, int] | None, linger: float, timeout: float,
        snap: bool, workdir: str, renderer: str = "null",
        state: str | None = None, audio: str | None = None) -> dict:
    iso, out, workdir = (os.path.abspath(p) for p in (iso, out, workdir))
    state = os.path.abspath(state) if state else None
    audio = os.path.abspath(audio) if audio else None
    os.makedirs(out, exist_ok=True)
    cfg = prepare_config(workdir, renderer, audio is not None)
    sock = pine.socket_path()
    if os.path.exists(sock):
        os.remove(sock)
    start = time.monotonic()
    pid = launch(cfg, iso, os.path.join(workdir, "pcsx2.pid"), state,
                 audio=audio)
    recorder = Recorder(watches)
    result = {"iso": iso, "state": state, "audio": audio, "watches": [f"0x{w.addr:X}:{w.width}" for w in watches],
              "until_hit": None, "ram": None, "screen": None}
    try:
        client = connect(sock, 30)
        result["pcsx2"] = client.version()
        all_watches = watches + ([Watch(until[0], 4)] if until else [])
        stop_at = start + timeout
        while time.monotonic() < stop_at:
            t = time.monotonic() - start
            words = read_watches(client, all_watches)
            recorder.sample(t, words[:len(watches)])
            if until and result["until_hit"] is None and words[-1] == until[1]:
                result["until_hit"] = round(t, 4)
                if snap:
                    result.update(snapshot(client, cfg, out))
                stop_at = min(stop_at, time.monotonic() + linger)
            time.sleep(0.001)
        client.close()
    finally:
        os.kill(pid, signal.SIGKILL)
    log_path = os.path.join(cfg, "PCSX2", "logs", "emulog.txt")
    with open(log_path, errors="replace") as fp:
        log = fp.read()
    shutil.copy(log_path, os.path.join(out, "emulog.txt"))
    result["transitions"] = recorder.transitions
    result["cd_reads"] = [r._asdict() for r in emulog.cd_reads(log)]
    with open(os.path.join(out, "trace.json"), "w") as fp:
        json.dump(result, fp, indent=1)
    return result
