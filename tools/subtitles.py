import argparse
import csv
import json
import os
import re
import subprocess
from collections import Counter
from dataclasses import dataclass
from pathlib import Path

SENTENCE_END = re.compile(r"[.?!…]$")
HALLUCINATION = re.compile(r"subt[ií]tul|sincroniz|amara|suscr[ií]b|gracias por ver|www\.|\.com", re.IGNORECASE)
LEAD = 0.1
HOLD = 0.5
MIN_CHARS_PER_SECOND = 17.0
MIN_SECONDS = 1.0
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
CLOSERS = "»”\"')"
PUNCTUATED = re.compile(r"[.?!…,;:]$")
HARD_END = re.compile(r"([?!]|(?<!\.)\.)$")
BREAK_AFTER = re.compile(r"[,;:]$")
JOIN_GAP = 3.0
MIN_PIECE = 20
QUOTED = re.compile(r"^«([^«»]*)»([.?!…]?)$")
JOIN = "+"
DROP = "-"
SPLIT = "|"
REVIEW_FILE = "revision.csv"
REVIEW_COLUMNS = ["escenario", "tipo", "audio", "segundo", "archivo", "n", "automática", "corrección", "comentario"]
KINDS = {"movie": ("película", "peliculas"), "demo": ("cinemática", "cinematicas"), "voice": ("voz", "voces")}
PENDING = ".pendiente"
LOG_MOVIE = re.compile(r"subs: [\d.]+ s movie (\S+) starts")
LOG_CLIP = re.compile(r"subs: [\d.]+ s clip (\S+) sector (\d+) starts")
LOG_NAME = re.compile(r"port-(\d{4})(\d\d)(\d\d)-(\d\d)(\d\d)\d\d(.*)")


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
    source: float = 0.0


@dataclass
class Line:
    start: float
    end: float
    text: str
    source: float = 0.0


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


def bare(text: str) -> str:
    return text.rstrip(CLOSERS)


def continues(text: str) -> bool:
    letters = [ch for ch in text if ch.isalpha()]
    return bool(letters) and letters[0].islower()


def ends_sentence(text: str) -> bool:
    return bool(SENTENCE_END.search(bare(text)))


def phrase_text(phrase: list[Word]) -> str:
    return " ".join(w.text for w in phrase)


def phrase_span(phrase: list[Word]) -> Span:
    return Span(phrase[0].start, phrase[-1].end, phrase_text(phrase))


def sentences(words: list[Word]) -> list[list[Word]]:
    out = [[words[0]]]
    for word in words[1:]:
        last = out[-1][-1]
        if ends_sentence(last.text) and not continues(word.text) and word.start - last.end >= SENTENCE_GAP:
            out.append([word])
            continue
        out[-1].append(word)
    return out


def shifted(word: Word, offset: float) -> Word:
    return Word(word.text, word.start + offset, word.end + offset, word.p)


def transcript_phrases(transcript: dict, offset: float = 0.0) -> list[list[Word]]:
    out: list[list[Word]] = []
    repeated = window_repeats(transcript["transcription"])
    for segment in transcript["transcription"]:
        words = segment_words(segment)
        if segment["text"].strip() in repeated or not plausible(words) or not lexical(words):
            continue
        out += sentences([shifted(w, offset) for w in words])
    return out


def punctuated(phrases: list[list[Word]]) -> list[list[Word]]:
    out: list[list[Word]] = []
    for index, phrase in enumerate(phrases):
        last = phrase[-1]
        following = phrases[index + 1][0].text if index + 1 < len(phrases) else ""
        if PUNCTUATED.search(bare(last.text)) or continues(following):
            out.append(phrase)
            continue
        out.append(phrase[:-1] + [Word(last.text + ".", last.start, last.end, last.p)])
    return out


def joined(phrases: list[list[Word]]) -> list[list[Word]]:
    out: list[list[Word]] = []
    for phrase in phrases:
        if out and continues(phrase[0].text) and not HARD_END.search(bare(out[-1][-1].text)) \
                and phrase[0].start - out[-1][-1].end <= JOIN_GAP:
            out[-1] = out[-1] + phrase
            continue
        out.append(phrase)
    return out


