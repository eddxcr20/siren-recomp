import tempfile
import unittest
from pathlib import Path

import subtitles


def token(text: str, at_ms: int, p: float = 0.95) -> dict:
    return {"text": text, "t_dtw": at_ms // 10, "p": p, "offsets": {"from": at_ms, "to": at_ms}}


def segment(tokens: list[dict]) -> dict:
    return {"offsets": {"from": 0, "to": 0}, "text": "".join(t["text"] for t in tokens),
            "tokens": [token("[_BEG_]", 0)] + tokens}


def transcript(*segments: dict) -> dict:
    return {"transcription": list(segments)}


def word(text: str, start: float, end: float) -> subtitles.Word:
    return subtitles.Word(text, start, end, 0.95)


def lines_of(data: dict) -> list[subtitles.Line]:
    return subtitles.timed_lines(subtitles.transcript_spans(data))


class SubtitlesTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)

    def test_word_times_skip_punctuation_tokens(self) -> None:
        words = subtitles.segment_words(segment([token(" ¿", 1000), token("Qué", 6340), token(" es", 6500),
                                                 token("?", 9900)]))
        self.assertEqual([w.text for w in words], ["¿Qué", "es?"])
        self.assertAlmostEqual(words[0].start, 6.34)
        self.assertAlmostEqual(words[1].end, 6.5)

    def test_sentences_split_on_pause_and_lines_hold_after_last_word(self) -> None:
        lines = lines_of(transcript(segment([
            token(" ¿", 0), token("Quién", 2000), token(" está", 2300), token(" ahí", 2600), token("?", 2600),
            token(" ¿", 3100), token("Quién", 3200), token(" es", 3400), token("?", 3400)])))
        self.assertEqual([l.text for l in lines], ["¿Quién está ahí?", "¿Quién es?"])
        self.assertAlmostEqual(lines[0].start, 1.9)
        self.assertAlmostEqual(lines[0].end, 3.1)
        self.assertGreaterEqual(round(lines[1].end - lines[1].start, 2), subtitles.MIN_SECONDS)

    def test_a_sentence_is_not_split_on_its_pauses_nor_after_a_trailing_ellipsis(self) -> None:
        water = segment([token(" Esta", 0), token(" agua", 300), token(" roja", 600), token(" ahora", 2400),
                         token(" corre", 2700), token(" por", 3000), token(" tus", 3200), token(" venas", 3500),
                         token(",", 3500), token(" sustituyendo", 5500), token(" a", 5900), token(" la", 6000),
                         token(" sangre", 6300), token(".", 6300)])
        shot = segment([token(" Me", 10000), token("...", 10000), token(" me", 11500), token(" acaban", 11800),
                        token(" de", 12000), token(" disparar", 12300), token(",", 12300), token(" pero", 12600),
                        token("...", 12600)])
        self.assertEqual([l.text for l in lines_of(transcript(water, shot))],
                         ["Esta agua roja ahora corre por tus venas, sustituyendo a la sangre.",
                          "Me... me acaban de disparar, pero..."])

    def test_whisper_segments_end_sentences_and_lowercase_ones_continue_the_last(self) -> None:
        lines = lines_of(transcript(
            segment([token(" Comprendo", 1000)]),
            segment([token(" Escucha", 1500), token(",", 1500), token(" ven", 1800), token(" conmigo", 2100)]),
            segment([token(" Aquí", 3000), token("...", 3000)]),
            segment([token(" no", 4500), token(" estás", 4700), token(" a", 4900), token(" salvo", 5100)])))
        self.assertEqual([l.text for l in lines], ["Comprendo.", "Escucha, ven conmigo.", "Aquí... no estás a salvo."])

    def test_a_line_too_long_for_two_rows_splits_at_its_best_break(self) -> None:
        text = ("Me estoy concentrando en lo que nos rodea, así que no puedo cuidarte todo el tiempo "
                "y tendrás que seguirme sin hacer ruido.")
        words = [token(" " + w, 500 + 300 * k) for k, w in enumerate(text.split())]
        lines = lines_of(transcript(segment(words)))
        self.assertEqual([l.text for l in lines],
                         ["Me estoy concentrando en lo que nos rodea,",
                          "así que no puedo cuidarte todo el tiempo y tendrás que seguirme sin hacer ruido."])

    def test_credit_hallucinations_and_collapsed_alignments_are_dropped(self) -> None:
        credits = segment([token(" Subtítulos", 500), token(" por", 800), token(" Amara", 1100)])
        collapsed = segment([token(" uno", 6540), token(" dos", 6540), token(" tres", 6540), token(" cuatro", 6540)])
        self.assertEqual(lines_of(transcript(credits, collapsed)), [])

    def test_groans_and_text_repeated_at_every_window_are_dropped(self) -> None:
        groan = segment([token(" Ah", 500), token(",", 500), token(" ah", 900), token(",", 900), token(" ah", 1300)])
        chant = {"offsets": {"from": 30000, "to": 31000}, "text": " El Espíritu Santo",
                 "tokens": [token(" El", 30500), token(" Espíritu", 30900), token(" Santo", 31200)]}
        first = dict(chant, offsets={"from": 0, "to": 1000})
        grunt = segment([token(" ¡Hu", 500), token("ah", 600), token("!", 600), token(" ¡Uff", 900), token("!", 900)])
        self.assertEqual(lines_of(transcript(groan, first, chant, grunt)), [])
        kept = segment([token(" ¡Ah", 500), token(",", 500), token(" socorro", 900), token("!", 900)])
        self.assertEqual([l.text for l in lines_of(transcript(kept))], ["¡Ah, socorro!"])

    def test_spanish_lines_take_the_time_of_the_nearest_japanese_utterance_in_order(self) -> None:
        es = [subtitles.Span(1.0, 2.0, "a"), subtitles.Span(5.0, 6.0, "b"), subtitles.Span(9.0, 10.0, "c")]
        jp = [subtitles.Span(1.8, 2.5, "あ"), subtitles.Span(4.2, 5.0, "い"), subtitles.Span(7.0, 8.0, "う"),
              subtitles.Span(9.5, 10.5, "え")]
        self.assertEqual(subtitles.align(es, jp), [0, 1, 3])
        items, missing = subtitles.retimed(es, jp, [])
        self.assertEqual([(i.start, i.text) for i in items], [(1.8, "a"), (4.2, "b"), (9.5, "c")])
        self.assertEqual([m.text for m in missing], ["う"])

    def test_a_line_spanning_several_japanese_utterances_lasts_as_its_spanish_speech(self) -> None:
        es = [subtitles.Span(1.0, 5.0, "Me... me acaban de disparar.")]
        jp = [subtitles.Span(1.2, 1.8, "あ"), subtitles.Span(3.5, 5.6, "い")]
        items, missing = subtitles.retimed(es, jp, [])
        self.assertEqual([(i.start, i.end) for i in items], [(1.2, 5.2)])
        self.assertEqual(missing, [])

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
        primary = [[word("¿Quién", 10.0, 10.5), word("es?", 11.5, 12.0)]]
        fill = [[word("¿Quién?", 10.2, 11.0)], [word("¿Qué", 3.0, 3.4), word("es", 3.5, 3.7), word("eso?", 3.8, 4.0)]]
        merged = subtitles.with_fill(primary, fill)
        self.assertEqual([subtitles.phrase_text(p) for p in merged], ["¿Qué es eso?", "¿Quién es?"])

    def test_voice_line_lasts_for_the_japanese_clip_or_its_reading_time(self) -> None:
        lines = subtitles.single_line(transcript(segment([token(" ¡Socorro", 300), token("!", 1100)])), 2.4)
        self.assertEqual([(l.start, l.end, l.text) for l in lines], [(0.0, 2.4, "¡Socorro!")])
        long = subtitles.single_line(transcript(segment([token(" No", 100), token(" puedes", 300),
                                                         token(" levantarte", 500), token(" y", 700),
                                                         token(" marcharte", 800), token(" así", 900)])), 1.0)
        self.assertEqual([(l.end, l.text) for l in long], [(2.18, "No puedes levantarte y marcharte así.")])

    def test_a_line_wrapped_in_quotes_loses_them(self) -> None:
        self.assertEqual(subtitles.clean("«Resistirse es  inútil»."), "Resistirse es inútil.")
        self.assertEqual(subtitles.clean("«¿Qué?»"), "¿Qué?")
        self.assertEqual(subtitles.clean("Dijo «no»."), "Dijo «no».")

    def test_review_rows_replace_join_split_and_drop_lines_keeping_their_time(self) -> None:
        name = "movie\\data02.pss"
        review = {name: {("Aquí...", 0): ("Aquí... no estás a salvo.", ""), ("No estás a salvo.", 0): ("+", ""),
                         ("Sígueme, Kyoja.", 0): ("Sígueme. | Rápido, Kyoya.", "es Miyako"),
                         ("¡No!", 1): ("-", ""), ("Uno.", 0): ("Uno, dos.", ""), ("dos.", 0): ("+", ""),
                         ("Ya no está.", 0): ("Ya no estaba.", "")}}
        lines = [subtitles.Line(1.0, 2.0, "Aquí..."), subtitles.Line(2.5, 4.0, "No estás a salvo."),
                 subtitles.Line(5.0, 8.0, "Sígueme, Kyoja."), subtitles.Line(9.0, 10.0, "¡No!"),
                 subtitles.Line(10.5, 11.0, "¡No!"), subtitles.Line(13.0, 14.0, "Uno."),
                 subtitles.Line(14.5, 15.0, "dos.")]
        used: set[tuple[str, str, int]] = set()
        out = subtitles.corrected(name, lines, review, used)
        self.assertEqual([(l.start, l.end, l.text) for l in out],
                         [(1.0, 4.0, "Aquí... no estás a salvo."), (5.0, 6.09, "Sígueme."),
                          (6.09, 8.0, "Rápido, Kyoya."), (9.0, 10.0, "¡No!"), (13.0, 15.0, "Uno, dos.")])
        self.assertEqual(subtitles.stale_rows(review, used), [f"{name}: Ya no está."])

    def test_the_review_sheet_lists_every_line_once_and_keeps_earlier_corrections(self) -> None:
        movie = subtitles.Entry(subtitles.Media("movie", "data02", "movie\\data02.pss", 0), "movie/data02.wav",
                                [subtitles.Line(1.0, 2.0, "¡No!", 0.8), subtitles.Line(3.0, 4.0, "¡No!", 2.9)])
        voice = subtitles.Entry(subtitles.Media("voice", "abc", "vc\\s_inv_hsk_17_0c.svag", 2), "voice/abc.wav",
                                [subtitles.Line(0.0, 2.2, "Espera.")])
        previous = {"movie\\data02.pss": {("¡No!", 1): ("-", "")}, "movie\\data09.pss": {("Viejo.", 0): ("Nuevo.", "")}}
        rows = subtitles.review_rows([movie, voice], previous)
        rows += subtitles.orphan_rows(previous, {(r["archivo"], r["automática"], r["n"]) for r in rows})
        self.assertEqual([(r["tipo"], r["audio"], r["segundo"], r["n"], r["automática"], r["corrección"]) for r in rows],
                         [("película", "peliculas/data02.wav", "0.8", 0, "¡No!", ""),
                          ("película", "peliculas/data02.wav", "2.9", 1, "¡No!", "-"),
                          ("voz", "voces/s_inv_hsk_17_0c.wav", "0.0", 0, "Espera.", ""),
                          ("", "", "", 0, "Viejo.", "Nuevo.")])

    def test_each_session_gets_what_was_first_heard_in_it_and_the_rest_waits(self) -> None:
        inventory = {"movies": [], "clips": [
            {"stage": 2, "str_file": "str\\str02.bin", "name": "vc\\s_inv_hsk_17_0c.svag", "kind": "voice",
             "sha1": "c" * 40, "jp_sector": 230},
            {"stage": 2, "str_file": "str\\str02.bin", "name": "vc\\s_inv_hsk_17_0j.svag", "kind": "voice",
             "sha1": "d" * 40, "jp_sector": 300},
            {"stage": 2, "str_file": "str\\str02.bin", "name": "vc\\s_inv_hsk_18_0j.svag", "kind": "voice",
             "sha1": "e" * 40, "jp_sector": 300}]}
        clips = subtitles.clip_keys(inventory, {(2, "vc\\s_inv_hsk_17_0")})
        lines = [subtitles.Line(0.0, 1.0, "a")]
        movie = subtitles.Entry(subtitles.Media("movie", "data02", "movie\\data02.pss", 0), "", lines)
        voice = subtitles.Entry(subtitles.Media("voice", "c" * 12, "vc\\s_inv_hsk_17_0c.svag", 2), "", lines)
        later = subtitles.Entry(subtitles.Media("movie", "data09", "movie\\data09.pss", 0), "", lines)
        first = Path(self.tmp.name) / "port-20261222-231500.log"
        second = Path(self.tmp.name) / "port-20261223-101000.log"
        first.write_text("subs: 1.00 s movie movie\\data02.pss starts (13 lines)\n"
                         "subs: 9.00 s clip str\\str02.bin sector 300 starts (1 lines)\n")
        second.write_text("subs: 1.00 s clip str\\str02.bin sector 230 starts (1 lines)\n")
        self.assertEqual(subtitles.sessions([first, second], [later, voice, movie], clips),
                         {"partidas/2026-12-22 23.15": [movie, voice], subtitles.PENDING: [later]})

    def test_both_variants_of_a_voice_take_the_text_of_the_close_one(self) -> None:
        inventory = {"movies": [], "clips": [
            {"stage": 1, "str_file": "str\\str01.bin", "name": "vc\\s_inv_kyo_48_0c.svag", "kind": "voice",
             "sha1": "a" * 40, "dubbed": True, "jp_sector": 10, "jp_sectors": 27, "jp_seconds": 2.0, "seconds": 2.0},
            {"stage": 1, "str_file": "str\\str01.bin", "name": "vc\\s_inv_kyo_48_0j.svag", "kind": "voice",
             "sha1": "b" * 40, "dubbed": True, "jp_sector": 20, "jp_sectors": 41, "jp_seconds": 3.0, "seconds": 3.0}]}
        texts = {"a" * 12: [subtitles.Line(0.0, 2.0, "Hola.")], "b" * 12: [subtitles.Line(0.0, 3.0, "Ola.")]}
        closed = {(1, "vc\\s_inv_kyo_48_0")}
        streams = subtitles.stream_entries(inventory, texts, closed)
        self.assertEqual(streams["str\\str01.bin"]["20"]["lines"], [{"start": 0.0, "end": 3.0, "text": "Hola."}])
        self.assertEqual(streams["str\\str01.bin"]["10"]["lines"][0]["text"], "Hola.")
        tsv = subtitles.to_tsv({"movies": {"movie\\data01.pss": [{"start": 6.14, "end": 8.0, "text": "¿Qué\tpasa?"}]},
                                "streams": streams})
        self.assertEqual(tsv.splitlines(), ["M\tmovie\\data01.pss\t6.14\t8.00\t¿Qué pasa?",
                                            "S\tstr\\str01.bin\t10\t27\t2.00\t0.00\t2.00\tHola.",
                                            "S\tstr\\str01.bin\t20\t41\t3.00\t0.00\t3.00\tHola."])
        silenced = subtitles.stream_entries(inventory, {"a" * 12: [], "b" * 12: [subtitles.Line(0.0, 3.0, "Ola.")]}, closed)
        self.assertEqual(silenced, {})

if __name__ == "__main__":
    unittest.main()
