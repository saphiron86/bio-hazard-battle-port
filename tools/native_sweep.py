"""Check translated code against the interpreter over the coverage sweep's scenarios.

Each scenario (tools/coverage_sweep.py) runs twice: on the interpreter (--no-native) and on
translated code in strict mode (BHB_NATIVE_STRICT=1: the run stops wherever the interpreter
would run the game's code). The per-frame state hashes must be identical.

Usage: python tools/native_sweep.py [--only NAME,...] [--frames N]
"""
import argparse
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

import coverage_sweep as sweep

OUT = sweep.ROOT / "build" / "native_sweep"


def run(name, args):
    hashes = {}
    notes = {}
    for mode in ("interp", "native"):
        path = OUT / ("%s.%s.txt" % (name, mode))
        env = dict(os.environ)
        cmd = [str(sweep.EXE)] + args + ["--state-hash", str(path)]
        if mode == "interp":
            cmd.append("--no-native")
        else:
            env["BHB_NATIVE_STRICT"] = "1"
        out = subprocess.run(cmd, capture_output=True, text=True, cwd=sweep.ROOT, env=env)
        hashes[mode] = path.read_text() if path.exists() else ""
        notes[mode] = (out.stderr.strip().splitlines() or [""])[-1] if out.returncode else ""
        if mode == "native":
            notes["report"] = next((l for l in out.stdout.splitlines() if l.startswith("native:")), "")
    a, b = hashes["interp"].splitlines(), hashes["native"].splitlines()
    first = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), None)
    if first is None and len(a) == len(b) and a:
        return name, True, "identical over %d frames; %s" % (len(a), notes["report"])
    where = "frame %d" % (first + 1) if first is not None else "lengths %d/%d" % (len(a), len(b))
    return name, False, "DIFFERS at %s %s" % (where, notes["native"] or notes["interp"])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only")
    ap.add_argument("--frames", type=int, default=30000)
    args = ap.parse_args()
    OUT.mkdir(parents=True, exist_ok=True)
    todo = sweep.scenarios(args.frames)
    if args.only:
        todo = {k: v for k, v in todo.items() if k in args.only.split(",")}
    with ThreadPoolExecutor(max_workers=os.cpu_count()) as pool:
        results = list(pool.map(lambda kv: run(*kv), todo.items()))
    ok = 0
    for name, same, text in results:
        ok += same
        print("%-22s %s" % (name, text))
    print("%d of %d identical" % (ok, len(results)))
    return 0 if ok == len(results) else 1


if __name__ == "__main__":
    sys.exit(main())
