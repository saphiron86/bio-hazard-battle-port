"""Run bhb headless over scripted scenarios and merge what code they reached.

Each scenario is a list of bhb arguments (presses, pokes). The sweep runs them in
parallel with --coverage and --jumps, then writes:

  build/sweep/coverage.txt   every instruction address any scenario ran
  build/sweep/jumps.txt      every computed jmp/jsr site and all the targets seen
  build/sweep/report.txt     per scenario: instructions, new ones, final stage index

RAM used (US/EU ROM): $FFF1A9 stage index (0-7), $FFF248 and $FFF25C players 1 and 2 lives in stock,
$FFF1D8 Options level (0 Practice - 4 Hardest; copied to $FFF1F8 before the menu).

Usage: python tools/coverage_sweep.py [--only NAME,...] [--frames N] [--capture]
"""
import argparse
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import cheats

ROOT = Path(__file__).resolve().parent.parent
EXE = ROOT / "build" / "port" / "Release" / ("bhb.exe" if os.name == "nt" else "bhb")
OUT = ROOT / "build" / "sweep"

# Title -> menu -> Player Select timing, from the captures (frames are 1-based).
MENU = ["--press", "start@400-405"]                     # "Press START Button"
ONE_PLAYER = MENU + ["--press", "start@700-705"]        # "1play start"


def ship(n):
    """Player Select: the cursor starts top left; 0 1 / 2 3."""
    moves = []
    if n & 1:
        moves += ["--press", "right@820-825"]
    if n & 2:
        moves += ["--press", "down@850-855"]
    return moves + ["--press", "start@900-905"]


def play(first=1000, last=60000, port=""):
    """Rapid fire, weaving up and down, drifting right and back."""
    p = "--press" + port
    return [p, "a@%d-%d/3" % (first, last), p, "up@%d-%d/90" % (first, last),
            p, "down@%d-%d/90" % (first + 45, last), p, "right@%d-%d/400" % (first + 200, last)]


def stage(n):
    return ["--poke", "950", "F1A9=%X" % n]


INFINITE = ["--hold", "F248=3"]


def scenarios(frames):
    s = {}
    s["attract"] = ["--frames", "12000"]
    s["idle_game_over"] = ONE_PLAYER + ship(0) + ["--frames", "12000"]
    for st in range(8):
        for sh in range(4):
            s["stage%d_ship%d" % (st + 1, sh)] = (ONE_PLAYER + ship(sh) + stage(st) + INFINITE + play()
                                                + ["--frames", str(frames)])
    # Difficulty ($FFF1D8: 0 Practice, 1 Easy, 2 Normal, 3 Hard, 4 Hardest).
    for st in range(8):
        for level, sh in ((0, 2), (4, 3)):
            s["stage%d_level%d" % (st + 1, level)] = (ONE_PLAYER + ship(sh) + stage(st) + INFINITE + play()
                                                    + ["--poke", "300", "F1D8=%d" % level, "--frames", str(frames)])
    # The Power Star's weapons at full power ($FFF24A: the weapon number, which the seed pickup
    # gives per ship and colour, tools/weapon_check.py; $FFF24B power 2, three seeds), which
    # play seldom reaches: every stage, ship and seed colour; autofire (A), then the Plasma
    # Wall charged (B).
    weapons = [[4, 1, 5], [4, 3, 6], [2, 1, 6], [2, 3, 5]]
    for st in range(8):
        for sh in range(4):
            for colour, weapon in enumerate(weapons[sh], 1):
                s["stage%d_ship%d_weapon%d" % (st + 1, sh, colour)] = (
                    ONE_PLAYER + ship(sh) + stage(st) + ["--hold", "F248=3,F24A=%d,F24B=2" % weapon]
                    + ["--press", "a@1000-4000", "--press", "b@4000-8000/60",
                       "--press", "up@1000-8000/90", "--press", "down@1045-8000/90",
                       "--press", "right@1200-8000/400", "--frames", "8000"])
    # The final stage long enough for its boss and the ending, on each ship.
    for sh in range(4):
        s["ending_ship%d" % sh] = (ONE_PLAYER + ship(sh) + stage(7) + INFINITE + play(last=200000)
                                   + ["--frames", "120000"])
    # Game over, then take the continue.
    s["continue"] = ONE_PLAYER + ship(0) + ["--press", "start@5700-5705", "--press", "start@6000-6005"] + play(6200) \
        + ["--frames", "15000"]
    # Sound Test: the third row of Options; right steps the number, B plays it.
    test = MENU + ["--press", "down@600-603", "--press", "down@620-623", "--press", "start@700-705",
                   "--press", "down@760-763", "--press", "down@780-783"]
    for i in range(80):
        f = 900 + i * 150
        test += ["--press", "right@%d-%d" % (f, f + 3), "--press", "b@%d-%d" % (f + 20, f + 23)]
    s["sound_test"] = test + ["--frames", str(900 + 80 * 150 + 300)]
    # Two players: pad 2 joins from the menu's "2play start".
    s["two_players"] = (MENU + ["--press", "down@600-603", "--press", "start@700-705"] + ship(0)
                        + ["--press2", "right@830-835", "--press2", "start@905-910"] + INFINITE
                        + ["--hold", "F25C=3"] + play() + play(port="2") + ["--frames", str(frames)])
    # The same with player 2 left to run out of lives (player 2's game over, player 1 playing on).
    s["two_players_p2_out"] = (MENU + ["--press", "down@600-603", "--press", "start@700-705"] + ship(0)
                               + ["--press2", "right@830-835", "--press2", "start@905-910"] + INFINITE
                               + play() + ["--frames", str(frames)])
    # Built-in codes (tools/cheats.py). Level select: the select screen comes after "1play start";
    # walk the cursor to each stage in turn on the way, then pick stage 8.
    code, after = cheats.level_select()
    walk = []
    for i in range(7):
        walk += ["--press", "down@%d-%d" % (800 + i * 20, 803 + i * 20)]
    s["code_level_select"] = (code + ["--press", "start@700-705"] + walk + ["--press", "start@1000-1005"]
                              + ["--press", "start@1200-1205"] + INFINITE + play(1400) + ["--frames", "8000"])
    code, after = cheats.credits()
    s["code_credits"] = code + ["--frames", "15000"]
    s["options"] = MENU + ["--press", "down@600-603", "--press", "down@620-623", "--press", "start@700-705",
                           "--press", "right@800-803", "--press", "down@850-853", "--press", "right@900-903",
                           "--press", "down@950-953", "--press", "right@1000-1003", "--press", "start@1200-1205",
                           "--frames", "3000"]
    return s