def break_score(phrase: list[Word], k: int) -> tuple[bool, bool, int, int]:
    left, right = len(phrase_text(phrase[:k])), len(phrase_text(phrase[k:]))
    rank = 0 if ends_sentence(phrase[k - 1].text) else 1 if BREAK_AFTER.search(bare(phrase[k - 1].text)) else 2
    return max(left, right) > MAX_CHARS, min(left, right) < MIN_PIECE, rank, abs(left - right)


def fitted(phrase: list[Word]) -> list[list[Word]]:
    if len(phrase_text(phrase)) <= MAX_CHARS or len(phrase) < 2:
        return [phrase]
    k = min(range(1, len(phrase)), key=lambda i: break_score(phrase, i))
    return fitted(phrase[:k]) + fitted(phrase[k:])


def script_spans(phrases: list[list[Word]]) -> list[Span]:
    return [phrase_span(piece) for phrase in joined(punctuated(phrases)) for piece in fitted(phrase)]


def transcript_spans(transcript: dict) -> list[Span]:
    return script_spans(transcript_phrases(transcript))


def timed_lines(items: list[Span]) -> list[Line]:
    lines: list[Line] = []
    for index, item in enumerate(items):
        start = max(0.0, item.start - LEAD)
        if lines:
            start = max(start, lines[-1].end)
        end = max(item.end + HOLD, start + max(MIN_SECONDS, len(item.text) / MIN_CHARS_PER_SECOND))
        if index + 1 < len(items):
            end = min(end, max(start + 0.1, items[index + 1].start - LEAD))
        lines.append(Line(round(start, 2), round(end, 2), clean(item.text), item.source))
    return lines


def overlaps(item: Span, others: list[Span], margin: float) -> bool:
    return any(item.start < o.end + margin and o.start < item.end + margin for o in others)


def with_fill(primary: list[list[Word]], fill: list[list[Word]]) -> list[list[Word]]:
    taken = [phrase_span(p) for p in primary]
    extra = [f for f in fill if not overlaps(phrase_span(f), taken, FILL_MARGIN)]
    return sorted(primary + extra, key=lambda phrase: phrase[0].start)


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


def chunk_phrases(chunks: list[Path]) -> list[list[Word]]:
    out: list[list[Word]] = []
    for path in chunks:
        transcript = load(path.with_name(path.name + ".json"))
        if transcript is None:
            continue
        out += transcript_phrases(transcript, chunk_start(path))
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
            end = max(jp[k].end, jp[k].start + item.end - item.start, jp[k].start + 0.3)
            out.append(Span(jp[k].start, round(end, 2), item.text, item.start))
            continue
        if o >= 0:
            out.append(Span(es_speech[o].start, max(es_speech[o].end, item.end), item.text, item.start))
            continue
        out.append(Span(item.start, item.end, item.text, item.start))
    missing = [u for u in jp if not overlaps(u, out, 0.0) and u.end - u.start >= MISSING_MIN_SECONDS]
    return sorted(out, key=lambda item: item.start), missing


def media_lines(es: dict, chunks: list[Path], jp: list[Span], es_speech: list[Span]) -> tuple[list[Line], list[Span]]:
    items = script_spans(with_fill(transcript_phrases(es), chunk_phrases(chunks)))
    items, missing = retimed(items, jp, es_speech)
    return timed_lines(items), missing


def reading_end(text: str, seconds: float) -> float:
    return round(max(seconds, MIN_SECONDS, len(text) / MIN_CHARS_PER_SECOND), 2)


def single_line(transcript: dict, seconds: float) -> list[Line]:
    items = transcript_spans(transcript)
    if not items:
        return []
    text = clean(" ".join(item.text for item in items))
    return [Line(0.0, reading_end(text, seconds), text)]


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
        primary = transcript_spans(transcript)
        for a, b in fill_gaps(primary, segments_of(base.with_name(base.name + ".vad.json"))):
            start = max(0.0, a - CHUNK_PAD)
            target = out / media.kind / chunk_name(media.stem, start)
            if not target.exists():
                cut(base, target, start, b + CHUNK_PAD - start)
                written += 1
    print(f"{written} chunks written under {out}")


