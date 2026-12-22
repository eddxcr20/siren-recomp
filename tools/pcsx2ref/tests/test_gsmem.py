import struct
import unittest
import zlib

from pcsx2ref import gsmem


class Psmct32AddressTest(unittest.TestCase):
    def test_the_first_pixels_follow_the_column_order(self):
        self.assertEqual(gsmem.psmct32_word(0, 0, 0, 1), 0)
        self.assertEqual(gsmem.psmct32_word(1, 0, 0, 1), 1)
        self.assertEqual(gsmem.psmct32_word(2, 0, 0, 1), 4)
        self.assertEqual(gsmem.psmct32_word(0, 1, 0, 1), 2)

    def test_blocks_follow_the_block_order(self):
        self.assertEqual(gsmem.psmct32_word(8, 0, 0, 1), 64)
        self.assertEqual(gsmem.psmct32_word(0, 8, 0, 1), 128)

    def test_the_next_page_starts_after_32_blocks(self):
        self.assertEqual(gsmem.psmct32_word(64, 0, 0, 2), 32 * 64)
        self.assertEqual(gsmem.psmct32_word(0, 32, 0, 2), 2 * 32 * 64)

    def test_the_base_pointer_counts_blocks(self):
        self.assertEqual(gsmem.psmct32_word(0, 0, 0x80 * 32, 8), 0x80 * 32 * 64)


class DecodeTest(unittest.TestCase):
    def test_a_frame_buffer_is_read_through_the_swizzle(self):
        vram = bytearray(gsmem.VRAM_SIZE)
        fbp, fbw = 0x80, 8
        for (x, y), rgb in {(0, 0): 0x112233, (2, 0): 0x445566,
                            (9, 1): 0x778899}.items():
            word = gsmem.psmct32_word(x, y, fbp * 32, fbw)
            struct.pack_into("<I", vram, word * 4, 0xFF000000 | rgb)

        pixels = gsmem.decode_psmct32(bytes(vram), fbp, fbw, 16, 2)

        def at(x, y):
            o = (y * 16 + x) * 3
            return pixels[o:o + 3]
        self.assertEqual(at(0, 0), bytes([0x33, 0x22, 0x11]))
        self.assertEqual(at(2, 0), bytes([0x66, 0x55, 0x44]))
        self.assertEqual(at(9, 1), bytes([0x99, 0x88, 0x77]))
        self.assertEqual(at(1, 0), bytes(3))


class GsBinTest(unittest.TestCase):
    def test_the_vram_starts_after_the_register_header(self):
        vram = bytes([7]) * gsmem.VRAM_SIZE
        gs_bin = bytes(gsmem.GS_BIN_VRAM_OFFSET) + vram + bytes(76)

        self.assertEqual(gsmem.vram_from_gs_bin(gs_bin), vram)

    def test_a_short_gs_bin_is_rejected(self):
        with self.assertRaises(ValueError):
            gsmem.vram_from_gs_bin(bytes(1024))


class PngTest(unittest.TestCase):
    def test_the_png_carries_the_size_and_the_rows(self):
        rgb = bytes([1, 2, 3, 4, 5, 6])

        data = gsmem.png(rgb, 2, 1)

        self.assertEqual(data[:8], b"\x89PNG\r\n\x1a\n")
        width, height, depth, kind = struct.unpack(">IIBB", data[16:26])
        self.assertEqual((width, height, depth, kind), (2, 1, 8, 2))
        idat = data.index(b"IDAT")
        size = struct.unpack(">I", data[idat - 4:idat])[0]
        self.assertEqual(zlib.decompress(data[idat + 4:idat + 4 + size]),
                         b"\x00" + rgb)
        self.assertTrue(data.endswith(b"IEND\xaeB`\x82"))


if __name__ == "__main__":
    unittest.main()
