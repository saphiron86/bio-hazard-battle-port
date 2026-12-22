"""Makes config/smooth_motion.bin, the motion data of Smooth Animations (port/src/smooth_enemies.cpp).

For each pair of neighbouring drawings of a morphed enemy (the centipedes' head, body and tail, the
spinning palm trees, the dragonflies' wings, stage 7's winged worm: its wing, legs and tail, the giant
bee's barrel roll and wings, the squids' strokes, stage 4's blue drip and slime),
how each part of one drawing moves to where it is in the next: a flow field, found by matching the
two drawings (an affine map from their shapes' moments, then refined by optical flow on their
coverage and colours, 4 texels a pixel), kept at each pixel's middle texel. The drawings are read
from your ROM (and unpacked as the game does); the colours, which the matching uses, from VDP
dumps taken while each enemy is on screen (bhb --dump-vdp N FILE), as the ROM keeps its palettes
packed. The file holds only the flows: no picture, palette or tile of the game.

    python tools/smooth_motion.py --vdp centipede=DUMP --vdp palm=DUMP --vdp dragonfly=DUMP --vdp worm7=DUMP
                                  --vdp bee=DUMP --vdp squid=DUMP --vdp drip=DUMP --vdp slime=DUMP
                                  [--rom ROM] [--out config/smooth_motion.bin]

With --keep, only the enemies given a dump are worked out, and the file's other records are kept.

File: "BHBM", version (u16), records (u16), then each record: the pair's drawings, from and to (u16
each, animation indices), the box's left and top from the drawing's origin (s16, pixels), its width
and height (u16), the step (u16: eighths of a pixel, 1, 2 or 4, the least that holds the record's
largest move), then for each pixel, rows top first, the flow's Y and X (s8 each, in steps),
little-endian. (Version 2 had no step: always eighths. --keep reads either.)
"""
import argparse, glob, os, struct, sys
import numpy as np

K = 4                       # texels a pixel, as the previews
S, C = 256, 128             # the drawing canvas, origin in the middle
MARGIN = 16                 # pixels kept round the two drawings while matching

# The enemies: (name, the dump its colours come from, its palette line, the pairs of drawings).
def chain(first, count):
    return [(first + i, first + i + 1) for i in range(count - 1)]
SETS = [
    ('centipede head', 'centipede', 1, chain(0x34A, 17)),
    ('centipede body', 'centipede', 1, chain(0x35B, 17)),
    ('centipede tail', 'centipede', 1, chain(0x36C, 17)),
    ('palm', 'palm', 1, chain(0x3B5, 9) + [(0x3BD, 0x3B9)]),     # (the spin, 5-8, goes round)
    ('dragonfly wings', 'dragonfly', 0, chain(0x3A5, 4)),
    ('stage 7 worm wing', 'worm7', 1, chain(0x613, 8)),
    ('stage 7 worm legs', 'worm7', 1, chain(0x61B, 4)),
    ('stage 7 worm tail', 'worm7', 1, chain(0x61F, 2)),
    ('bee roll', 'bee', 1, chain(0x2C3, 8) + [(0x2CA, 0x2C3)]),   # (both go round)
    ('bee wings', 'bee', 1, chain(0x2CB, 3) + [(0x2CD, 0x2CB)]),
    ('squid', 'squid', 1, [p for g in range(0x2D6, 0x2E6, 4) for p in chain(g, 4) + [(g + 3, g)]]),  # (4 tilts)
    ('blue drip', 'drip', 1, chain(0x47A, 8)),
    ('slime', 'slime', 0, chain(0x3FE, 7) + [(0x405, 0x3FE)]),
]


def unpack(rom, at, most):
    """the game's packing of tiles ($007E22): see smooth_enemies.cpp"""
    out = [rom[at] << 8 | rom[at + 1]]               # (it starts with a word as it is)
    at += 2
    flags = left = 0
    while len(out) < most:
        if left == 0:
            flags = rom[at] << 8 | rom[at + 1]; at += 2; left = 16
        literal = flags & 0x8000; flags = (flags << 1) & 0xFFFF; left -= 1
        if literal:
            out.append(rom[at] << 8 | rom[at + 1]); at += 2
            continue
        back, count = 256 - rom[at], rom[at + 1]; at += 2
        if count == 0:
            break
        for _ in range(count + 1):
            out.append(out[len(out) - back] if back <= len(out) else 0)
    return b''.join(w.to_bytes(2, 'big') for w in out)


