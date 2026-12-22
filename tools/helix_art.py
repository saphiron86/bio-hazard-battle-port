#!/usr/bin/env python3
"""Draws the Spin Laser's double helix (Visual Effects) and prints it as kHelixArt for
port/src/helix_art.inc: python tools/helix_art.py > port/src/helix_art.inc

Two strands wound round the beam, each loop as long and as high as the game's own drawing has it
at that power. The brighter strand is the one in front. Nothing is read from the ROM."""
import numpy as np

# by power: a loop's length, its rows (from its sprite's first), how round it is, the strands' width
POWERS = [(4, 5, .8, 1.6), (8, 10, .55, 2.3), (16, 12, .5, 2.7)]
PHASES, K = 8, 8                    # pictures a loop's length; samples a pixel's side


def picture(power, phase):
    loop, high, roundness, width = POWERS[power]
    cy, amp = high / 2, high / 2 - width / 2
    t = np.linspace(-8, loop + 8, (loop + 16) * 40)
    turn = np.pi * (t / loop - phase / PHASES)
    ys, xs = np.mgrid[0:high * K, 0:loop * K]
    xs, ys = (xs + .5) / K, (ys + .5) / K
    strands = []
    for side in (1, -1):
        across, depth = np.sin(turn) * side, -np.cos(turn) * side
        line = np.sign(across) * np.abs(across) ** roundness * amp + cy
        d = np.hypot(xs[..., None] - t, ys[..., None] - line)
        near = d.argmin(-1)
        strands.append((np.take_along_axis(d, near[..., None], -1)[..., 0], depth[near]))
    rows = []
    for y in range(high):
        row = ''
        for x in range(loop):
            part = (slice(y * K, y * K + K), slice(x * K, x * K + K))
            found = [((d[part] < width / 2).mean(), z[part].mean(), d[part].mean()) for d, z in strands]
            found = [f for f in found if f[0] >= .42]
            if not found:
                row += '.'
                continue
            cover, z, d = max(found, key=lambda f: f[1])
            white = (d < .8 and z > .3) if power else (z > .55 and cover > .6)
            row += ('W' if white else 'Y') if z >= 0 else 'd' if z < -.2 else 'Y'
        rows.append(row)
    return rows


if __name__ == '__main__':
    print('// Drawn by tools/helix_art.py: W white, Y yellow, d the yellow of the strand behind.')
    for power, (loop, high, _, _) in enumerate(POWERS):
        print(f'// Power {power + 1}: {loop} across, {high} rows, {PHASES} phases.')
        for phase in range(PHASES):
            print(', '.join(f'"{r}"' for r in picture(power, phase)) + ',')
