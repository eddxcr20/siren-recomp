import argparse
import json
import re
import subprocess
from dataclasses import asdict, dataclass
from pathlib import Path

SENTENCE_END = re.compile(r"[.?!…]$")
HALLUCINATION = re.compile(r"subt[ií]tul|sincroniz|amara|suscr[ií]b|gracias por ver|www\.|\.com", re.IGNORECASE)
LEAD = 0.1
HOLD = 0.5
MIN_CHARS_PER_SECOND = 17.0
MIN_SECONDS = 1.0
GAP_SPLIT = 0.8
SENTENCE_GAP = 0.3
MAX_CHARS = 84
MIN_SECONDS_PER_WORD = 0.04
MIN_MEAN_P = 0.45
WINDOW_MS = 30000
JP_HALLUCINATION = re.compile(r"ご視聴|チャンネル登録|字幕|最後までご覧|お疲れ様でした|ありがとうございました")
UTTERANCE_GAP = 0.6
MAX_SHIFT = 2.5
FILL_MARGIN = 0.5
MISSING_MIN_SECONDS = 0.4
CHUNK_PAD = 0.3
INTERJECTION = re.compile(r"^((h?[aeiou]+[hfgm]*)+|m+|h+m+|(j[aeiou]+)+|a+y+)$")


@dataclass
class Word:
    text: str
    start: float
    end: float
    p: float


@dataclass
class Span:
    start: float
    end: float
    text: str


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


def spans(groups: list[list[Word]]) -> list[Span]:
    return [Span(g[0].start, g[-1].end, " ".join(w.text for w in g)) for g in groups]


def timed_lines(items: list[Span]) -> list[Line]:
    lines: list[Line] = []
    for index, item in enumerate(items):
        start = max(0.0, item.start - LEAD)
        if lines:
            start = max(start, lines[-1].end)
        end = max(item.end + HOLD, start + max(MIN_SECONDS, len(item.text) / MIN_CHARS_PER_SECOND))
        if index + 1 < len(items):
            end = min(end, max(start + 0.1, items[index + 1].start - LEAD))
        lines.append(Line(round(start, 2), round(end, 2), item.text))
    return lines


def transcript_lines(transcript: dict) -> list[Line]:
    return timed_lines(spans(group_words(transcript_words(transcript))))


def overlaps(item: Span, others: list[Span], margin: float) -> bool:
    return any(item.start < o.end + margin and o.start < item.end + margin for o in others)


def with_fill(primary: list[Span], fill: list[Span]) -> list[Span]:
    extra = [f for f in fill if not overlaps(f, primary, FILL_MARGIN)]
    return sorted(primary + extra, key=lambda item: item.start)


def jp_utterances(transcript: dict) -> list[Span]:
    out: list[Span] = []
    repeated = window_repeats(transcript["transcription"])
    for segment in transcript["transcription"]:
        text = segment["text"].strip()
        if text in repeated or JP_HALLUCINATION.search(text):
            continue
        tokens = [t for t in segment["tokens"] if not t["text"].startswith("[_") and t["text"].strip()]
        if not tokens or sum(t["p"] for t in tokens) / len(tokens) < MIN_MEAN_P:
            continue
        times = [token_time(t) for t in tokens]
        if len(tokens) >= 4 and times[-1] - times[0] < MIN_SECONDS_PER_WORD * len(tokens):
            continue
        first = 0
        for k in range(1, len(tokens) + 1):
            if k < len(tokens) and times[k] - times[k - 1] <= UTTERANCE_GAP:
                continue
            out.append(Span(times[first], times[k - 1], "".join(t["text"] for t in tokens[first:k]).strip()))
            first = k
    return sorted(out, key=lambda item: item.start)


def jp_speech(segments: list[list[float]], transcript: dict | None) -> list[Span]:
    words = jp_utterances(transcript) if transcript else []
    out: list[Span] = []
    for start, end in segments:
        text = "".join(u.text for u in words if u.start < end + FILL_MARGIN and start < u.end + FILL_MARGIN)
        out.append(Span(start, end, text))
    return out


def chunk_name(media: str, start: float) -> str:
    return f"{media}@{int(round(start * 1000)):07d}.wav"


