import struct
import wave

COEFS = [(0, 0), (60, 0), (115, -52), (98, -55), (122, -60)]


def decode_mono(data: bytes, state: list[int] | None = None) -> list[int]:
    s1, s2 = state if state else (0, 0)
    out: list[int] = []
    for pos in range(0, len(data) - 15, 16):
        shift = data[pos] & 0x0F
        predictor = min((data[pos] >> 4) & 0x0F, 4)
        c1, c2 = COEFS[predictor]
        for byte in data[pos + 2:pos + 16]:
            for nib in (byte & 0x0F, byte >> 4):
                value = nib - 16 if nib >= 8 else nib
                sample = (value << 12) >> shift
                sample += (s1 * c1 + s2 * c2 + 32) >> 6
                sample = max(-32768, min(32767, sample))
                s2, s1 = s1, sample
                out.append(sample)
    if state is not None:
        state[0], state[1] = s1, s2
    return out


def decode_interleaved(data: bytes, channels: int, interleave: int) -> list[list[int]]:
    states = [[0, 0] for _ in range(channels)]
    chans: list[list[int]] = [[] for _ in range(channels)]
    block = channels * interleave
    for base in range(0, len(data) - block + 1, block):
        for ch in range(channels):
            start = base + ch * interleave
            chans[ch].extend(decode_mono(data[start:start + interleave], states[ch]))
    return chans


def write_wav(path: str, chans: list[list[int]], rate: int) -> None:
    length = min(len(c) for c in chans)
    frames = bytearray()
    for i in range(length):
        for c in chans:
            frames += struct.pack("<h", c[i])
    with wave.open(path, "wb") as w:
        w.setnchannels(len(chans))
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(bytes(frames))
