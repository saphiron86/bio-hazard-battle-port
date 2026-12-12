"""Widescreen: finds name-table cells the game writes while they are on show in a strip.

Reads bhb's --log-planes file (each frame: 32 VDP registers, plane A and B's first hscroll
words, then 8 KB of each plane's name table) and lists, per plane, the frames on which the game
rewrote cells whose column lies in the widened view's strips (screen X -40 to -1 or 320 to 359)
rather than the console's 320: those are the columns that pop in.

    python tools/plane_writes.py LOG [FIRST_FRAME]
"""
import sys

REC = 32 + 4 + 8192 * 2


def main():
    data = open(sys.argv[1], 'rb').read()
    first = int(sys.argv[2]) if len(sys.argv) > 2 else 1
    n = len(data) // REC
    prev = None
    hits = {'A': [], 'B': []}
    hist = {}
    for i in range(n):
        rec = data[i * REC:(i + 1) * REC]
        regs, hs = rec[:32], rec[32:36]
        planes = {'A': rec[36:36 + 8192], 'B': rec[36 + 8192:]}
        width = (32, 64, 32, 128)[regs[16] & 3]
        if prev is not None and (regs[11] & 3) == 0 and width == 64:
            for k, (name, table) in enumerate(planes.items()):
                old = prev[name]
                h = (hs[k * 2] << 8 | hs[k * 2 + 1]) & 0x3FF
                x0 = -h & 511                                   # plane X at screen X 0
                cols = set()
                for cell in range(0, 8192, 2):
                    if table[cell:cell + 2] != old[cell:cell + 2]:
                        cols.add((cell // 2) % 64)
                for c in sorted(cols):
                    sx = (c * 8 - x0) & 511
                    hist.setdefault(name, {}).setdefault(sx // 32 * 32, 0)
                    hist[name][sx // 32 * 32] += 1
                    if sx >= 504 - 40 + 8:                      # (just left of the view)
                        sx -= 512
                    if -40 <= sx + 7 and sx < 0 or 320 <= sx < 360:
                        hits[name].append((first + i, c, sx))
        prev = planes
    for name in hist:
        print(name, 'writes by screen X (32s):', sorted(hist[name].items()))
    for name, h in hits.items():
        print('plane %s: %d column writes in the strips' % (name, len(h)))
        for f, c, sx in h[:40]:
            print('  frame %d column %d at screen X %d' % (f, c, sx))


main()
