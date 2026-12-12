"""Lists objects created where the widened view shows them (pop-ins), from RAM dumps.

    bhb --frames N ... --dump-ram-every 1 RAM.bin
    python tools/spawns.py RAM.bin ROM [FIRST_FRAME]

Walks the object list each frame ($FFA5AE, next link at +8) and reports, for each object that
appears, its routine ($A), X/Y ($2C/$30), mapping box (the object loop's, $007816) and X speed
over its next frames, flagging those whose box already reaches into the view (X -40 to 359).
"""
import sys, collections

RAM, ROM = open(sys.argv[1], 'rb').read(), open(sys.argv[2], 'rb').read()
FIRST = int(sys.argv[3]) if len(sys.argv) > 3 else 1


def w(m, a, signed=True):
    return int.from_bytes(m[a:a + 2], 'big', signed=signed)


def objects(m):
    out = []
    a = w(m, 0xA5AE + 8, False)
    seen = set()
    while a and a not in seen and len(seen) < 200:
        seen.add(a)
        o = a & 0xFFFF
        if w(m, o, False) == 0:
            break
        out.append(o)
        a = w(m, o + 8, False)
    return out


def box(m, o):
    idx = w(m, o + 0x26)
    if idx < 0:
        return None
    idx += m[o + 0x28]
    ptr = int.from_bytes(ROM[0x1C000 + idx * 4:0x1C000 + idx * 4 + 4], 'big') & 0xFFFFFF
    d0, d1, d2, d3 = [x - 256 if x > 127 else x for x in (ROM[ptr - 4], ROM[ptr - 3], ROM[ptr - 2], ROM[ptr - 1])]
    if m[o] & 8:
        d0, d1 = -d1, -d0
    if m[o] & 16:
        d2, d3 = -d3, -d2
    x, y = w(m, o + 0x2C), w(m, o + 0x30)
    if m[o] & 2:
        x -= w(m, 0xF22A)
        y -= w(m, 0xF22E)
    return x + d0, x + d1, y + d2, y + d3


n = len(RAM) // 65536
prev = set()
made = {}
for i in range(n):
    m = RAM[i * 65536:(i + 1) * 65536]
    cur = objects(m)
    for o in cur:
        if o not in prev:
            made[o] = (FIRST + i, i, int.from_bytes(m[o + 0xA:o + 0xE], 'big'), w(m, 0x2C + o), w(m, 0x30 + o), box(m, o))
    prev = set(cur)
    for o in list(made):
        f, i0, routine, x, y, b = made[o]
        if i - i0 == 8 or (i == n - 1):
            dx = (w(m, o + 0x2C) - x) / max(1, i - i0) if o in cur else None
            del made[o]
            if b and b[0] < 360 and b[1] > -40 and b[3] > 0 and b[2] < 192 and (b[1] > 320 or b[0] < 0):
                side = 'right' if b[1] > 320 else 'left'
                print('%5d %-5s routine %06X X %4d Y %4d box X %4d..%4d Y %4d..%4d  dx/frame %s'
                      % (f, side, routine & 0xFFFFFF, x, y, b[0], b[1], b[2], b[3],
                         'gone' if dx is None else '%.2f' % dx))
