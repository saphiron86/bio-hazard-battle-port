"""Widescreen: finds plane cells that change between leaving the console's view and showing in a
strip (tiles let go and reused while still on show, or overwritten: corruption). A strip is
checked while the plane scrolls away from it (or stands still): the left strip moving right,
the right one moving left; on the other side new level comes in, which is meant to change.

Reads bhb's --log-vram file (each frame: 32 VDP registers, plane A and B's first hscroll words,
then the 64 KB of VRAM). For each plane column, keeps its cells (name-table entry and the
tile's 32 bytes of graphics) as they were the last frame the column was wholly inside the
console's 320; when the column is in a strip (screen X -40 to -1, 320 to 359), counts the cells on
the lines shown (vertical scroll from the log's VSRAM-free view: rows the screen's 224 lines
cover at vertical scroll 0..511 are all taken) that differ.

    python tools/strip_check.py LOG [FIRST_FRAME]
"""
import sys
import hashlib

REC = 32 + 4 + 65536


def main():
    path = sys.argv[1]
    first = int(sys.argv[2]) if len(sys.argv) > 2 else 1
    seen = {'A': {}, 'B': {}}
    last_x0 = {}
    bad = {'A': 0, 'B': 0}
    frames = {'A': [], 'B': []}
    with open(path, 'rb') as f:
        i = 0
        while True:
            rec = f.read(REC)
            if len(rec) < REC:
                break
            regs, hs, vram = rec[:32], rec[32:36], rec[36:]
            i += 1
            if (regs[16] & 3) != 1 or (regs[11] & 3) != 0:
                continue
            rows = 64 if ((regs[16] >> 4) & 3) == 1 else 32
            for k, (name, base) in enumerate((('A', (regs[2] & 0x38) << 10), ('B', (regs[4] & 7) << 13))):
                x0 = -((hs[k * 2] << 8 | hs[k * 2 + 1]) & 0x3FF) & 511
                move = ((x0 - last_x0.get(name, x0) + 256) & 511) - 256   # (+: the view moves right)
                last_x0[name] = x0
                for c in range(64):
                    sx = (c * 8 - x0) & 511
                    if sx >= 472:
                        sx -= 512
                    inside = 0 <= sx <= 312
                    left = -40 <= sx < 0 and move >= 0 or 320 <= sx < 360 and move <= 0
                    if not inside and not left:
                        continue
                    cells = []
                    for r in range(rows):
                        a = base + (r * 64 + c) * 2
                        e = vram[a] << 8 | vram[a + 1]
                        t = (e & 0x7FF) * 32
                        cells.append((e, hashlib.md5(vram[t:t + 32]).digest()[:4]))
                    if inside:
                        seen[name][c] = cells
                    elif c in seen[name]:
                        diff = sum(1 for a, b in zip(cells, seen[name][c]) if a != b)
                        if diff:
                            bad[name] += diff
                            frames[name].append((first + i - 1, c, sx, diff))
    for name in 'AB':
        print('plane %s: %d cells changed in a strip' % (name, bad[name]))
        for f, c, sx, d in frames[name][:12]:
            print('  frame %d column %d at X %d: %d cells' % (f, c, sx, d))


main()
