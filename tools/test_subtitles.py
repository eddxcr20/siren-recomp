import unittest

import subtitles


def token(text: str, at_ms: int, p: float = 0.95) -> dict:
    return {"text": text, "t_dtw": at_ms // 10, "p": p, "offsets": {"from": at_ms, "to": at_ms}}


def segment(tokens: list[dict]) -> dict:
    return {"offsets": {"from": 0, "to": 0}, "text": "".join(t["text"] for t in tokens),
            "tokens": [token("[_BEG_]", 0)] + tokens}


def transcript(*segments: dict) -> dict:
    return {"transcription": list(segments)}


class SubtitlesTest(unittest.TestCase):
    def test_word_times_skip_punctuation_tokens(self) -> None:
        words = subtitles.segment_words(segment([token(" ¿", 1000), token("Qué", 6340), token(" es", 6500),
                                                 token("?", 9900)]))
        self.assertEqual([w.text for w in words], ["¿Qué", "es?"])
        self.assertAlmostEqual(words[0].start, 6.34)
        self.assertAlmostEqual(words[1].end, 6.5)

    def test_sentences_split_on_pause_and_lines_hold_after_last_word(self) -> None:
        lines = subtitles.transcript_lines(transcript(segment([
            token(" ¿", 0), token("Quién", 2000), token(" está", 2300), token(" ahí", 2600), token("?", 2600),
            token(" ¿", 3100), token("Quién", 3200), token(" es", 3400), token("?", 3400)])))
        self.assertEqual([l.text for l in lines], ["¿Quién está ahí?", "¿Quién es?"])
        self.assertAlmostEqual(lines[0].start, 1.8)
        self.assertAlmostEqual(lines[0].end, 3.0)
        self.assertGreaterEqual(lines[1].end - lines[1].start, subtitles.MIN_SECONDS)

    def test_credit_hallucinations_and_collapsed_alignments_are_dropped(self) -> None:
        credits = segment([token(" Subtítulos", 500), token(" por", 800), token(" Amara", 1100)])
        collapsed = segment([token(" uno", 6540), token(" dos", 6540), token(" tres", 6540), token(" cuatro", 6540)])
        self.assertEqual(subtitles.transcript_lines(transcript(credits, collapsed)), [])

    def test_groans_and_text_repeated_at_every_window_are_dropped(self) -> None:
        groan = segment([token(" Ah", 500), token(",", 500), token(" ah", 900), token(",", 900), token(" ah", 1300)])
        chant = {"offsets": {"from": 30000, "to": 31000}, "text": " El Espíritu Santo",
                 "tokens": [token(" El", 30500), token(" Espíritu", 30900), token(" Santo", 31200)]}
        first = dict(chant, offsets={"from": 0, "to": 1000})
        grunt = segment([token(" ¡Hu", 500), token("ah", 600), token("!", 600), token(" ¡Uff", 900), token("!", 900)])
        self.assertEqual(subtitles.transcript_lines(transcript(groan, first, chant, grunt)), [])
        kept = segment([token(" ¡Ah", 500), token(",", 500), token(" socorro", 900), token("!", 900)])
        self.assertEqual([l.text for l in subtitles.transcript_lines(transcript(kept))], ["¡Ah, socorro!"])

    def test_voice_line_lasts_for_the_japanese_clip(self) -> None:
        lines = subtitles.single_line(transcript(segment([token(" ¡Socorro", 300), token("!", 1100)])), 2.4)
        self.assertEqual([(l.start, l.end, l.text) for l in lines], [(0.0, 2.4, "¡Socorro!")])

    def test_both_variants_of_a_voice_take_the_text_of_the_close_one(self) -> None:
        inventory = {"movies": [], "clips": [
            {"stage": 1, "str_file": "str\\str01.bin", "name": "vc\\s_inv_kyo_48_0c.svag", "kind": "voice",
             "sha1": "a" * 40, "dubbed": True, "jp_sector": 10, "jp_sectors": 27, "jp_seconds": 2.0, "seconds": 2.0},
            {"stage": 1, "str_file": "str\\str01.bin", "name": "vc\\s_inv_kyo_48_0j.svag", "kind": "voice",
             "sha1": "b" * 40, "dubbed": True, "jp_sector": 20, "jp_sectors": 41, "jp_seconds": 3.0, "seconds": 3.0}]}
        texts = {"a" * 40: [subtitles.Line(0.0, 2.0, "Hola.")], "b" * 40: [subtitles.Line(0.0, 3.0, "Ola.")]}
        streams = subtitles.stream_entries(inventory, texts)
        self.assertEqual(streams["str\\str01.bin"]["20"]["lines"], [{"start": 0.0, "end": 3.0, "text": "Hola."}])
        self.assertEqual(streams["str\\str01.bin"]["10"]["lines"][0]["text"], "Hola.")
        tsv = subtitles.to_tsv({"movies": {"movie\\data01.pss": [{"start": 6.14, "end": 8.0, "text": "¿Qué\tpasa?"}]},
                                "streams": streams})
        self.assertEqual(tsv.splitlines(), ["M\tmovie\\data01.pss\t6.14\t8.00\t¿Qué pasa?",
                                            "S\tstr\\str01.bin\t10\t27\t2.00\t0.00\t2.00\tHola.",
                                            "S\tstr\\str01.bin\t20\t41\t3.00\t0.00\t3.00\tHola."])


if __name__ == "__main__":
    unittest.main()
