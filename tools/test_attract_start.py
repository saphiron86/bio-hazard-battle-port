"""Start pressed in the attract sequence: nothing of the demo may stay on the screens after it.

    python tools/test_attract_start.py [--exe PATH] [--rom PATH]

Presses Start in all three Player Selects and demos and compares every picture of the title after it
with and without Visual Effects, Smooth Animations and Dark Cave: they must be the same, as the title
has none of them. The same for the next attract Player Select, and for Start pressed again in that.
Needs the GPU renderer (a hidden window). About a minute.
"""
import argparse, glob, os, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
ap = argparse.ArgumentParser()
ap.add_argument('--exe', default=os.path.join(HERE, '../build/port/Release/bhb.exe'))
ap.add_argument('--rom')
A = ap.parse_args()
ROM = A.rom or sorted(glob.glob(os.path.join(HERE, '../rom/*.*')))[0]
MODERN = '--wide --wide-play --no-slowdown --extra-sound-channels --smooth-scroll --gpu-vdp'.split()
EFFECTS = '--smooth-enemies --glow --dark-cave'.split()
# Frames, Modern: Player Select from 891, 5749 and 7848; the demos (stages 3, 4, 2) from 1463, 6248 and 8336.
SELECT = [1000, 1250, 5900, 7850, 8000]
DEMO = [1440, 1600, 2200, 3000, 4500, 4890, 6225, 6500, 6900, 6995, 8320, 8600, 9500, 10500, 11600]
TITLE = range(2, 60)                                # after Start (it takes a frame or two)


def pictures(folder, first, offsets, starts, options):
    os.makedirs(folder)
    captures = [x for i in offsets for x in ('--capture', str(first + i), os.path.join(folder, f'{i}.bmp'))]
    presses = [x for s in starts for x in ('--press', f'start@{s}-{s + 5}')]
    subprocess.run([A.exe, '--rom', ROM, '--settings-dir', folder, '--frames', str(first + offsets[-1] + 1),
                    *presses, *MODERN, *options, *captures], capture_output=True, check=True)


def compare(job):
    tmp, name, first, offsets, starts = job
    folders = [os.path.join(tmp, name, k) for k in ('effects', 'plain')]
    for folder, options in zip(folders, (EFFECTS, [])):
        pictures(folder, first, offsets, starts, options)
    return name, [i for i in offsets if len({open(os.path.join(f, f'{i}.bmp'), 'rb').read() for f in folders}) > 1]


def main():
    bad = 0
    with tempfile.TemporaryDirectory() as tmp, ThreadPoolExecutor(6) as pool:
        jobs = [(tmp, f'Start at {p}, the title', p, TITLE, [p]) for p in SELECT + DEMO]
        jobs += [(tmp, f'Start at {p}, the next Player Select', p, range(650, 900, 10), [p]) for p in (3000, 6500, 9500)]
        jobs += [(tmp, f'Start at {p} and in the next Player Select', p, range(853, 910, 3), [p, p + 850]) for p in (3000, 6500, 9500)]
        for name, wrong in pool.map(compare, jobs):
            bad += bool(wrong)
            print(('WRONG ' if wrong else 'ok    ') + name + (f': {len(wrong)} pictures, from +{wrong[0]}' if wrong else ''), flush=True)
    print('all right' if not bad else f'{bad} wrong')
    return bool(bad)


if __name__ == '__main__':
    sys.exit(main())
