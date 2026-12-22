import os
import tempfile
import unittest
import zipfile
from unittest import mock

from pcsx2ref import trace


class SpecTest(unittest.TestCase):
    def test_a_watch_is_an_address_with_an_optional_width(self):
        self.assertEqual(trace.parse_watch("0x2CD804"), trace.Watch(0x2CD804, 4))
        self.assertEqual(trace.parse_watch("0x3D99C0:2"), trace.Watch(0x3D99C0, 2))

    def test_an_until_condition_is_address_equals_value(self):
        self.assertEqual(trace.parse_until("0x2CD804=0x18CA70"),
                         (0x2CD804, 0x18CA70))


class RecorderTest(unittest.TestCase):
    def test_only_changes_are_recorded_starting_with_the_first_sample(self):
        watches = [trace.Watch(0x2CD804, 4), trace.Watch(0x3D99C0, 2)]
        recorder = trace.Recorder(watches)

        recorder.sample(0.10, [0, 0])
        recorder.sample(0.11, [0, 0])
        recorder.sample(0.50, [0x1D85E0, 0])
        recorder.sample(0.90, [0x1D85E0, 0xA])

        self.assertEqual(recorder.transitions, [
            {"t": 0.10, "addr": "0x2CD804", "value": "0x0"},
            {"t": 0.10, "addr": "0x3D99C0", "value": "0x0"},
            {"t": 0.50, "addr": "0x2CD804", "value": "0x1D85E0"},
            {"t": 0.90, "addr": "0x3D99C0", "value": "0xA"},
        ])

    def test_values_are_masked_to_the_watch_width(self):
        recorder = trace.Recorder([trace.Watch(0x3D99C0, 2)])

        recorder.sample(0.0, [0xFFFF0014])

        self.assertEqual(recorder.transitions[0]["value"], "0x14")


class SavestateTest(unittest.TestCase):
    def test_the_ee_ram_and_the_displayed_frame_leave_the_savestate(self):
        with tempfile.TemporaryDirectory() as tmp:
            p2s = os.path.join(tmp, "SCES-52330.01.p2s")
            with zipfile.ZipFile(p2s, "w") as z:
                z.writestr("eeMemory.bin", b"\x01\x02\x03\x04")
                z.writestr("Screenshot.png", b"\x89PNG frame")
                z.writestr("GS.bin", b"vram")

            files = trace.extract_savestate(p2s, tmp)

            self.assertEqual(files, {"ram": os.path.join(tmp, "ram.bin"),
                                     "screen": os.path.join(tmp, "screen.png")})
            with open(files["ram"], "rb") as fp:
                self.assertEqual(fp.read(), b"\x01\x02\x03\x04")
            with open(files["screen"], "rb") as fp:
                self.assertEqual(fp.read(), b"\x89PNG frame")


class LaunchTest(unittest.TestCase):
    def test_a_trace_boots_the_iso_hidden_and_without_a_state(self):
        line = trace.command_line("/w/cfg", "/isos/Siren (Spain).iso", "/w/p.pid")
        self.assertIn("XDG_CONFIG_HOME=/w/cfg pcsx2-qt -nogui -batch -fastboot", line)
        self.assertTrue(line.endswith("-- '/isos/Siren (Spain).iso'"))
        self.assertNotIn("-statefile", line)

    def test_a_state_is_loaded_with_statefile(self):
        line = trace.command_line("/w/cfg", "/i.iso", "/w/p.pid",
                                  state="/w/states/SCES-52330 (A).02.p2s")
        self.assertIn("-statefile '/w/states/SCES-52330 (A).02.p2s' -- /i.iso", line)

    def test_a_recorded_trace_sends_sdl_audio_to_a_file_not_to_a_device(self):
        line = trace.command_line("/w/cfg", "/i.iso", "/w/p.pid",
                                  audio="/out/pcsx2 audio.pcm")
        self.assertIn("SDL_AUDIO_DRIVER=disk "
                      "SDL_AUDIO_DISK_OUTPUT_FILE='/out/pcsx2 audio.pcm' "
                      "XDG_CONFIG_HOME=/w/cfg pcsx2-qt", line)
        self.assertNotIn("SDL_AUDIO",
                         trace.command_line("/w/cfg", "/i.iso", "/w/p.pid"))

    def test_without_hyprland_pcsx2_is_started_directly(self):
        started = []
        with tempfile.TemporaryDirectory() as tmp:
            pidfile = os.path.join(tmp, "p.pid")

            def popen(args, **kwargs):
                started.append((args, kwargs.get("start_new_session")))
                with open(pidfile, "w") as fp:
                    fp.write("4242\n")

            with mock.patch.object(trace, "hyprland_available", lambda: False), \
                 mock.patch.object(trace.subprocess, "Popen", popen), \
                 mock.patch.object(trace.subprocess, "run",
                                   lambda *a, **k: self.fail("hyprctl was called")):
                pid = trace.launch("/w/cfg", "/i.iso", pidfile)

        self.assertEqual(pid, 4242)
        self.assertEqual(started[0][0][:2], ["sh", "-c"])
        self.assertIn("pcsx2-qt -nogui", started[0][0][2])
        self.assertTrue(started[0][1])

    def test_with_hyprland_pcsx2_is_started_by_hyprctl(self):
        dispatched = []
        with tempfile.TemporaryDirectory() as tmp:
            pidfile = os.path.join(tmp, "p.pid")

            def run(args, **kwargs):
                dispatched.append(args)
                with open(pidfile, "w") as fp:
                    fp.write("77\n")

            with mock.patch.object(trace, "hyprland_available", lambda: True), \
                 mock.patch.object(trace, "hyprland_env", lambda: {}), \
                 mock.patch.object(trace.subprocess, "run", run):
                pid = trace.launch("/w/cfg", "/i.iso", pidfile)

        self.assertEqual(pid, 77)
        self.assertEqual(dispatched[0][:2], ["hyprctl", "dispatch"])

    def test_hyprland_is_available_only_with_its_instance_and_hyprctl(self):
        with mock.patch.dict(trace.os.environ, {"HYPRLAND_INSTANCE_SIGNATURE": "x"}), \
             mock.patch.object(trace.shutil, "which", lambda name: "/usr/bin/" + name):
            self.assertTrue(trace.hyprland_available())
        with mock.patch.dict(trace.os.environ, {"HYPRLAND_INSTANCE_SIGNATURE": "x"}), \
             mock.patch.object(trace.shutil, "which", lambda name: None):
            self.assertFalse(trace.hyprland_available())
        with tempfile.TemporaryDirectory() as tmp, \
             mock.patch.dict(trace.os.environ, {"XDG_RUNTIME_DIR": tmp}, clear=True), \
             mock.patch.object(trace.shutil, "which", lambda name: "/usr/bin/" + name):
            self.assertFalse(trace.hyprland_available())

    def test_a_trace_runs_in_the_silent_workspace_and_play_in_the_current_one(self):
        self.assertEqual(trace.dispatch_expr("cmd", trace.WORKSPACE),
                         'hl.dsp.exec_cmd([==[cmd]==], '
                         '{ workspace = "special:pcsx2ref silent" })')
        self.assertEqual(trace.dispatch_expr("cmd", None),
                         "hl.dsp.exec_cmd([==[cmd]==])")


