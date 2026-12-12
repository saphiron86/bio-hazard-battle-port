"""How each scene scrolls: reads bhb --log-scroll files and reports, per plane and band of lines,
the speed and the rhythm of its steps (where Smooth Scrolling would help).

  python tools/scroll_study.py build/scroll/s1.bin [...]

A record per frame: 224 lines x (hs A, hs B, VSRAM 0, VSRAM 1) int16, then the cameras $FFF1AA,
$FFF1AE, $FFF22A, $FFF22E and registers 11 and 18. Only frames in play (the score bar up) count.
A band is a run of lines whose scroll is the same in every frame counted. For each band: the
share of frames it moves, its speed (pixels a frame while moving), the steps it takes, and the
"rhythm": how far the drawn position strays from a straight line fitted through the last 12
frames (what CoI's smoother corrects, capped at a pixel). A steady whole-pixel speed strays 0;
1.5 px/frame (steps 1, 2, 1, 2) strays about 0.25.
"""
import struct
import sys
from collections import Counter

LINES = 224
REC = LINES * 4 * 2 + 6 * 2


def frames(path):
    data = open(path, "rb").read()
    for i in range(len(data) // REC):
        rec = data[i * REC:(i + 1) * REC]
        rows = struct.unpack_from("<%dh" % (LINES * 4), rec)
        tail = struct.unpack_from("<6h", rec, LINES * 8)
        yield i + 1, rows, tail


def wrap(d, size=1024):
    d %= size
    return d - size if d >= size // 2 else d


def stray(values):
    """Mean distance of each frame's value from the least-squares line through the 12 before
    and including it, over runs of steady movement (no stop, no jump past 8 pixels)."""
    total, n = 0.0, 0
    for i in range(11, len(values)):
        w = values[i - 11:i + 1]
        steps = [w[k + 1] - w[k] for k in range(11)]
        if any(abs(s) > 8 for s in steps) or all(s == 0 for s in steps):
            continue
        xs = range(12)
        mx, my = 5.5, sum(w) / 12
        sxy = sum((x - mx) * (y - my) for x, y in zip(xs, w))
        sxx = sum((x - mx) ** 2 for x in xs)
        b = sxy / sxx
        fit = my + b * (11 - mx)
        total += abs(w[-1] - fit)
        n += 1
    return total / n if n else 0.0, n


def study(path):
    recs = [(f, r, t) for f, r, t in frames(path) if t[5] != 0]
    if not recs:
        print(path, ": no frames in play")
        return
    bar = recs[0][2][5]
    top = (bar & 0x1F) * 8 if bar & 0x80 else LINES
    print("%s: %d frames in play (frames %d-%d), lines above the score bar: %d, reg11 %s" % (
        path, len(recs), recs[0][0], recs[-1][0], top, sorted(Counter(t[4] for _, _, t in recs))))
    for name, col in (("plane A hscroll", 0), ("plane B hscroll", 1), ("plane A vscroll", 2), ("plane B vscroll", 3)):
        # Bands: consecutive lines with identical series.
        series = [tuple(r[line * 4 + col] for _, r, _ in recs) for line in range(top)]
        bands = []
        for line in range(top):
            if bands and series[line] == series[bands[-1][0]]:
                bands[-1][1] = line
            else:
                bands.append([line, line])
        if len(bands) > 12:
            print("  %s: %d bands (per-line scroll); the 6 widest:" % (name, len(bands)))
            show = sorted(bands, key=lambda b: b[0] - b[1])[:6]
        else:
            print("  %s: %d band%s" % (name, len(bands), "" if len(bands) == 1 else "s"))
            show = bands
        for lo, hi in sorted(show):
            s = series[lo]
            # Unwrapped positions (scroll counts down as the camera moves right).
            pos = [0]
            for k in range(1, len(s)):
                pos.append(pos[-1] - wrap(s[k] - s[k - 1]))
            steps = [pos[k] - pos[k - 1] for k in range(1, len(pos))]
            moving = [d for d in steps if d != 0 and abs(d) <= 8]
            hist = Counter(steps)
            common = ", ".join("%+d:%d%%" % (d, round(100 * c / len(steps))) for d, c in hist.most_common(5))
            if not moving:
                print("    lines %3d-%3d: still" % (lo, hi))
                continue
            st, n = stray(pos)
            span = len(steps)
            speed = (pos[-1] - pos[0]) / span
            print("    lines %3d-%3d: moves %3d%% of frames, %+.3f px/frame overall; steps %s; strays %.2f px over %d frames" % (
                lo, hi, round(100 * len(moving) / span), speed, common, st, n))


if __name__ == "__main__":
    for p in sys.argv[1:]:
        study(p)