def chunk_start(path: Path) -> float:
    return int(path.name.split("@")[1].split(".")[0]) / 1000


def fill_gaps(primary: list[Span], segments: list[list[float]]) -> list[list[float]]:
    return [[a, b] for a, b in segments if not overlaps(Span(a, b, ""), primary, FILL_MARGIN)]


def chunk_spans(chunks: list[Path]) -> list[Span]:
    out: list[Span] = []
    for path in chunks:
        transcript = load(path.with_name(path.name + ".json"))
        if transcript is None:
            continue
        offset = chunk_start(path)
        out += [Span(i.start + offset, i.end + offset, i.text) for i in spans(group_words(transcript_words(transcript)))]
    return out


def align(es: list[Span], jp: list[Span]) -> list[int]:
    n, m = len(es), len(jp)
    score = [[0.0] * (m + 1) for _ in range(n + 1)]
    for i in range(1, n + 1):
        for j in range(1, m + 1):
            best = max(score[i - 1][j], score[i][j - 1])
            shift = abs(es[i - 1].start - jp[j - 1].start)
            if shift < MAX_SHIFT:
                best = max(best, score[i - 1][j - 1] + MAX_SHIFT - shift)
            score[i][j] = best
    match = [-1] * n
    i, j = n, m
    while i and j:
        shift = abs(es[i - 1].start - jp[j - 1].start)
        if shift < MAX_SHIFT and score[i][j] == score[i - 1][j - 1] + MAX_SHIFT - shift:
            match[i - 1] = j - 1
            i, j = i - 1, j - 1
        elif score[i][j] == score[i - 1][j]:
            i -= 1
        else:
            j -= 1
    return match


def retimed(es: list[Span], jp: list[Span], es_speech: list[Span]) -> tuple[list[Span], list[Span]]:
    match = align(es, jp)
    own = align(es, es_speech)
    out: list[Span] = []
    for item, k, o in zip(es, match, own):
        if k >= 0:
            out.append(Span(jp[k].start, max(jp[k].end, jp[k].start + 0.3), item.text))
            continue
        if o >= 0:
            out.append(Span(es_speech[o].start, max(es_speech[o].end, item.end), item.text))
            continue
        out.append(item)
    used = set(match)
    missing = [u for k, u in enumerate(jp) if k not in used and u.end - u.start >= MISSING_MIN_SECONDS]
    return sorted(out, key=lambda item: item.start), missing


def media_lines(es: dict, chunks: list[Path], jp: list[Span], es_speech: list[Span]) -> tuple[list[Line], list[Span]]:
    items = with_fill(spans(group_words(transcript_words(es))), chunk_spans(chunks))
    items, missing = retimed(items, jp, es_speech)
    return timed_lines(items), missing


def single_line(transcript: dict, seconds: float) -> list[Line]:
    words = transcript_words(transcript)
    if not words:
        return []
    return [Line(0.0, round(max(seconds, MIN_SECONDS), 2), " ".join(w.text for w in words))]


def variant_key(clip: dict) -> tuple[int, str]:
    return clip["stage"], re.sub(r"_(\d)[a-z]\.svag$", r"_\1", clip["name"])


def load(path: Path) -> dict | None:
    return json.loads(path.read_text()) if path.exists() else None


@dataclass
class Media:
    kind: str
    stem: str
    name: str
    stage: int


def media_items(inventory: dict) -> list[Media]:
    items = [Media("movie", m["name"].split("\\")[-1][:-4], m["name"], 0) for m in inventory["movies"]]
    seen: set[str] = set()
    for c in inventory["clips"]:
        if c["kind"] == "demo" and c["dubbed"] and c["sha1"] not in seen:
            seen.add(c["sha1"])
            items.append(Media("demo", c["sha1"][:12], c["name"], c["stage"]))
    return items


def segments_of(path: Path) -> list[list[float]]:
    return load(path) or []


def cut(source: Path, target: Path, start: float, seconds: float) -> None:
    target.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-ss", f"{start:.3f}", "-t", f"{seconds:.3f}", "-i", str(source),
                    str(target)], check=True)


