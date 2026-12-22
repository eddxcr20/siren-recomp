import argparse
import struct
import sys
import wave
from dataclasses import dataclass

AUDIO_SUBSTREAM = 0xA0
PREFIX = 4


@dataclass
class AudioPacket:
    offset: int
    length: int


@dataclass
class AudioInfo:
    codec: int
    rate: int
    channels: int
    interleave: int
    body_size: int
    packets: list[AudioPacket]

    @property
    def seconds(self) -> float:
        return self.body_size / (self.rate * self.channels * 2) if self.codec == 1 else 0.0


def audio_packets(data: bytes) -> list[AudioPacket]:
    out: list[AudioPacket] = []
    i = 0
    end = len(data) - 6
    while i < end:
        if data[i:i + 3] != b"\x00\x00\x01":
            i += 1
            continue
        sid = data[i + 3]
        if sid == 0xBA:
            i += 14 + (data[i + 13] & 7)
            continue
        if sid == 0xB9:
            i += 4
            continue
        length = int.from_bytes(data[i + 4:i + 6], "big")
        if sid == 0xBD:
            start = i + 9 + data[i + 8]
            stop = i + 6 + length
            if data[start + 1] == AUDIO_SUBSTREAM:
                out.append(AudioPacket(start + PREFIX, stop - start - PREFIX))
        i += 6 + length
    return out


def parse_audio(data: bytes) -> AudioInfo:
    packets = audio_packets(data)
    head = b"".join(data[p.offset:p.offset + p.length] for p in packets[:2])
    if head[:4] != b"SShd":
        sys.exit("audio stream does not start with SShd")
    codec, rate, channels, interleave = struct.unpack_from("<4I", head, 8)
    hdr_size = 8 + struct.unpack_from("<I", head, 4)[0]
    if head[hdr_size:hdr_size + 4] != b"SSbd":
        sys.exit("SSbd not found after SShd")
    body_size = struct.unpack_from("<I", head, hdr_size + 4)[0]
    return AudioInfo(codec, rate, channels, interleave, body_size, packets)


def body_spans(info: AudioInfo, data: bytes) -> list[tuple[int, int]]:
    head = b"".join(data[p.offset:p.offset + p.length] for p in info.packets[:2])
    skip = head.find(b"SSbd") + 8
    spans: list[tuple[int, int]] = []
    for p in info.packets:
        start = p.offset
        length = p.length
        if skip:
            used = min(skip, length)
            skip -= used
            start += used
            length -= used
        if length:
            spans.append((start, length))
    return spans


def read_body(data: bytes) -> tuple[AudioInfo, bytes]:
    info = parse_audio(data)
    body = b"".join(data[s:s + n] for s, n in body_spans(info, data))
    return info, body[:info.body_size]


def deinterleave(body: bytes, channels: int, interleave: int) -> list[bytes]:
    block = channels * interleave
    chans = [bytearray() for _ in range(channels)]
    for base in range(0, len(body) - block + 1, block):
        for ch in range(channels):
            chans[ch] += body[base + ch * interleave:base + (ch + 1) * interleave]
    return [bytes(c) for c in chans]


def cmd_info(args) -> None:
    for path in args.pss:
        data = open(path, "rb").read()
        info = parse_audio(data)
        print(f"{path}: codec={info.codec} rate={info.rate} ch={info.channels} "
              f"il={info.interleave:#x} body={info.body_size} dur={info.seconds:.3f}s packets={len(info.packets)}")


def cmd_wav(args) -> None:
    data = open(args.pss, "rb").read()
    info, body = read_body(data)
    chans = deinterleave(body, info.channels, info.interleave)
    length = min(len(c) for c in chans) // 2
    frames = bytearray()
    for i in range(length):
        for c in chans:
            frames += c[i * 2:i * 2 + 2]
    with wave.open(args.wav, "wb") as w:
        w.setnchannels(info.channels)
        w.setsampwidth(2)
        w.setframerate(info.rate)
        w.writeframes(bytes(frames))
    print(f"{args.wav}: {info.seconds:.3f}s")


def swap_audio(target: bytearray, source: bytes) -> float:
    t_info = parse_audio(target)
    s_info, s_body = read_body(source)
    same = (t_info.codec, t_info.rate, t_info.channels, t_info.interleave) == \
           (s_info.codec, s_info.rate, s_info.channels, s_info.interleave)
    if not same:
        raise ValueError(f"format mismatch: target {t_info} source {s_info}")
    body = s_body[:t_info.body_size].ljust(t_info.body_size, b"\x00")
    pos = 0
    for start, length in body_spans(t_info, target):
        take = min(length, len(body) - pos)
        target[start:start + take] = body[pos:pos + take]
        pos += take
        if pos >= len(body):
            break
    return (s_info.body_size - t_info.body_size) / (t_info.rate * t_info.channels * 2)


def cmd_swap(args) -> None:
    target = bytearray(open(args.target, "rb").read())
    diff = swap_audio(target, open(args.source, "rb").read())
    open(args.out, "wb").write(target)
    print(f"{args.out}: swapped, source-target diff {diff:+.3f}s")


def main() -> None:
    parser = argparse.ArgumentParser()
    sub = parser.add_subparsers(required=True)
    p = sub.add_parser("info")
    p.add_argument("pss", nargs="+")
    p.set_defaults(func=cmd_info)
    p = sub.add_parser("wav")
    p.add_argument("pss")
    p.add_argument("wav")
    p.set_defaults(func=cmd_wav)
    p = sub.add_parser("swap")
    p.add_argument("target")
    p.add_argument("source")
    p.add_argument("out")
    p.set_defaults(func=cmd_swap)
    args = parser.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
