import argparse
import json
import re
from dataclasses import asdict, dataclass
from pathlib import Path

SENTENCE_END = re.compile(r"[.?!…]$")
HALLUCINATION = re.compile(r"subt[ií]tul|sincroniz|amara|suscr[ií]b|gracias por ver|www\.|\.com", re.IGNORECASE)
LEAD = 0.2
HOLD = 0.5
MIN_CHARS_PER_SECOND = 17.0
MIN_SECONDS = 1.0
GAP_SPLIT = 0.8
SENTENCE_GAP = 0.3
MAX_CHARS = 84
MIN_SECONDS_PER_WORD = 0.04
MIN_MEAN_P = 0.45
WINDOW_MS = 30000
INTERJECTION = re.compile(r"^((h?[aeiou]+[hfgm]*)+|m+|h+m+|(j[aeiou]+)+|a+y+)$")


@dataclass
class Word:
    text: str
    start: float
    end: float
    p: float


@dataclass
class Line:
    start: float
    end: float
    text: str


def token_time(token: dict) -> float:
    return token["t_dtw"] / 100 if token["t_dtw"] >= 0 else token["offsets"]["from"] / 1000


def word_from_tokens(tokens: list[dict]) -> Word:
    text = "".join(t["text"] for t in tokens).strip()
    spoken = [t for t in tokens if any(ch.isalnum() for ch in t["text"])] or tokens
    return Word(text, token_time(spoken[0]), token_time(spoken[-1]), min(t["p"] for t in spoken))


def segment_words(segment: dict) -> list[Word]:
    groups: list[list[dict]] = []
    for token in segment["tokens"]:
        if token["text"].startswith("[_"):
            continue
        if token["text"].startswith(" ") or not groups:
            groups.append([token])
            continue
        groups[-1].append(token)
    words = [word_from_tokens(g) for g in groups]
    return [w for w in words if w.text]


def plausible(words: list[Word]) -> bool:
    if not words:
        return False
    text = " ".join(w.text for w in words)
    if HALLUCINATION.search(text):
        return False
    if sum(w.p for w in words) / len(words) < MIN_MEAN_P:
        return False
    span = words[-1].end - words[0].start
    return len(words) < 3 or span >= MIN_SECONDS_PER_WORD * len(words)


def lexical(words: list[Word]) -> bool:
    return any(not INTERJECTION.match(re.sub(r"[^\w]", "", w.text.lower())) for w in words)


def window_repeats(segments: list[dict]) -> set[str]:
    starts = [s["text"].strip() for s in segments if s["offsets"]["from"] % WINDOW_MS == 0]
    return {text for text in starts if starts.count(text) > 1}


def transcript_words(transcript: dict) -> list[Word]:
    out: list[Word] = []
    repeated = window_repeats(transcript["transcription"])
    for segment in transcript["transcription"]:
        words = segment_words(segment)
        if segment["text"].strip() in repeated or not plausible(words) or not lexical(words):
            continue
        out += words
    return out


def group_words(words: list[Word]) -> list[list[Word]]:
    groups: list[list[Word]] = []
    for word in words:
        if not groups:
            groups.append([word])
            continue
        current = groups[-1]
        gap = word.start - current[-1].end
        length = sum(len(w.text) + 1 for w in current) + len(word.text)
        after_sentence = bool(SENTENCE_END.search(current[-1].text))
        if gap >= GAP_SPLIT or length > MAX_CHARS or (after_sentence and gap >= SENTENCE_GAP):
            groups.append([word])
            continue
        current.append(word)
    return groups


def timed_lines(groups: list[list[Word]]) -> list[Line]:
    lines: list[Line] = []
    for index, group in enumerate(groups):
        text = " ".join(w.text for w in group)
        start = max(0.0, group[0].start - LEAD)
        if lines:
            start = max(start, lines[-1].end)
        end = max(group[-1].end + HOLD, start + max(MIN_SECONDS, len(text) / MIN_CHARS_PER_SECOND))
        if index + 1 < len(groups):
            end = min(end, max(start + 0.1, groups[index + 1][0].start - LEAD))
        lines.append(Line(round(start, 2), round(end, 2), text))
    return lines


def transcript_lines(transcript: dict) -> list[Line]:
    return timed_lines(group_words(transcript_words(transcript)))