def drawing(rom, index):
    """colour indices on an S x S canvas, the object's origin at (C, C) (smooth_enemies.cpp's read_drawing)"""
    half_h = [4, 8, 12, 16] * 4
    half_w = [4] * 4 + [8] * 4 + [12] * 4 + [16] * 4
    entry = int.from_bytes(rom[0x1C000 + index * 4:0x1C000 + index * 4 + 4], 'big')
    at, tiles = entry & 0xFFFFFF, (entry >> 24) + 1
    art = rom[at:at + 32] if tiles == 1 else unpack(rom, at, tiles * 16)
    s8 = lambda b: (b ^ 128) - 128
    out = np.zeros((S, S), np.uint8)
    p, tile = at - 4, 0
    for _ in range(64):
        dy, dx, size, nxt = s8(rom[p - 1]), s8(rom[p - 2]), rom[p - 4], s8(rom[p - 3]); p -= 4
        w, h = (size >> 2 & 3) + 1, (size & 3) + 1
        x0, y0 = C + dx - half_w[size & 15], C + dy - half_h[size & 15]
        for cx in range(w):
            for cy in range(h):
                t = ((tile + cx * h + cy) & 0x7FF) * 32
                for y in range(8):
                    for x in range(8):
                        if t + 32 > len(art):
                            continue
                        b = art[t + y * 4 + (x >> 1)]; v = b & 15 if x & 1 else b >> 4
                        X, Y = x0 + cx * 8 + x, y0 + cy * 8 + y
                        if v and 0 <= X < S and 0 <= Y < S and not out[Y, X]:
                            out[Y, X] = v
        if not nxt:
            break
        tile += nxt
    return out


# --- image helpers (numpy only) ---
def gaussian_filter(z, s):
    r = int(3 * s + 1); k = np.exp(-np.arange(-r, r + 1) ** 2 / (2 * s * s)); k /= k.sum()
    for ax in (0, 1):
        p = [(0, 0), (0, 0)]; p[ax] = (r, r); q = np.pad(z, p, 'edge'); n = z.shape[ax]; o = np.zeros_like(z, float)
        for j, wt in enumerate(k):
            o += wt * (q[j:j + n] if ax == 0 else q[:, j:j + n])
        z = o
    return z


def sobel(z, ax):
    q = np.pad(z.astype(float), ((1, 1), (1, 1), (0, 0)), 'edge')
    if ax == 0:
        d = q[2:] - q[:-2]; return d[:, :-2] + 2 * d[:, 1:-1] + d[:, 2:]
    d = q[:, 2:] - q[:, :-2]; return d[:-2] + 2 * d[1:-1] + d[2:]


def map_coordinates(z, c):
    H, W = z.shape; y = np.clip(c[0], 0, H - 1.001); x = np.clip(c[1], 0, W - 1.001)
    a = y.astype(int); b = x.astype(int); f = y - a; g = x - b
    return (z[a, b] * (1 - g) + z[a, b + 1] * g) * (1 - f) + (z[a + 1, b] * (1 - g) + z[a + 1, b + 1] * g) * f


def big(a):
    return np.kron(a, np.ones((K, K), np.uint8))


def features(a, P):
    b = big(a); m = (b > 0).astype(float); f = [m * 255] + [P[b][..., c] * m for c in range(3)]
    return np.stack([gaussian_filter(x, 3.0) for x in f], -1)


def moments(a):
    y, x = np.nonzero(a > 0); c = np.array([y.mean(), x.mean()]); q = np.cov(np.stack([y, x])) + np.eye(2) * .5
    return c, q


def sqrtm(q):
    w, v = np.linalg.eigh(q); return v @ np.diag(np.sqrt(w)) @ v.T


def affine(a, b):
    ca, qa = moments(a); cb, qb = moments(b); ra = sqrtm(qa); ira = np.linalg.inv(ra)
    return ira @ sqrtm(ra @ qb @ ra) @ ira, ca, cb


