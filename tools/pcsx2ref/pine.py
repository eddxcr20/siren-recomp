import os
import socket
import struct

READ8, READ16, READ32, READ64 = 0, 1, 2, 3
VERSION = 8
SAVE_STATE = 9
STATUS = 15

RUNNING, PAUSED, SHUTDOWN = 0, 1, 2
DEFAULT_SLOT = 28011
MAX_REQUEST = 650000
MAX_REPLY = 450000

READ_FORMAT = {READ8: "<B", READ16: "<H", READ32: "<I", READ64: "<Q"}
WIDTH_OPCODE = {1: READ8, 2: READ16, 4: READ32, 8: READ64}


class PineError(Exception):
    pass


def socket_path(slot: int = DEFAULT_SLOT, runtime_dir: str | None = None) -> str:
    base = runtime_dir or os.environ.get("XDG_RUNTIME_DIR") or "/tmp"
    name = "pcsx2.sock" if slot == DEFAULT_SLOT else f"pcsx2.sock.{slot}"
    return os.path.join(base, name)


def frame(body: bytes) -> bytes:
    return struct.pack("<I", 4 + len(body)) + body


def encode_reads(opcode: int, addrs: list[int]) -> bytes:
    return frame(b"".join(struct.pack("<BI", opcode, a) for a in addrs))


def payload(reply: bytes) -> bytes:
    if len(reply) < 5 or reply[4] != 0:
        raise PineError("PCSX2 rechazó la petición (¿VM sin arrancar o "
                        "dirección no mapeada?)")
    return reply[5:]


def decode_reads(opcode: int, count: int, reply: bytes) -> list[int]:
    fmt = READ_FORMAT[opcode]
    data = payload(reply)
    width = struct.calcsize(fmt)
    return [struct.unpack_from(fmt, data, i * width)[0] for i in range(count)]


class Pine:
    def __init__(self, path: str, timeout: float = 5.0,
                 max_reply: int = MAX_REPLY):
        self.max_reply = max_reply
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.settimeout(timeout)
        self.sock.connect(path)

    def close(self):
        self.sock.close()

    def transact(self, request: bytes) -> bytes:
        self.sock.sendall(request)
        head = self.recv_exact(4)
        size = struct.unpack("<I", head)[0]
        return head + self.recv_exact(size - 4)

    def recv_exact(self, size: int) -> bytes:
        data = bytearray()
        while len(data) < size:
            chunk = self.sock.recv(size - len(data))
            if not chunk:
                raise PineError("PCSX2 cerró el socket")
            data += chunk
        return bytes(data)

    def read_many(self, addrs: list[int], width: int = 4) -> list[int]:
        opcode = WIDTH_OPCODE[width]
        per_batch = max(1, min((self.max_reply - 5) // width,
                               (MAX_REQUEST - 4) // 5))
        values: list[int] = []
        for start in range(0, len(addrs), per_batch):
            batch = addrs[start:start + per_batch]
            reply = self.transact(encode_reads(opcode, batch))
            values += decode_reads(opcode, len(batch), reply)
        return values

    def read32(self, addr: int) -> int:
        return self.read_many([addr])[0]

    def read_block(self, addr: int, size: int) -> bytes:
        first = addr & ~7
        last = (addr + size + 7) & ~7
        words = self.read_many(list(range(first, last, 8)), width=8)
        data = b"".join(struct.pack("<Q", w) for w in words)
        return data[addr - first:addr - first + size]

    def status(self) -> int:
        return struct.unpack("<I", payload(self.transact(frame(bytes([STATUS])))))[0]

    def version(self) -> str:
        data = payload(self.transact(frame(bytes([VERSION]))))
        size = struct.unpack_from("<I", data)[0]
        return data[4:4 + size].rstrip(b"\x00").decode()

    def save_state(self, slot: int):
        payload(self.transact(frame(bytes([SAVE_STATE, slot]))))
