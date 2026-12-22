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
        self.assertAlmostEqual(lines[0].start, 1.9)
        self.assertAlmostEqual(lines[0].end, 3.1)
        self.assertGreaterEqual(round(lines[1].end - lines[1].start, 2), subtitles.MIN_SECONDS)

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

    def test_spanish_lines_take_the_time_of_the_nearest_japanese_utterance_in_order(self) -> None:
        es = [subtitles.Span(1.0, 2.0, "a"), subtitles.Span(5.0, 6.0, "b"), subtitles.Span(9.0, 10.0, "c")]
        jp = [subtitles.Span(1.8, 2.5, "あ"), subtitles.Span(4.2, 5.0, "い"), subtitles.Span(7.0, 8.0, "う"),
              subtitles.Span(9.5, 10.5, "え")]
        self.assertEqual(subtitles.align(es, jp), [0, 1, 3])
        items, missing = subtitles.retimed(es, jp, [])
        self.assertEqual([(i.start, i.text) for i in items], [(1.8, "a"), (4.2, "b"), (9.5, "c")])
        self.assertEqual([m.text for m in missing], ["う"])

    def test_lines_without_japanese_speech_near_take_the_spanish_voice_onset(self) -> None:
        es = [subtitles.Span(1.0, 2.0, "a"), subtitles.Span(20.0, 21.0, "b")]
        items, _ = subtitles.retimed(es, [subtitles.Span(6.0, 7.0, "あ")], [subtitles.Span(0.7, 1.9, "")])
        self.assertEqual([(i.start, i.end) for i in items], [(0.7, 2.0), (20.0, 21.0)])

    def test_japanese_utterances_split_on_pauses_and_skip_credits(self) -> None:
        speech = segment([token("な", 1000), token("んだ", 1200), token("あれ", 1400), token("誰", 3000), token("だ", 3200)])
        credits = segment([token("ご視聴", 5000), token("ありがとうございました", 6000)])
        utterances = subtitles.jp_utterances(transcript(speech, credits))
        self.assertEqual([(u.start, u.end, u.text) for u in utterances], [(1.0, 1.4, "なんだあれ"), (3.0, 3.2, "誰だ")])

    def test_vad_fill_only_adds_lines_where_the_first_pass_had_none(self) -> None:
        primary = [subtitles.Span(10.0, 12.0, "¿Quién es?")]
        fill = [subtitles.Span(10.2, 11.0, "¿Quién?"), subtitles.Span(3.0, 4.0, "¿Qué es eso?")]
        self.assertEqual([i.text for i in subtitles.with_fill(primary, fill)], ["¿Qué es eso?", "¿Quién es?"])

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
