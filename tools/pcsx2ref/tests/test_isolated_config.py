import unittest

from pcsx2ref import config

USER_INI = """\
[UI]
ConfirmShutdown = true

[Folders]
Bios = bios
Savestates = sstates

[EmuCore]
CdvdVerboseReads = false
EnablePINE = false
PINESlot = 28011
SavestateCompressionType = 2

[EmuCore/GS]
Renderer = 14

[SPU2/Output]
Backend = Cubeb

[Achievements]
Enabled = true
Username = someone
Token = secret

[GameList]
RecursivePaths = /games/a
RecursivePaths = /games/b

[Filenames]
BIOS = SCPH-70004_BIOS_V12_PAL_200.BIN
"""


class IsolatedConfigTest(unittest.TestCase):
    def setUp(self):
        self.ini = config.isolated_ini(USER_INI, "/home/u/.config/PCSX2/bios")
        self.sections = config.parse_ini(self.ini)

    def value(self, section: str, key: str) -> str:
        return dict(self.sections[section])[key]

    def test_pine_and_verbose_cd_reads_are_enabled(self):
        self.assertEqual(self.value("EmuCore", "EnablePINE"), "true")
        self.assertEqual(self.value("EmuCore", "PINESlot"), "28011")
        self.assertEqual(self.value("EmuCore", "CdvdVerboseReads"), "true")

    def test_the_bios_comes_from_the_user_folder_with_the_same_file(self):
        self.assertEqual(self.value("Folders", "Bios"),
                         "/home/u/.config/PCSX2/bios")
        self.assertEqual(self.value("Filenames", "BIOS"),
                         "SCPH-70004_BIOS_V12_PAL_200.BIN")

    def test_no_rendering_no_audio_and_plain_savestates(self):
        self.assertEqual(self.value("EmuCore/GS", "Renderer"), "11")
        self.assertEqual(self.value("SPU2/Output", "Backend"), "Null")
        self.assertEqual(self.value("EmuCore", "SavestateCompressionType"), "0")
        self.assertEqual(self.value("UI", "ConfirmShutdown"), "false")

    def test_a_recorded_trace_plays_through_sdl_and_nothing_else_changes(self):
        ini = config.isolated_ini(USER_INI, "/home/u/.config/PCSX2/bios",
                                  audio=True)
        sections = config.parse_ini(ini)
        self.assertEqual(dict(sections["SPU2/Output"])["Backend"], "SDL")
        self.assertEqual(dict(sections["EmuCore/GS"])["Renderer"], "11")
        self.assertEqual(dict(sections["EmuCore"])["EnablePINE"], "true")

    def test_vu1_runs_on_the_emulation_thread_so_savestates_are_stable(self):
        self.assertEqual(self.value("EmuCore/Speedhacks", "vuThread"), "false")

    def test_account_and_game_list_are_left_out(self):
        self.assertEqual(self.sections["Achievements"], [("Enabled", "false")])
        self.assertNotIn("GameList", self.sections)
        self.assertNotIn("secret", self.ini)


    def test_the_software_renderer_draws_the_frames_a_snapshot_shows(self):
        ini = config.isolated_ini(USER_INI, "/home/u/.config/PCSX2/bios",
                                  renderer="sw")
        sections = config.parse_ini(ini)
        self.assertEqual(dict(sections["EmuCore/GS"])["Renderer"], "13")

    def test_playing_by_hand_keeps_the_users_renderer(self):
        ini = config.isolated_ini(USER_INI, "/home/u/.config/PCSX2/bios",
                                  renderer="user")
        sections = config.parse_ini(ini)
        self.assertEqual(dict(sections["EmuCore/GS"])["Renderer"], "14")

    def test_an_unknown_renderer_is_refused(self):
        with self.assertRaises(KeyError):
            config.isolated_ini(USER_INI, "/bios", renderer="vulkan")


if __name__ == "__main__":
    unittest.main()
