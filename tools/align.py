import os
import sys
from array import array

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from pss import deinterleave, read_body

BLOCK = 480


def envelope(path: str) -> list[float]:
    info, body = read_body(open(path, "rb").read())
    left = deinterleave(body, info.channels, info.interleave)[0]
    samples = array("h")
    samples.frombytes(left[:len(left) // 2 * 2])
    env: list[float] = []
    for i in range(0, len(samples) - BLOCK, BLOCK):
        chunk = samples[i:i + BLOCK]
        env.append(sum(abs(s) for s in chunk) / BLOCK)
    return env


def best_lag(a: list[float], b: list[float], max_lag: int) -> tuple[int, float]:
    def corr(lag: int) -> float:
        pairs = [(a[i], b[i + lag]) for i in range(len(a)) if 0 <= i + lag < len(b)]
        if len(pairs) < 50:
            return -1.0
        ma = sum(p[0] for p in pairs) / len(pairs)
        mb = sum(p[1] for p in pairs) / len(pairs)
        num = sum((x - ma) * (y - mb) for x, y in pairs)
        da = sum((x - ma) ** 2 for x, _ in pairs) ** 0.5
        db = sum((y - mb) ** 2 for _, y in pairs) ** 0.5
        return num / (da * db) if da and db else -1.0
    best = (0, corr(0))
    for lag in range(-max_lag, max_lag + 1):
        c = corr(lag)
        if c > best[1]:
            best = (lag, c)
    return best


if __name__ == "__main__":
    max_lag = int(sys.argv[3]) if len(sys.argv) > 3 else 50
    a, b = envelope(sys.argv[1]), envelope(sys.argv[2])
    lag, c = best_lag(a, b, max_lag)
    zero = best_lag(a, b, 0)[1]
    print(f"{sys.argv[1]}: lag={lag * BLOCK / 48000:+.3f}s corr={c:.3f} corr@0={zero:.3f}")
