"""Code map from the coverage sweep plus static branch following.

Every instruction the sweep ran (build/sweep/coverage.txt) and every computed jump target
it saw (build/sweep/jumps.txt) seeds a recursive-descent pass, which adds the code those
instructions branch to but no run reached (the other side of a branch never taken). What is
left between code is listed as gaps, with a guess at whether each looks like code.

Writes:
  build/sweep/codemap.txt   ranges: run / static (reachable, never run) / gap
  build/sweep/summary.txt   totals and the gaps that look like code
  config/jump_targets.txt   computed jmp/jsr sites and their targets (addresses only)

Usage: python tools/codemap.py
"""
import re
import struct
from collections import deque
from pathlib import Path

import capstone

ROOT = Path(__file__).resolve().parent.parent
ROM = (ROOT / "build" / "baserom.bin").read_bytes()
SWEEP = ROOT / "build" / "sweep"
OUT = SWEEP
CODE_AREAS = [(0x000200, 0x01C000), (0x0F9000, 0x0FA000)]
# Calls that are followed by an inline string (bytes < $80 or $80; ends at any other byte >= $80,
# then the return address is rounded up to even).
INLINE_TEXT = {0x010AF6}

md = capstone.Cs(capstone.CS_ARCH_M68K, capstone.CS_MODE_BIG_ENDIAN | capstone.CS_MODE_M68K_000)
COND = re.compile(r"^(b(hi|ls|cc|cs|ne|eq|vc|vs|pl|mi|ge|lt|gt|le)(\.[bw])?|db\w+)$")
ABS = re.compile(r"^\$([0-9a-f]+)(\.[wl])?$")


def decode(a):
    return next(md.disasm(ROM[a:a + 10], a, 1), None)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    ran = {int(l, 16) for l in (SWEEP / "coverage.txt").read_text().split()}
    jumps = {}
    for line in (SWEEP / "jumps.txt").read_text().splitlines():
        site, *targets = line.split()
        jumps[int(site, 16)] = sorted(int(t, 16) for t in targets)

    code = {}       # address -> size
    bad = []
    queue = deque(sorted(ran | {t for ts in jumps.values() for t in ts if t < len(ROM)}))
    while queue:
        a = queue.popleft()
        while a not in code and a < len(ROM) and not a & 1:
            ins = decode(a)
            if ins is None:
                bad.append(a)
                break
            code[a] = ins.size
            m, ops = ins.mnemonic, ins.op_str
            mb = m.split(".")[0]
            nxt = a + ins.size
            if mb in ("rts", "rte", "rtr", "illegal"):
                break
            if mb in ("bra", "jmp", "bsr", "jsr") or COND.match(m):
                tgt = ops if mb in ("jmp", "jsr") else ops.split(", ")[-1]
                mm = ABS.match(tgt)
                if mm:
                    queue.append(int(mm.group(1), 16) & 0xFFFFFF)
                if mb in ("bra", "jmp"):
                    break
                if mm and int(mm.group(1), 16) in INLINE_TEXT:
                    p = nxt
                    while ROM[p] < 0x80 or ROM[p] == 0x80:
                        p += 1
                    nxt = (p + 2) & ~1
            a = nxt

    kind = bytearray(len(ROM))   # 0 unknown, 1 run, 2 static
    for a, n in code.items():
        for k in range(n):
            kind[a + k] = max(kind[a + k], 1 if a in ran else 2)

    ranges = []
    for lo, hi in CODE_AREAS:
        a = lo
        while a < hi:
            k = kind[a]
            b = a
            while b < hi and kind[b] == k:
                b += 1
            ranges.append((a, b, ("gap", "run", "static")[k]))
            a = b

    def looks_like_code(a, b):
        seg = ROM[a:b]
        rts = sum(1 for i in range(0, len(seg) - 1, 2) if seg[i:i + 2] == b"\x4e\x75")
        # decodes cleanly from its start to an rts
        p, n = a, 0
        while p < b:
            ins = decode(p)
            if ins is None:
                return False, rts
            n += 1
            if ins.mnemonic in ("rts", "rte"):
                return n >= 3, rts
            p += ins.size
        return False, rts

    lines = ["%06X-%06X %-6s %d" % (a, b, k, b - a) for a, b, k in ranges]
    (OUT / "codemap.txt").write_text("\n".join(lines) + "\n")
    run_bytes = sum(b - a for a, b, k in ranges if k == "run")
    static_bytes = sum(b - a for a, b, k in ranges if k == "static")
    gaps = [(a, b) for a, b, k in ranges if k == "gap"]
    suspicious = []
    for a, b in gaps:
        ok, rts = looks_like_code(a, b)
        if ok and rts:
            suspicious.append((a, b, rts))
    summary = [
        "instructions run: %d; reachable but never run: %d" % (len(ran), len(code) - len([a for a in code if a in ran])),
        "bytes: run %d, static %d, gaps %d (in %d gaps)" % (run_bytes, static_bytes, sum(b - a for a, b in gaps), len(gaps)),
        "decode failures while following branches: %s" % " ".join("%06X" % a for a in bad[:40]),
        "gaps that decode to an rts (possible unreached code): %d, %d bytes"
        % (len(suspicious), sum(b - a for a, b, _ in suspicious)),
    ] + ["  %06X-%06X %5d bytes, %d rts" % (a, b, b - a, rts) for a, b, rts in suspicious]
    (OUT / "summary.txt").write_text("\n".join(summary) + "\n")
    print("\n".join(summary[:4]))

    cfg = ROOT / "config"
    cfg.mkdir(exist_ok=True)
    (cfg / "jump_targets.txt").write_text(
        "# Computed jmp/jsr sites and the targets the coverage sweep saw (tools/coverage_sweep.py,\n"
        "# tools/codemap.py). Addresses only. <site> <target> ...\n"
        + "".join("%06X %s\n" % (s, " ".join("%06X" % t for t in ts)) for s, ts in sorted(jumps.items())))


if __name__ == "__main__":
    main()