def respaced(run: list[Line], texts: list[str]) -> list[Line]:
    if len(texts) == len(run):
        return [Line(l.start, l.end, text, l.source) for l, text in zip(run, texts) if text]
    start, span = run[0].start, run[-1].end - run[0].start
    total = sum(len(text) for text in texts)
    out: list[Line] = []
    done = 0
    for text in texts:
        begin = round(start + span * done / total, 2)
        done += len(text)
        out.append(Line(begin, round(start + span * done / total, 2), text, run[0].source))
    return out


def row_keys(lines: list[Line]) -> list[tuple[str, int]]:
    seen: Counter[str] = Counter()
    keys: list[tuple[str, int]] = []
    for line in lines:
        keys.append((line.text, seen[line.text]))
        seen[line.text] += 1
    return keys


def corrected(name: str, lines: list[Line], review: dict, used: set[tuple[str, str, int]]) -> list[Line]:
    rows = review.get(name, {})
    runs: list[tuple[str, list[Line]]] = []
    for line, key in zip(lines, row_keys(lines)):
        used.add((name, *key))
        fix = rows.get(key, ("", ""))[0]
        if fix == JOIN and runs:
            runs[-1][1].append(line)
            continue
        runs.append((fix, [line]))
    out: list[Line] = []
    for fix, run in runs:
        if fix == DROP:
            continue
        out += respaced(run, [part.strip() for part in (fix or run[0].text).split(SPLIT) if part.strip()])
    return out


def stale_rows(review: dict, used: set[tuple[str, str, int]]) -> list[str]:
    return [f"{name}: {text}" for name, rows in review.items() for (text, n), (fix, _) in rows.items()
            if fix and (name, text, n) not in used]


@dataclass
class Entry:
    media: Media
    audio: str
    lines: list[Line]


def media_entries(inventory: dict, audio: Path, chunk_audio: Path, jp_audio: Path) -> tuple[list[Entry], list[dict]]:
    entries: list[Entry] = []
    missing_jp: list[dict] = []
    for media in media_items(inventory):
        base = f"{media.kind}/{media.stem}.wav"
        transcript = load(audio / f"{base}.json")
        if transcript is None:
            continue
        chunks = sorted((chunk_audio / media.kind).glob(f"{media.stem}@*.wav"))
        jp = jp_speech(segments_of(jp_audio / f"{base}.vad.json"), load(jp_audio / f"{base}.json"))
        es_speech = [Span(a, b, "") for a, b in segments_of(audio / f"{base}.vad.json")]
        lines, missing = media_lines(transcript, chunks, jp, es_speech)
        missing_jp += [{"file": media.name, "stage": media.stage, "start": round(u.start, 2), "end": round(u.end, 2),
                        "jp": u.text} for u in missing]
        entries.append(Entry(media, base, lines))
    return entries, missing_jp


def voice_entries(inventory: dict, audio: Path) -> list[Entry]:
    entries: list[Entry] = []
    seen: set[str] = set()
    for c in inventory["clips"]:
        if c["kind"] != "voice" or not c["dubbed"] or c["sha1"] in seen:
            continue
        seen.add(c["sha1"])
        transcript = load(audio / f"voice/{c['sha1'][:12]}.wav.json")
        if transcript is not None:
            media = Media("voice", c["sha1"][:12], c["name"], c["stage"])
            entries.append(Entry(media, f"voice/{media.stem}.wav", single_line(transcript, c["jp_seconds"] or c["seconds"])))
    return entries


def closed_variants(inventory: dict, voices: list[Entry]) -> set[tuple[int, str]]:
    heard = {e.media.stem for e in voices if e.lines}
    return {variant_key(c) for c in inventory["clips"]
            if c["kind"] == "voice" and c["name"].endswith("c.svag") and c["sha1"][:12] in heard}


def shown_as_heard(inventory: dict, closed: set[tuple[int, str]]) -> set[str]:
    return {c["sha1"][:12] for c in inventory["clips"]
            if c["kind"] == "voice" and (c["name"].endswith("c.svag") or variant_key(c) not in closed)}