def flow(a, b, P, iters=60):
    """displacement u (texels) on a grid mid-way: a at p - u/2 matches b at p + u/2"""
    A, B = features(a, P), features(b, P); M, ca, cb = affine(big(a), big(b)); H, W = A.shape[:2]
    g = np.stack(np.mgrid[0:H, 0:W], -1).astype(float)
    Minv = np.linalg.inv((np.eye(2) + M) / 2); p = (g - (ca + cb) / 2) @ Minv.T + ca; q = (p - ca) @ M.T + cb; u = q - p
    for s in (5.0, 3.5, 2.5):
        for _ in range(iters // 3):
            Aw = np.stack([map_coordinates(A[..., c], [g[..., 0] - u[..., 0] / 2, g[..., 1] - u[..., 1] / 2]) for c in range(4)], -1)
            Bw = np.stack([map_coordinates(B[..., c], [g[..., 0] + u[..., 0] / 2, g[..., 1] + u[..., 1] / 2]) for c in range(4)], -1)
            Av = (Aw + Bw) / 2; dy = sobel(Av, 0) / 8; dx = sobel(Av, 1) / 8; dt = Bw - Aw
            G = lambda z: gaussian_filter(z.sum(-1), s)
            a11, a12, a22 = G(dy * dy) + 30, G(dy * dx), G(dx * dx) + 30; b1, b2 = -G(dy * dt), -G(dx * dt); det = a11 * a22 - a12 * a12
            u[..., 0] += np.clip((a22 * b1 - a12 * b2) / det, -1, 1); u[..., 1] += np.clip((a11 * b2 - a12 * b1) / det, -1, 1)
            u = np.stack([gaussian_filter(u[..., c], 1.5) for c in (0, 1)], -1)
    return u


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rom', default=None)
    ap.add_argument('--vdp', action='append', required=True, help='NAME=FILE: a bhb --dump-vdp file taken with that enemy on screen')
    ap.add_argument('--out', default=os.path.join(os.path.dirname(__file__), '..', 'config', 'smooth_motion.bin'))
    ap.add_argument('--keep', action='store_true', help="work out only the enemies given a dump; keep the file's other records")
    args = ap.parse_args()
    rom_path = args.rom or sorted(glob.glob(os.path.join(os.path.dirname(__file__), '..', 'rom', '*.bin')))[0]
    rom = open(rom_path, 'rb').read()
    dumps = dict(v.split('=', 1) for v in args.vdp)
    def palette(scene, line):
        v = open(dumps[scene], 'rb').read()
        cram = v[len(v) - 128 - 80:][:128]              # (CRAM words as the dump keeps them: low byte first)
        def colour(i):
            c = cram[i * 2 + 1] << 8 | cram[i * 2]; return tuple(((c >> s) & 7) * 36 for s in (1, 5, 9))
        return np.array([colour(16 * line + i) for i in range(16)], float)
    records = []
    worst = 0.0
    for name, scene, line, pairs in SETS:
        if args.keep and scene not in dumps:
            continue
        P = palette(scene, line)
        for f, t in pairs:
            a, b = drawing(rom, f), drawing(rom, t)
            ys, xs = np.nonzero((a > 0) | (b > 0))
            y0, y1 = max(0, ys.min() - MARGIN), min(S, ys.max() + 1 + MARGIN)
            x0, x1 = max(0, xs.min() - MARGIN), min(S, xs.max() + 1 + MARGIN)
            u = flow(a[y0:y1, x0:x1], b[y0:y1, x0:x1], P)
            mid = u[2::K, 2::K]                       # each pixel's middle texel
            worst = max(worst, float(np.abs(mid).max()))
            step = next(s for s in (1, 2, 4) if np.abs(mid).max() * 2 / s <= 127)
            q = np.clip(np.rint(mid * 2 / step), -127, 127).astype(np.int8)
            h, w = q.shape[:2]
            records.append(struct.pack('<HHhhHHH', f, t, x0 - C, y0 - C, w, h, step) + q.tobytes())
            print('%s %X-%X: box %dx%d, largest move %.1f pixels' % (name, f, t, w, h, np.abs(mid).max() / K), flush=True)
    if args.keep and os.path.exists(args.out):
        old = open(args.out, 'rb').read()
        version = struct.unpack_from('<H', old, 4)[0]
        assert old[:4] == b'BHBM' and version in (2, 3)
        new = {struct.unpack_from('<H', r, 0)[0] for r in records}
        at, kept = 8, []
        for _ in range(struct.unpack_from('<H', old, 6)[0]):
            f, t, l, tp, w, h = struct.unpack_from('<HHhhHH', old, at)
            head = 12 if version == 2 else 14
            step = 1 if version == 2 else struct.unpack_from('<H', old, at + 12)[0]
            n = head + w * h * 2
            if f not in new:
                kept.append(struct.pack('<HHhhHHH', f, t, l, tp, w, h, step) + old[at + head:at + n])
            at += n
        records = kept + records
    data = b'BHBM' + struct.pack('<HH', 3, len(records)) + b''.join(records)
    open(args.out, 'wb').write(data)
    print('%s: %d records, %d KB; largest move %.1f pixels%s' % (args.out, len(records), len(data) // 1024, worst / K,
          ' (past the s8 range at the largest step: clipped)' if worst * 2 > 127 * 4 else ''))


if __name__ == '__main__':
    main()