class AudioRouteTest(unittest.TestCase):
    def test_the_stream_of_a_process_is_found_by_its_pid(self):
        streams = [{"index": 239, "client": 238, "properties": {"application.name": "Spotify"}},
                   {"index": 2241, "client": 2240,
                    "properties": {"application.process.id": "900934"}}]

        self.assertEqual(trace.sink_input_of(streams, [], 900934), 2241)
        self.assertIsNone(trace.sink_input_of(streams, [], 7))

    def test_a_native_pipewire_stream_is_found_by_the_pid_of_its_client(self):
        streams = [{"index": 2241, "client": "2240",
                    "properties": {"application.process.id": "900934"}},
                   {"index": 2545, "client": "2544",
                    "properties": {"application.name": "pcsx2-qt"}}]
        clients = [{"index": 2240, "properties": {"application.process.id": "900934"}},
                   {"index": 2544, "properties": {"application.process.id": "923122"}}]

        self.assertEqual(trace.sink_input_of(streams, clients, 923122), 2545)

    def test_play_opens_pcsx2_with_sound_and_moves_it_to_the_given_sink(self):
        calls = []
        with mock.patch.object(trace, "prepare_config",
                               lambda workdir, renderer, audio=False:
                               calls.append(("config", renderer, audio)) or "/w/cfg"), \
             mock.patch.object(trace, "launch", lambda *a, **k: 4242), \
             mock.patch.object(trace, "route_audio",
                               lambda pid, sink: calls.append(("route", pid, sink))), \
             mock.patch.object(trace, "collect_states", lambda cfg, dest: []), \
             mock.patch.object(trace.os.path, "exists", lambda path: False):
            trace.play("/i.iso", "/w", "6", sink="game_sink")

        self.assertEqual(calls, [("config", "user", True), ("route", 4242, "game_sink")])

    def test_play_without_a_sink_leaves_the_stream_where_pipewire_puts_it(self):
        routed = []
        with mock.patch.object(trace, "prepare_config", lambda *a, **k: "/w/cfg"), \
             mock.patch.object(trace, "launch", lambda *a, **k: 4242), \
             mock.patch.object(trace, "route_audio", lambda *a: routed.append(a)), \
             mock.patch.object(trace, "collect_states", lambda cfg, dest: []), \
             mock.patch.object(trace.os.path, "exists", lambda path: False):
            trace.play("/i.iso", "/w")

        self.assertEqual(routed, [])


class CollectStatesTest(unittest.TestCase):
    def test_the_states_saved_by_hand_leave_the_disposable_config(self):
        with tempfile.TemporaryDirectory() as tmp:
            sstates = os.path.join(tmp, "cfg", "PCSX2", "sstates")
            os.makedirs(sstates)
            for name in ("SCES-52330 (A).01.p2s", "SCES-52330 (A).02.p2s",
                         "notes.txt"):
                with open(os.path.join(sstates, name), "wb") as fp:
                    fp.write(name.encode())
            dest = os.path.join(tmp, "states")

            saved = trace.collect_states(os.path.join(tmp, "cfg"), dest)

            self.assertEqual(saved, [os.path.join(dest, "SCES-52330 (A).01.p2s"),
                                     os.path.join(dest, "SCES-52330 (A).02.p2s")])
            with open(saved[1], "rb") as fp:
                self.assertEqual(fp.read(), b"SCES-52330 (A).02.p2s")


if __name__ == "__main__":
    unittest.main()
