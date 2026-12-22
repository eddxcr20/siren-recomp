import argparse
import hashlib
import json
import os
import re
import struct
import subprocess
import sys
from array import array
from concurrent.futures import ProcessPoolExecutor
from dataclasses import asdict, dataclass
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from build import KEEP_ES_AUDIO, SPECIAL_STAGE, STAGES, DirSource, stage_sources
from clipmap import SECTOR, clip_spans, map_entries, trimmed
from gamedata import stream_table, stream_tables
from pss import read_body
from pssdata import data_payload
from psadpcm import decode_interleaved, decode_mono
from sldi import decompress
from soundlist import BGM, EXST_SIZE, VOICES, records, table_name

FRAME = 16
SAMPLES_PER_FRAME = 28
STEREO_INTERLEAVE = 0x400
WHISPER_RATE = 16000
DEMO = "demo"
VOICE = "voice"
MUSIC = "music"


@dataclass
class Clip:
    stage: int
    str_file: str
    name: str
    kind: str
    sector: int
    sectors: int
    channels: int
    rate: int
    seconds: float
    sha1: str
    method: str
    jp_name: str
    jp_sector: int
    jp_sectors: int
    jp_seconds: float
    dubbed: bool


@dataclass
class Movie:
    name: str
    channels: int
    rate: int
    seconds: float
    jp_seconds: float
    sha1: str


def clip_kind(name: str) -> str:
    if name.startswith("vc\\"):
        return VOICE
    base = name.split("\\")[-1]
    if len(base) > 6 and base[0] == "s" and base[3] == "d" and base.endswith(".int"):
        return DEMO
    return MUSIC


def exst_formats(data: bytes) -> dict[str, tuple[int, int]]:
    out: dict[str, tuple[int, int]] = {}
    for ctype in (VOICES, BGM):
        for r in records(data, ctype):
            block = data[r.exst:r.exst + EXST_SIZE]
            channels = struct.unpack_from("<H", block, 6)[0]
            rate = struct.unpack_from("<I", block, 8)[0]
            out[table_name(r.name, ctype)] = (channels, rate)
    return out


def adpcm_seconds(raw: bytes, channels: int, rate: int) -> float:
    return len(raw) // FRAME * SAMPLES_PER_FRAME / channels / rate


def stage_data(source: DirSource, nn: int) -> tuple[bytes, bytes, str]:
    container, strn = stage_sources(nn)
    blob = source.read(container)
    payload = blob if nn == SPECIAL_STAGE else data_payload(blob)
    str_name = f"str\\str{strn:02d}.bin"
    return decompress(payload), source.read(str_name), str_name


def stage_clips(es: DirSource, jp: DirSource, nn: int) -> list[Clip]:
    es_out, es_str, str_name = stage_data(es, nn)
    jp_out, jp_str, _ = stage_data(jp, nn)
    _, es_entries = stream_table(es_out, stream_tables(es_out)[0])
    _, jp_entries = stream_table(jp_out, stream_tables(jp_out)[0])
    es_spans = clip_spans(es_entries, len(es_str) // SECTOR)
    jp_spans = clip_spans(jp_entries, len(jp_str) // SECTOR)
    es_formats = exst_formats(es_out)
    jp_formats = exst_formats(jp_out)
    clips: list[Clip] = []
    for m in map_entries(es_entries, jp_entries, es_str, jp_str):
        if m.entry.sector < 0:
            continue
        span = es_spans[m.entry.sector]
        raw = trimmed(es_str, span)
        channels, rate = es_formats.get(m.entry.name, (1, 48000))
        sha1 = hashlib.sha1(raw).hexdigest()
        jp_seconds = 0.0
        jp_sha1 = ""
        jp_sectors = 0
        if m.sector >= 0:
            jp_sectors = jp_spans[m.sector][1] - jp_spans[m.sector][0]
            jp_raw = trimmed(jp_str, jp_spans[m.sector])
            jp_channels, jp_rate = jp_formats.get(m.source, (channels, rate))
            jp_seconds = adpcm_seconds(jp_raw, jp_channels, jp_rate)
            jp_sha1 = hashlib.sha1(jp_raw).hexdigest()
        clips.append(Clip(nn, str_name, m.entry.name, clip_kind(m.entry.name), span[0], span[1] - span[0],
                          channels, rate, round(adpcm_seconds(raw, channels, rate), 3), sha1, m.method,
                          m.source, m.sector, jp_sectors, round(jp_seconds, 3), sha1 != jp_sha1))
    return clips


def movie_names(root: Path) -> list[str]:
    names = sorted(p.name for p in (root / "movie").glob("*.pss"))
    return [f"movie\\{n}" for n in names if f"movie\\{n}" not in KEEP_ES_AUDIO]


def movie_entry(es: DirSource, jp: DirSource, name: str) -> Movie:
    info, body = read_body(es.read(name))
    jp_info, _ = read_body(jp.read(name))
    return Movie(name, info.channels, info.rate, round(info.seconds, 3), round(jp_info.seconds, 3),
                 hashlib.sha1(body).hexdigest())


def cmd_inventory(args) -> None:
    es = DirSource(Path(args.es))
    jp = DirSource(Path(args.jp))
    clips = [c for nn in STAGES + [SPECIAL_STAGE] for c in stage_clips(es, jp, nn)]
    movies = [movie_entry(es, jp, n) for n in movie_names(Path(args.es))]
    out = Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps({"clips": [asdict(c) for c in clips], "movies": [asdict(m) for m in movies]},
                              indent=1, ensure_ascii=False))
    for kind in (DEMO, VOICE, MUSIC):
        for dubbed in (True, False):
            group = [c for c in clips if c.kind == kind and c.dubbed == dubbed]
            unique = {c.sha1: c.seconds for c in group}
            label = "dubbed" if dubbed else "same as JP"
            print(f"{kind} {label}: {len(group)} entries, {len(unique)} unique, {sum(unique.values()) / 60:.1f} min")
    print(f"movies: {len(movies)}, {sum(m.seconds for m in movies) / 60:.1f} min")
    print(f"methods: { {k: sum(1 for c in clips if c.method == k) for k in sorted({c.method for c in clips})} }")


def mono_pcm(left: list[int] | array, right: list[int] | array | None) -> bytes:
    if right is None:
        return array("h", left).tobytes()
    n = min(len(left), len(right))
    return array("h", ((left[i] + right[i]) >> 1 for i in range(n))).tobytes()


def write_wav(pcm: bytes, rate: int, path: Path, out_rate: int) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "s16le", "-ar", str(rate), "-ac", "1", "-i", "-",
                    "-ar", str(out_rate or rate), str(path)], input=pcm, check=True)


