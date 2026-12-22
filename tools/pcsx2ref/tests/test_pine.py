import os
import socket
import struct
import tempfile
import threading
import unittest

from pcsx2ref import pine


class FakePcsx2:
    def __init__(self, path: str, memory: dict[int, int], status: int = 0):
        self.memory = memory
        self.status = status
        self.saved: list[int] = []
        self.requests: list[bytes] = []
        self.server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.server.bind(path)
        self.server.listen(1)
        self.thread = threading.Thread(target=self.serve, daemon=True)
        self.thread.start()

    def close(self):
        self.server.close()

    def serve(self):
        conn, _ = self.server.accept()
        with conn:
            while True:
                head = self.recv_exact(conn, 4)
                if not head:
                    return
                size = struct.unpack("<I", head)[0]
                body = self.recv_exact(conn, size - 4)
                self.requests.append(head + body)
                conn.sendall(self.answer(body))

    @staticmethod
    def recv_exact(conn: socket.socket, size: int) -> bytes:
        data = b""
        while len(data) < size:
            chunk = conn.recv(size - len(data))
            if not chunk:
                return b""
            data += chunk
        return data

    def answer(self, body: bytes) -> bytes:
        out = b""
        pos = 0
        widths = {0: "<B", 1: "<H", 2: "<I", 3: "<Q"}
        while pos < len(body):
            op = body[pos]
            pos += 1
            if op in widths:
                addr = struct.unpack_from("<I", body, pos)[0]
                pos += 4
                if addr not in self.memory:
                    return struct.pack("<IB", 5, 0xFF)
                out += struct.pack(widths[op], self.memory[addr])
            elif op == 8:
                text = b"PCSX2 v2.9.181\x00"
                out += struct.pack("<I", len(text)) + text
            elif op == 9:
                self.saved.append(body[pos])
                pos += 1
            elif op == 15:
                out += struct.pack("<I", self.status)
        return struct.pack("<IB", 5 + len(out), 0) + out


class PineCodecTest(unittest.TestCase):
    def test_a_read32_request_is_size_opcode_and_address(self):
        request = pine.encode_reads(pine.READ32, [0x2CD804])

        self.assertEqual(request, bytes.fromhex("09000000" "02" "04D82C00"))

    def test_a_batch_reply_decodes_into_one_value_per_address(self):
        reply = struct.pack("<IBII", 13, 0, 0x18CA70, 7)

        values = pine.decode_reads(pine.READ32, 2, reply)

        self.assertEqual(values, [0x18CA70, 7])

    def test_a_failed_reply_raises(self):
        reply = struct.pack("<IB", 5, 0xFF)

        with self.assertRaises(pine.PineError):
            pine.decode_reads(pine.READ32, 1, reply)

    def test_the_default_slot_uses_the_plain_socket_name(self):
        self.assertEqual(pine.socket_path(28011, "/run/user/1000"),
                         "/run/user/1000/pcsx2.sock")
        self.assertEqual(pine.socket_path(28012, "/run/user/1000"),
                         "/run/user/1000/pcsx2.sock.28012")


class PineClientTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.path = os.path.join(self.tmp.name, "pcsx2.sock")

    def tearDown(self):
        self.tmp.cleanup()

    def connect(self, memory: dict[int, int], status: int = 0,
                max_reply: int = pine.MAX_REPLY) -> tuple[FakePcsx2, pine.Pine]:
        fake = FakePcsx2(self.path, memory, status)
        self.addCleanup(fake.close)
        client = pine.Pine(self.path, max_reply=max_reply)
        self.addCleanup(client.close)
        return fake, client

    def test_read_many_returns_the_guest_words_in_order(self):
        _, client = self.connect({0x2CD804: 0x18CA70, 0x3D99C0: 0x14})

        self.assertEqual(client.read_many([0x2CD804, 0x3D99C0]),
                         [0x18CA70, 0x14])

    def test_read_many_splits_batches_that_exceed_the_reply_limit(self):
        memory = {0x100000 + 4 * i: i for i in range(10)}
        fake, client = self.connect(memory, max_reply=5 + 3 * 4)

        values = client.read_many(sorted(memory))

        self.assertEqual(values, list(range(10)))
        self.assertEqual(len(fake.requests), 4)

    def test_read_block_returns_little_endian_bytes_from_64_bit_reads(self):
        memory = {0x2CD800: 0x0018CA70_0018C0F0, 0x2CD808: 0x1122334455667788}
        _, client = self.connect(memory)

        block = client.read_block(0x2CD804, 8)

        self.assertEqual(block, bytes.fromhex("70ca180088776655"))

    def test_status_version_and_save_state(self):
        fake, client = self.connect({}, status=1)

        self.assertEqual(client.status(), pine.PAUSED)
        self.assertEqual(client.version(), "PCSX2 v2.9.181")
        client.save_state(3)
        client.status()
        self.assertEqual(fake.saved, [3])


if __name__ == "__main__":
    unittest.main()
