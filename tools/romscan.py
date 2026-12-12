"""Finds runs of 16+ bytes in each binary that also appear in the ROM.
Usage: python -I romscan.py <rom> <binary>...  Prints each maximal run with its length, offsets,
and whether it looks trivial (mostly one byte value, or an arithmetic sequence)."""
import sys

K = 16
rom = open(sys.argv[1], "rb").read()
index = {}
for i in range(len(rom) - K + 1):
    index.setdefault(rom[i:i + K], i)


def trivial(b):
    if max(b.count(v) for v in set(b)) >= len(b) * 3 // 4:
        return "mostly one value"
    d = [(b[i + 1] - b[i]) & 0xFF for i in range(len(b) - 1)]
    if len(set(d)) == 1:
        return "arithmetic"
    d2 = [(b[i + 2] - b[i]) & 0xFF for i in range(len(b) - 2)]
    if len(set(d2[0::2])) == 1 and len(set(d2[1::2])) == 1:
        return "arithmetic (interleaved)"
    return ""


for path in sys.argv[2:]:
    data = open(path, "rb").read()
    runs = []
    i = 0
    while i <= len(data) - K:
        at = index.get(data[i:i + K])
        if at is None:
            i += 1
            continue
        n = K
        while i + n < len(data) and at + n < len(rom) and data[i + n] == rom[at + n]:
            n += 1
        runs.append((i, at, n, trivial(data[i:i + n])))
        i += n
    plain = [r for r in runs if not r[3]]
    print(f"{path}: {len(runs)} runs, {len(plain)} not trivial")
    for off, at, n, why in runs:
        if not why:
            print(f"  bin {off:#x} rom {at:#x} len {n}: {data[off:off + min(n, 24)].hex()}")