def clip_job(job: tuple[str, str, int, int, int, int, str, int]) -> str:
    root, str_file, sector, sectors, channels, rate, target, out_rate = job
    data = DirSource(Path(root)).read(str_file)
    raw = trimmed(data, (sector, sector + sectors))
    if channels == 1:
        pcm = mono_pcm(decode_mono(raw), None)
    else:
        left, right = decode_interleaved(raw, 2, STEREO_INTERLEAVE)
        pcm = mono_pcm(left, right)
    write_wav(pcm, rate, Path(target), out_rate)
    return target


def movie_job(job: tuple[str, str, str, int]) -> str:
    root, name, target, out_rate = job
    info, body = read_body(DirSource(Path(root)).read(name))
    left = array("h")
    right = array("h")
    block = info.channels * info.interleave
    for base in range(0, len(body) - block + 1, block):
        left.frombytes(body[base:base + info.interleave])
        right.frombytes(body[base + info.interleave:base + 2 * info.interleave])
    write_wav(mono_pcm(left, right), info.rate, Path(target), out_rate)
    return target


def cmd_extract(args) -> None:
    inventory = json.loads(Path(args.inventory).read_text())
    root = Path(args.root)
    out = Path(args.out)
    kinds = set(args.kinds.split(","))
    jobs: list[tuple] = []
    seen: set[str] = set()
    for c in inventory["clips"]:
        if c["kind"] not in kinds or not c["dubbed"] or c["sha1"] in seen:
            continue
        seen.add(c["sha1"])
        target = out / c["kind"] / f"{c['sha1'][:12]}.wav"
        sector, sectors = (c["jp_sector"], c["jp_sectors"]) if args.japanese else (c["sector"], c["sectors"])
        if not target.exists() and sector >= 0:
            jobs.append((str(root), c["str_file"], sector, sectors, c["channels"], c["rate"], str(target), args.rate))
    movie_jobs = []
    if "movie" in kinds:
        for m in inventory["movies"]:
            target = out / "movie" / (m["name"].split("\\")[-1][:-4] + ".wav")
            if not target.exists():
                movie_jobs.append((str(root), m["name"], str(target), args.rate))
    with ProcessPoolExecutor(max_workers=args.jobs) as pool:
        done = len(list(pool.map(clip_job, jobs))) + len(list(pool.map(movie_job, movie_jobs)))
    print(f"{done} files written under {out}")


def transcribe_command(args, files: list[str]) -> list[str]:
    audio = Path(args.audio).resolve()
    models = Path(args.models).resolve()
    command = ["docker", "run", "--rm", "--gpus", "all", "--network", "none", "--user", f"{os.getuid()}:{os.getgid()}",
               "-v", f"{models}:/models:ro", "-v", f"{audio}:/audio", "--entrypoint", "whisper-cli", args.image,
               "-m", f"/models/{args.model}", "-l", args.language, "-t", str(args.threads), "-ojf", "-np", "-sns"]
    if args.dtw:
        command += ["-dtw", args.dtw, "-nfa"]
    if args.vad_model:
        command += ["--vad", "-vm", f"/models/{args.vad_model}", "-vt", str(args.vad_threshold),
                    "-vsd", str(args.vad_min_silence_ms), "-vp", str(args.vad_pad_ms), "-vspd", str(args.vad_min_speech_ms)]
    for name in files:
        command += ["-f", f"/audio/{name}"]
    return command


