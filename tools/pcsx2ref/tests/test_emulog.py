import unittest

from pcsx2ref import emulog

LOG = """\
[    0.5883] isoFile open ok: /isos/es/Forbidden Siren (Spain).iso
[    2.1050] CDRead: Reading Sector 0015000 (015 Blocks of Size 2048) at Speed=24x(CAV) Spindle=1
[    2.2001] (SYSTEM.CNF) Detected PS2 Disc = cdrom0:\\SCES_523.30;1
[    3.4000] CDRead: Reading Sector 0820155 (193 Blocks of Size 2048) at Speed=24x(CAV) Spindle=1
CDRead: Reading Sector 0821289 (081 Blocks of Size 2048) at Speed=24x(CAV) Spindle=1
"""


class CdReadsTest(unittest.TestCase):
    def test_each_verbose_read_yields_time_lba_and_sector_count(self):
        reads = emulog.cd_reads(LOG)

        self.assertEqual(reads, [
            emulog.CdRead(2.105, 15000, 15),
            emulog.CdRead(3.4, 820155, 193),
            emulog.CdRead(None, 821289, 81),
        ])

    def test_dvd_reads_of_2064_byte_blocks_count_too(self):
        line = ("[   24.0540] DvdRead: Reading Sector 0704064 (016 Blocks of "
                "Size 2064) at Speed=2x(CLV) SpindleCtrl=2")

        self.assertEqual(emulog.cd_reads(line),
                         [emulog.CdRead(24.054, 704064, 16)])

    def test_a_log_without_verbose_reads_yields_nothing(self):
        self.assertEqual(emulog.cd_reads("[ 0.1] Opening GS...\n"), [])


if __name__ == "__main__":
    unittest.main()
