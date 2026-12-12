"""Runs every Bioship with every Power Star weapon and power, and reports which runs leave
translated code (Musashi slices: code the translation doesn't have).

Each run starts a stage with --stage/--ship and holds the weapon ($FFF24A, a weapon number:
the seed pickup at $01003A maps a seed's colour to one per ship, WEAPONS below; $FFF24B: power
0-2) and the lives ($FFF248), firing with A (autofire) or charging and letting go of the Plasma
Wall with B (held 60 frames, released 60).

    python tools/weapon_check.py [--stage N] [--frames N] [--strict]
"""
import argparse
import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
EXE = ROOT / "build" / "port" / "Release" / ("bhb.exe" if os.name == "nt" else "bhb")
SHIPS = ["Orestes", "Electra", "Hecuba", "Polyxena"]
# Weapon numbers ($010074): green, yellow, orange, blue seeds, per ship. 0 Implosion Pods,
# 1 Plasma Ring, 2 Spin Laser, 3 Seeker Laser, 4 Fire Petal, 5 Nova, 6 Bond.
WEAPONS = [[0, 4, 1, 5], [0, 4, 3, 6], [0, 2, 1, 6], [0, 2, 3, 5]]
NAMES = ["Pods", "Plasma Ring", "Spin Laser", "Seeker Laser", "Fire Petal", "Nova", "Bond"]


def runs(stage, frames):
    out = {}
    for ship in range(4):
        for weapon in WEAPONS[ship]:
            for power in range(3):
                for fire, press in (("A", "a@1160-%d" % frames), ("B", "b@1160-%d/60" % frames)):
                    name = "%s %s p%d %s" % (SHIPS[ship], NAMES[weapon], power, fire)
                    out[name] = ["--stage", str(stage), "--ship", str(ship + 1), "--frames", str(frames),
                                 "--hold", "F248=3,F24A=%X,F24B=%X" % (weapon, power), "--press", press,
                                 "--press", "up@1160-%d/90" % frames, "--press", "down@1205-%d/90" % frames]
    return out


def run(item, strict):
    name, args = item
    env = dict(os.environ)
    if strict:
        env["BHB_NATIVE_STRICT"] = "1"
    p = subprocess.run([str(EXE)] + args, capture_output=True, text=True, cwd=ROOT, env=env)
    m = re.search(r"(\d+) slices handed to Musashi", p.stdout)
    slices = int(m.group(1)) if m else -1
    err = (p.stderr.strip().splitlines() or [""])[-1] if p.returncode else ""
    return name, slices, p.returncode, err


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--stage", type=int, default=4)
    ap.add_argument("--frames", type=int, default=3000)
    ap.add_argument("--strict", action="store_true")
    a = ap.parse_args()
    with ThreadPoolExecutor(max_workers=os.cpu_count()) as pool:
        results = list(pool.map(lambda it: run(it, a.strict), runs(a.stage, a.frames).items()))
    bad = 0
    for name, slices, code, err in results:
        if slices != 0 or code != 0:
            bad += 1
            print("%-32s %d slices%s" % (name, slices, ("  EXIT %d %s" % (code, err)) if code else ""))
    print("%d of %d runs fully translated" % (len(results) - bad, len(results)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