def line_dict(line: Line) -> dict:
    return {"start": line.start, "end": line.end, "text": line.text}


def build(inventory: dict, audio: Path, chunk_audio: Path, jp_audio: Path, review: dict,
          used: set[tuple[str, str, int]]) -> dict:
    entries, missing = media_entries(inventory, audio, chunk_audio, jp_audio)
    voices = voice_entries(inventory, audio)
    movies = {e.media.name: [line_dict(l) for l in corrected(e.media.name, e.lines, review, used)]
              for e in entries if e.media.kind == "movie"}
    texts = {e.media.stem: corrected(e.media.name, e.lines, review, used) for e in entries if e.media.kind == "demo"}
    texts |= {e.media.stem: corrected(e.media.name, e.lines, review, used) for e in voices}
    return {"version": 1, "language": "es", "movies": {k: v for k, v in movies.items() if v},
            "streams": stream_entries(inventory, texts, closed_variants(inventory, voices)), "review": missing}


def stream_entries(inventory: dict, texts: dict[str, list[Line]], closed: set[tuple[int, str]]) -> dict[str, dict[str, dict]]:
    close = {variant_key(c): texts.get(c["sha1"][:12], []) for c in inventory["clips"]
             if c["kind"] == "voice" and c["name"].endswith("c.svag") and variant_key(c) in closed}
    streams: dict[str, dict[str, dict]] = {}
    for c in inventory["clips"]:
        lines = texts.get(c["sha1"][:12]) if c["dubbed"] else None
        if c["kind"] == "voice" and variant_key(c) in close:
            source = close[variant_key(c)]
            lines = [Line(source[0].start, reading_end(source[0].text, c["jp_seconds"] or c["seconds"]),
                          source[0].text)] if source else []
        if not lines or c["jp_sector"] < 0:
            continue
        table = streams.setdefault(c["str_file"], {})
        seconds = max([c["jp_seconds"] or c["seconds"]] + [line.end for line in lines])
        table.setdefault(str(c["jp_sector"]), {"name": c["name"], "kind": c["kind"], "sectors": c["jp_sectors"],
                                               "seconds": seconds, "lines": [line_dict(line) for line in lines]})
    return streams


def clean(text: str) -> str:
    text = " ".join(text.split())
    quoted = QUOTED.match(text)
    if not quoted:
        return text
    inner, mark = quoted.groups()
    return inner if PUNCTUATED.search(inner) else inner + (mark or ".")


def to_tsv(subs: dict) -> str:
    rows: list[str] = []
    for name, lines in subs["movies"].items():
        rows += [f"M\t{name}\t{l['start']:.2f}\t{l['end']:.2f}\t{clean(l['text'])}" for l in lines]
    for name, table in subs["streams"].items():
        for sector, entry in sorted(table.items(), key=lambda item: int(item[0])):
            rows += [f"S\t{name}\t{sector}\t{entry['sectors']}\t{entry['seconds']:.2f}\t{l['start']:.2f}\t"
                     f"{l['end']:.2f}\t{clean(l['text'])}" for l in entry["lines"]]
    return "\n".join(rows) + "\n"


def load_review(folder: Path) -> dict[str, dict[tuple[str, int], tuple[str, str]]]:
    review: dict[str, dict[tuple[str, int], tuple[str, str]]] = {}
    for path in sorted(folder.glob(f"**/{REVIEW_FILE}")):
        with path.open(encoding="utf-8-sig", newline="") as f:
            for row in csv.DictReader(f):
                review.setdefault(row["archivo"], {})[(row["automática"], int(row["n"]))] = \
                    (row["corrección"].strip(), row["comentario"].strip())
    return review


def entry_key(entry: Entry) -> str:
    return entry.media.name if entry.media.kind == "movie" else entry.media.stem


