import struct
import zipfile

PORT_MAGIC = b"PS2SNAP1"
CHUNK_HEAD = 24


def port_chunks(path: str) -> dict[str, bytes]:
    with open(path, "rb") as fp:
        data = fp.read()
    if data[:8] != PORT_MAGIC:
        raise ValueError(f"{path} no es un volcado del port (--dump-state o snap)")
    chunks: dict[str, bytes] = {}
    off = 8
    while off + CHUNK_HEAD <= len(data):
        tag = data[off:off + 16].rstrip(b"\x00").decode()
        size = struct.unpack_from("<Q", data, off + 16)[0]
        chunks[tag] = data[off + CHUNK_HEAD:off + CHUNK_HEAD + size]
        off += CHUNK_HEAD + size
    return chunks


def is_savestate(path: str) -> bool:
    return zipfile.is_zipfile(path)


def savestate_member(path: str, name: str) -> bytes:
    with zipfile.ZipFile(path) as z:
        return z.read(name)
