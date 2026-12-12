"""Quick recursive-descent survey of the Bio-Hazard Battle ROM (investigation only)."""
import re, sys, struct
from collections import Counter, defaultdict, deque
import capstone

INLINE_TEXT = {0x10af6}
ROM = open(sys.argv[1], 'rb').read()
md = capstone.Cs(capstone.CS_ARCH_M68K, capstone.CS_MODE_BIG_ENDIAN | capstone.CS_MODE_M68K_000)
md.detail = False

code = {}          # addr -> (size, mnem, ops)
subs = set()
unresolved = []    # (site, text)
tables = []
queue = deque()
COND = re.compile(r'^(b(hi|ls|cc|cs|ne|eq|vc|vs|pl|mi|ge|lt|gt|le)(\.[bw])?|db\w+)$')
ABS = re.compile(r'^\$([0-9a-f]+)(\.[wl])?$')
PCIDX = re.compile(r'^\$([0-9a-f]+)\(pc, d\d\.[wl]\)$')

def norm(a):
    return a & 0xFFFFFF

def add(a, sub=False):
    a = norm(a)
    if a >= len(ROM) or a & 1:
        return
    if sub:
        subs.add(a)
    if a not in code:
        queue.append(a)

for v in (0x204, 0x7bb8):
    add(v, True)

def word_table(base, site):
    """Word offset table relative to base, ending at lowest target."""
    targets = []
    end = len(ROM)
    i = 0
    while base + i * 2 < end and i < 256:
        off = struct.unpack('>h', ROM[base + i*2: base + i*2 + 2])[0]
        t = base + off
        if t <= 0 or t >= len(ROM) or t & 1:
            break
        if t < end and t > base:
            end = min(end, t)
        targets.append(t)
        i += 1
    tables.append((site, base, len(targets)))
    return targets

while queue:
    a = queue.popleft()
    while a not in code and a < len(ROM):
        ins = next(md.disasm(ROM[a:a+10], a, 1), None)
        if ins is None:
            unresolved.append((a, 'BAD DECODE'))
            break
        m, ops = ins.mnemonic, ins.op_str
        code[a] = (ins.size, m, ops)
        nxt = a + ins.size
        mb = m.split('.')[0]
        if mb in ('rts', 'rte', 'rtr'):
            break
        if mb in ('bra', 'jmp', 'bsr', 'jsr') or COND.match(m):
            tgt = ops if mb in ('jmp','jsr') else ops.split(', ')[-1]
            mm = ABS.match(tgt)
            if mm:
                add(int(mm.group(1), 16), mb in ('bsr', 'jsr'))
            else:
                pm = PCIDX.match(tgt)
                prev = code.get(a - 4)
                if pm and prev and prev[1] == 'move.w' and prev[2].startswith(tgt + ', '):
                    for t in word_table(int(pm.group(1), 16), a):
                        add(t, mb == 'jsr')
                else:
                    unresolved.append((a, f'{m} {ops}'))
            if mb in ('bra', 'jmp'):
                break
            if mm and int(mm.group(1), 16) in INLINE_TEXT:
                p = nxt
                while ROM[p] < 0x80 or ROM[p] == 0x80:
                    p += 1
                nxt = (p + 2) & ~1
                add(nxt)
                break
        a = nxt


# --- speculative pass: immediates and lea targets that look like code
def plausible(x):
    if x & 1 or x < 0x200 or x >= len(ROM): return False
    n = 0; a = x
    while n < 400:
        ins = next(md.disasm(ROM[a:a+10], a, 1), None)
        if ins is None: return False
        n += 1
        mb = ins.mnemonic.split('.')[0]
        if mb in ('rts','rte','jmp','bra'): return n >= 4
        if mb in ('illegal','trap','reset','stop','chk','divu','divs') and n < 6: return False
        a += ins.size
    return False
IMM = re.compile(r'#\$([0-9a-f]{3,8})|^\$([0-9a-f]{3,6})\(pc\)|^\$([0-9a-f]{3,6})\.l, a\d$')
base_n = len(code)
for rnd in range(6):
    seeds = set()
    for a, (sz, m, ops) in list(code.items()):
        if m.startswith(('move','lea','pea')):
            for g in IMM.findall(ops):
                v = int(next(x for x in g if x), 16)
                if 0x200 <= v < len(ROM) and v not in code and plausible(v):
                    seeds.add(v)
    if not seeds: break
    for v in seeds: add(v, True)
    while queue:
        a = queue.popleft()
        while a not in code and a < len(ROM):
            ins = next(md.disasm(ROM[a:a+10], a, 1), None)
            if ins is None: break
            m, ops = ins.mnemonic, ins.op_str
            code[a] = (ins.size, m, ops); nxt = a + ins.size; mb = m.split('.')[0]
            if mb in ('rts','rte','rtr'): break
            if mb in ('bra','jmp','bsr','jsr') or COND.match(m):
                tgt = ops if mb in ('jmp','jsr') else ops.split(', ')[-1]
                mm = ABS.match(tgt)
                if mm: add(int(mm.group(1),16), mb in ('bsr','jsr'))
                if mb in ('bra','jmp'): break
                if mm and int(mm.group(1),16) in INLINE_TEXT:
                    p = nxt
                    while ROM[p] < 0x80 or ROM[p] == 0x80: p += 1
                    nxt = (p + 2) & ~1
            a = nxt
    print(f'round {rnd}: seeds {len(seeds)} -> instructions {len(code)}')
covered = sum(s for s, _, _ in code.values())
print(f'instructions {len(code)}  bytes {covered}  subs {len(subs)}')
print(f'unresolved indirect: {len(unresolved)}')
for s, t in sorted(unresolved)[:80]:
    print(f'  {s:06X} {t}')
# code extent buckets
buckets = Counter(a >> 12 for a in code)
print('code by 4K page:', ' '.join(f'{k:03X}:{v}' for k, v in sorted(buckets.items())))
# hardware addresses referenced
hw = Counter()
for a, (s, m, ops) in code.items():
    for x in re.findall(r'\$([0-9a-f]{5,8})', ops):
        v = int(x, 16) & 0xFFFFFF
        if 0xA00000 <= v < 0xC00020:
            hw[v] += 1
print('hardware refs:', ' '.join(f'{k:06X}:{v}' for k, v in sorted(hw.items())))
mn = Counter(m for _, m, _ in code.values())
print('top mnemonics:', mn.most_common(30))
open(sys.argv[2], 'w').write('\n'.join(f'{a:06X} {m} {o}' for a, (s, m, o) in sorted(code.items())))