def cmd_chunks(args) -> None:
    inventory = json.loads(Path(args.inventory).read_text())
    audio, out = Path(args.audio), Path(args.out)
    written = 0
    for media in media_items(inventory):
        base = audio / media.kind / f"{media.stem}.wav"
        transcript = load(base.with_name(base.name + ".json"))
        if transcript is None:
            continue
        primary = spans(group_words(transcript_words(transcript)))
        for a, b in fill_gaps(primary, segments_of(base.with_name(base.name + ".vad.json"))):
            start = max(0.0, a - CHUNK_PAD)
            target = out / media.kind / chunk_name(media.stem, start)
            if not target.exists():
                cut(base, target, start, b + CHUNK_PAD - start)
                written += 1
    print(f"{written} chunks written under {out}")


def build(inventory: dict, audio: Path, chunk_audio: Path, jp_audio: Path) -> dict:
    movies: dict[str, list[dict]] = {}
    review: list[dict] = []
    demo_lines: dict[str, list[Line]] = {}
    for media in media_items(inventory):
        base = f"{media.kind}/{media.stem}.wav"
        transcript = load(audio / f"{base}.json")
        if transcript is None:
            continue
        chunks = sorted((chunk_audio / media.kind).glob(f"{media.stem}@*.wav"))
        jp = jp_speech(segments_of(jp_audio / f"{base}.vad.json"), load(jp_audio / f"{base}.json"))
        es_speech = [Span(a, b, "") for a, b in segments_of(audio / f"{base}.vad.json")]
        lines, missing = media_lines(transcript, chunks, jp, es_speech)
        review += [{"file": media.name, "stage": media.stage, "start": round(u.start, 2), "end": round(u.end, 2),
                    "jp": u.text} for u in missing]
        if media.kind == "movie" and lines:
            movies[media.name] = [asdict(line) for line in lines]
        if media.kind == "demo":
            demo_lines[media.stem] = lines
    texts: dict[str, list[Line]] = {}
    for c in inventory["clips"]:
        if not c["dubbed"] or c["sha1"] in texts:
            continue
        if c["kind"] == "demo":
            texts[c["sha1"]] = demo_lines.get(c["sha1"][:12], [])
            continue
        transcript = load(audio / f"voice/{c['sha1'][:12]}.wav.json") if c["kind"] == "voice" else None
        if transcript is not None:
            texts[c["sha1"]] = single_line(transcript, c["jp_seconds"] or c["seconds"])
    return {"version": 1, "language": "es", "movies": movies, "streams": stream_entries(inventory, texts),
            "review": review}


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
    subs = build(inventory, Path(args.audio), Path(args.chunk_audio), Path(args.jp_audio))
    Path(args.out).write_text(json.dumps(subs, indent=1, ensure_ascii=False))
    Path(args.out).with_suffix(".tsv").write_text(to_tsv(subs))
    stream_lines = sum(len(e["lines"]) for t in subs["streams"].values() for e in t.values())
    print(f"{len(subs['movies'])} movies, {sum(len(v) for v in subs['movies'].values())} lines; "
          f"{sum(len(t) for t in subs['streams'].values())} stream clips, {stream_lines} lines; "
          f"{len(subs['review'])} Japanese lines without Spanish text -> {args.out}")


def main() -> None:
    parser = argparse.ArgumentParser()
    sub = parser.add_subparsers(required=True)
    p = sub.add_parser("build")
    p.add_argument("--inventory", default="../work/subs/inventory.json")
    p.add_argument("--audio", default="../work/subs/audio_es")
    p.add_argument("--chunk-audio", default="../work/subs/audio_es_chunks")
    p.add_argument("--jp-audio", default="../work/subs/audio_jp")
    p.add_argument("-o", "--out", default="../work/subs/es.json")
    p.set_defaults(func=cmd_build)
    p = sub.add_parser("chunks")
    p.add_argument("--inventory", default="../work/subs/inventory.json")
    p.add_argument("--audio", default="../work/subs/audio_es")
    p.add_argument("-o", "--out", default="../work/subs/audio_es_chunks")
    p.set_defaults(func=cmd_chunks)
    args = parser.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