def clip_keys(inventory: dict, closed: set[tuple[int, str]]) -> dict[tuple[str, int], str]:
    close = {variant_key(c): c["sha1"][:12] for c in inventory["clips"]
             if c["kind"] == "voice" and c["name"].endswith("c.svag")}
    keys: dict[tuple[str, int], str] = {}
    for c in inventory["clips"]:
        if c["jp_sector"] >= 0:
            heard = close[variant_key(c)] if c["kind"] == "voice" and variant_key(c) in closed else c["sha1"][:12]
            keys.setdefault((c["str_file"], c["jp_sector"]), heard)
    return keys


def heard_order(log: str, clips: dict[tuple[str, int], str]) -> list[str]:
    keys: list[str] = []
    for line in log.splitlines():
        movie = LOG_MOVIE.search(line)
        clip = LOG_CLIP.search(line)
        key = movie.group(1) if movie else clips.get((clip.group(1), int(clip.group(2)))) if clip else None
        if key and key not in keys:
            keys.append(key)
    return keys


def session_name(log: Path) -> str:
    stamp = LOG_NAME.fullmatch(log.stem)
    return f"{stamp[1]}-{stamp[2]}-{stamp[3]} {stamp[4]}.{stamp[5]}{stamp[6]}" if stamp else log.stem


def listening_path(entry: Entry) -> str:
    name = entry.media.name.split("\\")[-1].rsplit(".", 1)[0]
    return f"{KINDS[entry.media.kind][1]}/{name}.wav"


def entry_order(entry: Entry) -> tuple[bool, int, bool, str]:
    return entry.media.kind == "movie", entry.media.stage, entry.media.kind != "demo", entry.media.name


def review_rows(entries: list[Entry], previous: dict) -> list[dict]:
    rows: list[dict] = []
    for entry in entries:
        for line, key in zip(entry.lines, row_keys(entry.lines)):
            fix, note = previous.get(entry.media.name, {}).get(key, ("", ""))
            rows.append({"escenario": entry.media.stage or "", "tipo": KINDS[entry.media.kind][0],
                         "audio": listening_path(entry), "segundo": f"{line.source:.1f}", "archivo": entry.media.name,
                         "n": key[1], "automática": key[0], "corrección": fix, "comentario": note})
    return rows


def orphan_rows(previous: dict, listed: set[tuple[str, str, int]]) -> list[dict]:
    return [{"escenario": "", "tipo": "", "audio": "", "segundo": "", "archivo": name, "n": n, "automática": text,
             "corrección": fix, "comentario": note}
            for name, kept in previous.items() for (text, n), (fix, note) in kept.items()
            if (fix or note) and (name, text, n) not in listed]


