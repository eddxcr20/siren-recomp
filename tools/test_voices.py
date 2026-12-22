import argparse
import struct
import unittest
from array import array

import voices


class VoicesTest(unittest.TestCase):
    def test_clip_kind_separates_demos_voices_and_music(self) -> None:
        self.assertEqual(voices.clip_kind("bgm\\s01d02.int"), voices.DEMO)
        self.assertEqual(voices.clip_kind("vc\\s_inv_tts_02_0c.svag"), voices.VOICE)
        self.assertEqual(voices.clip_kind("bgm\\M_L1_01.int"), voices.MUSIC)

    def test_adpcm_seconds_counts_28_samples_per_frame_and_channel(self) -> None:
        self.assertAlmostEqual(voices.adpcm_seconds(bytes(16 * 48000), 1, 28 * 1000), 48.0)
        self.assertAlmostEqual(voices.adpcm_seconds(bytes(16 * 48000), 2, 28 * 1000), 24.0)

    def test_mono_pcm_averages_both_channels(self) -> None:
        pcm = voices.mono_pcm([100, -100, 32767], [300, -300, 32767])
        self.assertEqual(array("h", pcm).tolist(), [200, -200, 32767])
        self.assertEqual(voices.mono_pcm([5, 6], None), struct.pack("<2h", 5, 6))

    def test_transcribe_command_runs_offline_and_lists_every_file(self) -> None:
        args = argparse.Namespace(audio="/tmp/a", models="/tmp/m", model="m.bin", vad_model="v.bin",
                                  image="img", language="es", threads=4, dtw="large.v3.turbo",
                                  vad_threshold=0.3, vad_min_silence_ms=300, vad_pad_ms=200, vad_min_speech_ms=100)
        command = voices.transcribe_command(args, ["voice/x.wav", "movie/y.wav"])
        self.assertIn("none", command[command.index("--network") + 1])
        self.assertEqual(command[command.index("-l") + 1], "es")
        self.assertEqual([command[i + 1] for i, a in enumerate(command) if a == "-f"],
                         ["/audio/voice/x.wav", "/audio/movie/y.wav"])
        self.assertIn("/models/v.bin", command)
        self.assertEqual(command[command.index("-vt") + 1], "0.3")
        self.assertEqual(command[command.index("-dtw") + 1], "large.v3.turbo")
        self.assertIn("-nfa", command)

    def test_speech_segments_come_in_centiseconds(self) -> None:
        text = "Detected 2 speech segments:\nSpeech segment 0: start = 2317.00, end = 2377.00\n" \
               "Speech segment 1: start = 2983.00, end = 3030.00\n"
        self.assertEqual(voices.parse_segments(text), [[23.17, 23.77], [29.83, 30.3]])


if __name__ == "__main__":
    unittest.main()
