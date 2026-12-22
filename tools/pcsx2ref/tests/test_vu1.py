import struct
import unittest

from pcsx2ref import vu1


def giftag(nloop: int, prim: int, regs: list[int], eop: int = 0) -> bytes:
    lo = (nloop | (eop << 15) | (1 << 46) | (prim << 47)
          | (len(regs) % 16) << 60)
    hi = 0
    for k, r in enumerate(regs):
        hi |= r << (4 * k)
    return struct.pack("<QQ", lo, hi)


def xyzf2(x: float, y: float, z: int, f: int = 0xFF, adc: int = 0) -> bytes:
    return struct.pack("<IIII", int((x + 2048) * 16), int((y + 2048) * 16),
                       z << 4, (f << 4) | (adc << 15))


def vf_bytes(values: list[tuple[float, float, float, float]]) -> bytes:
    return b"".join(struct.pack("<4f", *v) for v in values)


class PackedScanTest(unittest.TestCase):
    def vu_mem(self) -> bytes:
        mem = bytearray(vu1.VU1_MEM_SIZE)
        packet = (giftag(2, 0x07B, [2, 1, 4])
                  + bytes(16) + bytes(16) + xyzf2(10.5, -3.0, 0x1234)
                  + bytes(16) + bytes(16) + xyzf2(-7.0, 2.5, 0xFFFF15, adc=1))
        mem[646 * 16:646 * 16 + len(packet)] = packet
        return bytes(mem)

    def test_a_packed_tag_with_xyzf2_is_found(self):
        tags = vu1.packed_xyzf2_tags(self.vu_mem())

        self.assertEqual([(t.qw, t.nloop, t.prim, t.regs) for t in tags],
                         [(646, 2, 0x07B, (2, 1, 4))])

    def test_the_vertices_are_read_from_each_loop(self):
        tag = vu1.packed_xyzf2_tags(self.vu_mem())[0]

        verts = vu1.vertices(self.vu_mem(), tag)

        self.assertEqual(verts, [vu1.Vertex(10.5, -3.0, 0x1234, 0xFF, 0),
                                 vu1.Vertex(-7.0, 2.5, 0xFFFF15, 0xFF, 1)])

    def test_tags_without_xyzf2_or_with_a_bad_shape_are_ignored(self):
        mem = bytearray(vu1.VU1_MEM_SIZE)
        mem[0:16] = giftag(4, 0x07B, [2, 1])
        mem[160:176] = giftag(0, 0x07B, [2, 1, 4])

        self.assertEqual(vu1.packed_xyzf2_tags(bytes(mem)), [])

    def test_the_summary_gives_ranges_medians_and_adc(self):
        verts = [vu1.Vertex(-5.0, 1.0, 0x10, 0xFF, 1),
                 vu1.Vertex(3.0, 4.0, 0x30, 0xFF, 0),
                 vu1.Vertex(1.0, -2.0, 0x20, 0xFF, 1)]

        s = vu1.summary(verts)

        self.assertEqual(s, vu1.Summary(count=3, x=(-5.0, 1.0, 3.0),
                                        y=(-2.0, 1.0, 4.0),
                                        z=(0x10, 0x20, 0x30), adc=2))


class RegistersTest(unittest.TestCase):
    def test_pcsx2_vu1_registers_follow_the_vumicroregs_tag(self):
        vf = [(0.0, 0.0, 0.0, 1.0)] + [(float(i), 2.0, 3.0, 4.0)
                                       for i in range(1, 32)]
        vi = b"".join(struct.pack("<I12x", 100 + i) for i in range(32))
        blob = bytearray(4096)
        tag = 300
        blob[tag:tag + 11] = b"vuMicroRegs"
        start = tag + vu1.PCSX2_VU1_VF_FROM_TAG
        blob[start - 16:start] = struct.pack("<4f", 9.0, 8.0, 7.0, 6.0)
        blob[start:start + 512] = vf_bytes(vf)
        blob[start + 512:start + 1024] = vi

        regs = vu1.pcsx2_registers(bytes(blob))

        self.assertEqual(regs.vf[0], (0.0, 0.0, 0.0, 1.0))
        self.assertEqual(regs.vf[14], (14.0, 2.0, 3.0, 4.0))
        self.assertEqual(regs.vi[15], 115)
        self.assertEqual(regs.acc, (9.0, 8.0, 7.0, 6.0))

    def test_pcsx2_registers_without_vf0_are_rejected(self):
        blob = bytearray(4096)
        blob[10:21] = b"vuMicroRegs"

        with self.assertRaises(ValueError):
            vu1.pcsx2_registers(bytes(blob))

    def test_port_vu1_registers_come_from_the_struct_head(self):
        vf = [(0.0, 0.0, 0.0, 1.0)] + [(float(i), 0.5, 0.25, 1.0)
                                       for i in range(1, 32)]
        blob = (vf_bytes(vf) + struct.pack("<4f", 1.0, 2.0, 3.0, 4.0)
                + struct.pack("<16H", *range(200, 216)) + bytes(64))

        regs = vu1.port_registers(blob)

        self.assertEqual(regs.vf[23], (23.0, 0.5, 0.25, 1.0))
        self.assertEqual(regs.vi[8], 208)
        self.assertEqual(regs.acc, (1.0, 2.0, 3.0, 4.0))


if __name__ == "__main__":
    unittest.main()