def write_sheet(path: Path, rows: list[dict]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", encoding="utf-8-sig", newline="") as f:
        writer = csv.DictWriter(f, REVIEW_COLUMNS)
        writer.writeheader()
        writer.writerows(rows)


def sessions(logs: list[Path], entries: list[Entry], clips: dict[tuple[str, int], str]) -> dict[str, list[Entry]]:
    by_key = {entry_key(e): e for e in entries}
    placed: set[str] = set()
    out: dict[str, list[Entry]] = {}
    for log in logs:
        heard = [k for k in heard_order(log.read_text(errors="replace"), clips) if k in by_key and k not in placed]
        placed |= set(heard)
        if heard:
            out[f"partidas/{session_name(log)}"] = [by_key[k] for k in heard]
    out[PENDING] = sorted((e for e in entries if entry_key(e) not in placed), key=entry_order)
    return out


def cmd_review(args) -> None:
    inventory = json.loads(Path(args.inventory).read_text())
    out, listen = Path(args.out), Path(args.listen)
    entries, _ = media_entries(inventory, Path(args.audio), Path(args.chunk_audio), Path(args.jp_audio))
    voices = voice_entries(inventory, Path(args.audio))
    closed = closed_variants(inventory, voices)
    own = shown_as_heard(inventory, closed)
    entries = [e for e in entries + [v for v in voices if v.media.stem in own] if e.lines]
    previous = load_review(out)
    folders = sessions(sorted(Path(args.logs).glob("*.log")), entries, clip_keys(inventory, closed))
    sheets = {folder: review_rows(group, previous) for folder, group in folders.items()}
    listed = {(row["archivo"], row["automática"], row["n"]) for rows in sheets.values() for row in rows}
    sheets[PENDING] += orphan_rows(previous, listed)
    wanted = {out / folder / listening_path(e): listen / e.audio for folder, group in folders.items()
              if folder != PENDING for e in group}
    for target, source in wanted.items():
        if not target.exists():
            target.parent.mkdir(parents=True, exist_ok=True)
            os.link(source, target)
    for stale in [f for f in out.glob("**/*.wav") if f not in wanted] + \
            [f for f in out.glob(f"**/{REVIEW_FILE}") if str(f.parent.relative_to(out)) not in sheets]:
        stale.unlink()
    for folder, rows in sheets.items():
        write_sheet(out / folder / REVIEW_FILE, rows)
    for empty in sorted((d for d in out.rglob("*") if d.is_dir()), key=lambda d: len(d.parts), reverse=True):
        if not any(empty.iterdir()):
            empty.rmdir()
    print(f"{len(folders) - 1} sessions under {out / 'partidas'}; "
          f"{sum(len(g) for f, g in folders.items() if f != PENDING)} files heard, {len(folders[PENDING])} not yet")


def cmd_build(args) -> None:
    inventory = json.loads(Path(args.inventory).read_text())
    review = load_review(Path(args.review))
    used: set[tuple[str, str, int]] = set()
    subs = build(inventory, Path(args.audio), Path(args.chunk_audio), Path(args.jp_audio), review, used)
    Path(args.out).write_text(json.dumps(subs, indent=1, ensure_ascii=False))
    Path(args.tsv).parent.mkdir(parents=True, exist_ok=True)
    Path(args.tsv).write_text(to_tsv(subs))
    stream_lines = sum(len(e["lines"]) for t in subs["streams"].values() for e in t.values())
    print(f"{len(subs['movies'])} movies, {sum(len(v) for v in subs['movies'].values())} lines; "
          f"{sum(len(t) for t in subs['streams'].values())} stream clips, {stream_lines} lines -> {args.tsv}; "
          f"{len(subs['review'])} Japanese lines without Spanish text -> {args.out}")
    fixes = sum(1 for rows in review.values() for fix, _ in rows.values() if fix)
    notes = [f"{name}: {text} -> {note}" for name, rows in review.items() for (text, _), (_, note) in rows.items() if note]
    print(f"{fixes} corrections and {len(notes)} comments from {args.review}")
    for stale in stale_rows(review, used):
        print(f"correction not applied: {stale}")
    for note in notes:
        print(f"comment: {note}")


def main() -> None:
    parser = argparse.ArgumentParser()
    sub = parser.add_subparsers(required=True)
    p = sub.add_parser("build")
    p.add_argument("--inventory", default="../work/subs/inventory.json")
    p.add_argument("--audio", default="../work/subs/audio_es")
    p.add_argument("--chunk-audio", default="../work/subs/audio_es_chunks")
    p.add_argument("--jp-audio", default="../work/subs/audio_jp")
    p.add_argument("--review", default="../work/dialogos")
    p.add_argument("-o", "--out", default="../work/subs/es.json")
    p.add_argument("--tsv", default="../subs/es.tsv")
    p.set_defaults(func=cmd_build)
    p = sub.add_parser("review")
    p.add_argument("--inventory", default="../work/subs/inventory.json")
    p.add_argument("--audio", default="../work/subs/audio_es")
    p.add_argument("--chunk-audio", default="../work/subs/audio_es_chunks")
    p.add_argument("--jp-audio", default="../work/subs/audio_jp")
    p.add_argument("--listen", default="../work/subs/audio_es_full")
    p.add_argument("--logs", default="../work/dialogos/registro")
    p.add_argument("-o", "--out", default="../work/dialogos")
    p.set_defaults(func=cmd_review)
    p = sub.add_parser("chunks")
    p.add_argument("--inventory", default="../work/subs/inventory.json")
    p.add_argument("--audio", default="../work/subs/audio_es")
    p.add_argument("-o", "--out", default="../work/subs/audio_es_chunks")
    p.set_defaults(func=cmd_chunks)
    args = parser.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