def cmd_transcribe(args) -> None:
    audio = Path(args.audio)
    files = sorted(str(p.relative_to(audio)) for p in audio.glob("*/*.wav")
                   if args.force or not p.with_name(p.name + ".json").exists())
    command = transcribe_command(args, files)
    if args.print:
        print(" ".join(command[:command.index("-f")] if files else command), f"... {len(files)} files")
        return
    if files:
        subprocess.run(command, check=True)
    print(f"{len(files)} files transcribed under {audio}")


SEGMENT_LINE = re.compile(r"Speech segment \d+: start = ([\d.]+), end = ([\d.]+)")


def parse_segments(text: str) -> list[list[float]]:
    return [[round(float(a) / 100, 2), round(float(b) / 100, 2)] for a, b in SEGMENT_LINE.findall(text)]


def segments_command(args, files: list[str]) -> list[str]:
    audio = Path(args.audio).resolve()
    models = Path(args.models).resolve()
    tool = (f"whisper-vad-speech-segments -vm /models/{args.vad_model} -np -vt {args.vad_threshold} "
            f"-vsd {args.vad_min_silence_ms} -vp {args.vad_pad_ms} -vspd {args.vad_min_speech_ms}")
    script = "; ".join(f'{tool} -f "/audio/{name}" > "/audio/{name}.vad.txt" 2>/dev/null' for name in files)
    return ["docker", "run", "--rm", "--gpus", "all", "--network", "none", "--user", f"{os.getuid()}:{os.getgid()}",
            "-v", f"{models}:/models:ro", "-v", f"{audio}:/audio", "--entrypoint", "bash", args.image, "-c", script]


def cmd_segments(args) -> None:
    audio = Path(args.audio)
    files = sorted(str(p.relative_to(audio)) for p in audio.glob("*/*.wav")
                   if args.force or not p.with_name(p.name + ".vad.txt").exists())
    if files:
        subprocess.run(segments_command(args, files), check=True)
    for name in files:
        txt = audio / f"{name}.vad.txt"
        (audio / f"{name}.vad.json").write_text(json.dumps(parse_segments(txt.read_text())))
        txt.unlink()
    print(f"{len(files)} files segmented under {audio}")


def main() -> None:
    parser = argparse.ArgumentParser()
    sub = parser.add_subparsers(required=True)
    p = sub.add_parser("inventory")
    p.add_argument("--es", default="../work/es")
    p.add_argument("--jp", default="../work/jp")
    p.add_argument("-o", "--out", default="../work/subs/inventory.json")
    p.set_defaults(func=cmd_inventory)
    p = sub.add_parser("extract")
    p.add_argument("--inventory", default="../work/subs/inventory.json")
    p.add_argument("--root", default="../work/es")
    p.add_argument("-o", "--out", default="../work/subs/audio_es")
    p.add_argument("--kinds", default="demo,voice,movie")
    p.add_argument("--japanese", action="store_true")
    p.add_argument("--rate", type=int, default=WHISPER_RATE, help="output rate; 0 keeps the game's")
    p.add_argument("-j", "--jobs", type=int, default=os.cpu_count())
    p.set_defaults(func=cmd_extract)
    p = sub.add_parser("transcribe")
    p.add_argument("--audio", default="../work/subs/audio_es")
    p.add_argument("--models", required=True)
    p.add_argument("--model", default="ggml-large-v3-turbo.bin")
    p.add_argument("--vad-model", default="")
    p.add_argument("--vad-threshold", type=float, default=0.3)
    p.add_argument("--vad-min-silence-ms", type=int, default=300)
    p.add_argument("--vad-pad-ms", type=int, default=200)
    p.add_argument("--vad-min-speech-ms", type=int, default=100)
    p.add_argument("--dtw", default="large.v3.turbo")
    p.add_argument("--image", default="ghcr.io/ggml-org/whisper.cpp:main-cuda")
    p.add_argument("--language", default="es")
    p.add_argument("--threads", type=int, default=8)
    p.add_argument("--force", action="store_true")
    p.add_argument("--print", action="store_true")
    p.set_defaults(func=cmd_transcribe)
    p = sub.add_parser("segments")
    p.add_argument("--audio", default="../work/subs/audio_jp")
    p.add_argument("--models", required=True)
    p.add_argument("--vad-model", default="ggml-silero-v5.1.2.bin")
    p.add_argument("--vad-threshold", type=float, default=0.3)
    p.add_argument("--vad-min-silence-ms", type=int, default=300)
    p.add_argument("--vad-pad-ms", type=int, default=30)
    p.add_argument("--vad-min-speech-ms", type=int, default=150)
    p.add_argument("--image", default="ghcr.io/ggml-org/whisper.cpp:main-cuda")
    p.add_argument("--force", action="store_true")
    p.set_defaults(func=cmd_segments)
    args = parser.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