def run(name, args, capture):
    cov = OUT / (name + ".cov")
    jumps = OUT / (name + ".jumps")
    cmd = [str(EXE)] + args + ["--coverage", str(cov), "--jumps", str(jumps), "--log-ram", "F1A9:1"]
    if capture:
        cmd += ["--capture-every", "1200", str(OUT / "shots" / name)]
    out = subprocess.run(cmd, capture_output=True, text=True, cwd=ROOT)
    last = [l for l in out.stdout.splitlines() if l.startswith("[ram]")]
    final_stage = last[-1].split()[-1] if last else "?"
    return name, cov, jumps, final_stage, out.returncode


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only")
    ap.add_argument("--frames", type=int, default=30000)
    ap.add_argument("--capture", action="store_true")
    args = ap.parse_args()
    OUT.mkdir(parents=True, exist_ok=True)
    todo = scenarios(args.frames)
    if args.only:
        todo = {k: v for k, v in todo.items() if k in args.only.split(",")}
    with ThreadPoolExecutor(max_workers=os.cpu_count()) as pool:
        results = list(pool.map(lambda kv: run(kv[0], kv[1], args.capture), todo.items()))

    seen = set()
    jumps = {}
    lines = []
    for name, cov, jf, final_stage, code in results:
        addrs = {int(l, 16) for l in cov.read_text().split()} if cov.exists() else set()
        new = len(addrs - seen)
        seen |= addrs
        if jf.exists():
            for l in jf.read_text().splitlines():
                site, *targets = l.split()
                jumps.setdefault(site, set()).update(targets)
        lines.append("%-22s %6d instructions %6d new  final stage index %s%s"
                     % (name, len(addrs), new, final_stage, "" if code == 0 else "  EXIT %d" % code))
    (OUT / "coverage.txt").write_text("".join("%06X\n" % a for a in sorted(seen)))
    (OUT / "jumps.txt").write_text("".join("%s %s\n" % (s, " ".join(sorted(t))) for s, t in sorted(jumps.items())))
    lines.append("total %d instructions, %d computed jump sites" % (len(seen), len(jumps)))
    (OUT / "report.txt").write_text("\n".join(lines) + "\n")
    print("\n".join(lines))


if __name__ == "__main__":
    sys.exit(main())