def single_line(transcript: dict, seconds: float) -> list[Line]:
    words = transcript_words(transcript)
    if not words:
        return []
    return [Line(0.0, round(max(seconds, MIN_SECONDS), 2), " ".join(w.text for w in words))]


def variant_key(clip: dict) -> tuple[int, str]:
    return clip["stage"], re.sub(r"_(\d)[a-z]\.svag$", r"_\1", clip["name"])


def load(path: Path) -> dict | None:
    return json.loads(path.read_text()) if path.exists() else None


def build(inventory: dict, audio: Path) -> dict:
    movies: dict[str, list[dict]] = {}
    for m in inventory["movies"]:
        transcript = load(audio / "movie" / (m["name"].split("\\")[-1][:-4] + ".wav.json"))
        lines = transcript_lines(transcript) if transcript else []
        if lines:
            movies[m["name"]] = [asdict(line) for line in lines]
    texts: dict[str, list[Line]] = {}
    for c in inventory["clips"]:
        if not c["dubbed"] or c["kind"] not in ("demo", "voice") or c["sha1"] in texts:
            continue
        transcript = load(audio / c["kind"] / f"{c['sha1'][:12]}.wav.json")
        if transcript is None:
            continue
        texts[c["sha1"]] = transcript_lines(transcript) if c["kind"] == "demo" else \
            single_line(transcript, c["jp_seconds"] or c["seconds"])
    return {"version": 1, "language": "es", "movies": movies, "streams": stream_entries(inventory, texts)}


def stream_entries(inventory: dict, texts: dict[str, list[Line]]) -> dict[str, dict[str, dict]]:
    closed = {variant_key(c): texts.get(c["sha1"]) for c in inventory["clips"]
              if c["kind"] == "voice" and c["name"].endswith("c.svag") and texts.get(c["sha1"])}
    streams: dict[str, dict[str, dict]] = {}
    for c in inventory["clips"]:
        lines = texts.get(c["sha1"])
        if c["kind"] == "voice" and variant_key(c) in closed:
            source = closed[variant_key(c)]
            lines = [Line(source[0].start, round(max(c["jp_seconds"] or c["seconds"], MIN_SECONDS), 2), source[0].text)]
        if not lines or c["jp_sector"] < 0:
            continue
        table = streams.setdefault(c["str_file"], {})
        table.setdefault(str(c["jp_sector"]), {"name": c["name"], "kind": c["kind"], "sectors": c["jp_sectors"],
                                               "seconds": c["jp_seconds"] or c["seconds"],
                                               "lines": [asdict(line) for line in lines]})
    return streams


def clean(text: str) -> str:
    return " ".join(text.split())


def to_tsv(subs: dict) -> str:
    rows: list[str] = []
    for name, lines in subs["movies"].items():
        rows += [f"M\t{name}\t{l['start']:.2f}\t{l['end']:.2f}\t{clean(l['text'])}" for l in lines]
    for name, table in subs["streams"].items():
        for sector, entry in sorted(table.items(), key=lambda item: int(item[0])):
            rows += [f"S\t{name}\t{sector}\t{entry['sectors']}\t{entry['seconds']:.2f}\t{l['start']:.2f}\t"
                     f"{l['end']:.2f}\t{clean(l['text'])}" for l in entry["lines"]]
    return "\n".join(rows) + "\n"


def cmd_build(args) -> None:
    inventory = json.loads(Path(args.inventory).read_text())
    subs = build(inventory, Path(args.audio))
    Path(args.out).write_text(json.dumps(subs, indent=1, ensure_ascii=False))
    Path(args.out).with_suffix(".tsv").write_text(to_tsv(subs))
    stream_lines = sum(len(e["lines"]) for t in subs["streams"].values() for e in t.values())
    print(f"{len(subs['movies'])} movies, {sum(len(v) for v in subs['movies'].values())} lines; "
          f"{sum(len(t) for t in subs['streams'].values())} stream clips, {stream_lines} lines -> {args.out}")


def main() -> None:
    parser = argparse.ArgumentParser()
    sub = parser.add_subparsers(required=True)
    p = sub.add_parser("build")
    p.add_argument("--inventory", default="../work/subs/inventory.json")
    p.add_argument("--audio", default="../work/subs/audio_es")
    p.add_argument("-o", "--out", default="../work/subs/es.json")
    p.set_defaults(func=cmd_build)
    args = parser.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
