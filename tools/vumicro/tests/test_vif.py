import unittest

from vumicro import vif
from vumicro.tests.support import UPPER_NOP, dma_tag, mpg, pairs, vif as words

FLUSHA = 0x13000000
BASE = 0x03000114
OFFSET = 0x020000A5
NOP = 0x00000000
STMASK = 0x20000000
STROW = 0x30000000
UNPACK_V4_32 = 0x6C010000
DIRECT = 0x50000001


def code(count: int, seed: int = 0) -> bytes:
    return pairs(*[(seed + k, UPPER_NOP) for k in range(count)])


class DmaPacketTest(unittest.TestCase):
    def test_a_ret_packet_carries_the_tag_upper_half_and_its_qwc(self):
        body = bytes(range(16))
        blob = dma_tag(6, 1, words(FLUSHA, BASE)) + body + b"\xEE" * 16

        self.assertEqual(vif.dma_packet(blob), words(FLUSHA, BASE) + body)

    def test_an_end_packet_is_read_the_same_way(self):
        blob = dma_tag(7, 0, words(FLUSHA, NOP))

        self.assertEqual(vif.dma_packet(blob), words(FLUSHA, NOP))

    def test_the_packet_size_counts_the_tag_and_the_quadwords(self):
        self.assertEqual(vif.packet_size(dma_tag(6, 0x2D3)), 16 + 0x2D3 * 16)

    def test_chained_tags_are_refused(self):
        with self.assertRaisesRegex(ValueError, "etiqueta DMA 1"):
            vif.dma_packet(dma_tag(1, 0))


class MpgTest(unittest.TestCase):
    def test_mpgs_are_collected_with_their_byte_address(self):
        first, second = code(2, 1), code(1, 9)
        stream = (words(FLUSHA, BASE, OFFSET) + mpg(0, first)
                  + words(NOP) + mpg(2, second))

        self.assertEqual(vif.mpgs(stream),
                         [vif.Mpg(0, first), vif.Mpg(16, second)])

    def test_a_count_of_zero_means_256_pairs(self):
        full = code(256)

        self.assertEqual(vif.mpgs(words(NOP) + mpg(0x100, full)),
                         [vif.Mpg(0x800, full)])

    def test_stmask_and_strow_skip_their_operands(self):
        stream = (words(STMASK, 0xFFFFFFFF, STROW, 1, 2, 3, 0x4A000000, NOP)
                  + mpg(4, code(1)))

        self.assertEqual(vif.mpgs(stream), [vif.Mpg(32, code(1))])

    def test_unsupported_codes_are_refused(self):
        for command in (UNPACK_V4_32, DIRECT):
            with self.subTest(hex(command)):
                with self.assertRaisesRegex(ValueError,
                                            f"código VIF 0x{command >> 24:02X}"):
                    vif.mpgs(words(FLUSHA, command, 0, 0, 0, 0))

    def test_the_interrupt_bit_does_not_change_the_code(self):
        stream = words(0x80000000 | FLUSHA, NOP, NOP) + mpg(0, code(1))

        self.assertEqual(vif.mpgs(stream), [vif.Mpg(0, code(1))])


class MicrocodeTest(unittest.TestCase):
    def test_the_image_places_each_mpg_and_ends_at_the_last_one(self):
        image = vif.microcode([vif.Mpg(16, code(1, 7)), vif.Mpg(0, code(1, 3))])

        self.assertEqual(image, code(1, 3) + bytes(8) + code(1, 7))

    def test_an_mpg_past_the_vu1_micro_memory_is_refused(self):
        with self.assertRaisesRegex(ValueError, "micro-memoria"):
            vif.microcode([vif.Mpg(vif.VU1_MICRO_SIZE - 8, code(2))])


if __name__ == "__main__":
    unittest.main()
