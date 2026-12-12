---
title: The disassembly
nav_order: 7
---

# The disassembly

A disassembly of the game, generated from your ROM, that reassembles to a byte-identical copy.

The generated files are not in the repository: `python tools/disasm.py` writes them from your ROM and `config/`. Edit the config (names, regions, tracer directives), not the generated `.asm`. The hand-written `src/main.asm` and `src/header.asm` are tracked; the cartridge header itself is included from your ROM.

## Building the ROM

Requirements: Python 3.10+ and [Macroassembler AS](http://john.ccac.rwth-aachen.de:8000/as/) (`asl` and `p2bin`) in `tools/bin/`. To build AS from its official C source, unpack it and run:

```bash
python tools/build_asl.py path/to/asl-current
```

Then, in order:

```bash
python tools/romcheck.py
```

```bash
python tools/trace.py
```

```bash
python tools/disasm.py
```

```bash
python tools/build.py
```

The last one assembles `src/main.asm` and checks that the result is byte-identical to your ROM.

## What is disassembled

| Range | Contents | As instructions |
|-------|----------|-----------------|
| `$000200-$01BFFF` | The game | 97,256 of 114,176 bytes |
| `$0F9000-$0F9F9B` | The sound driver (68000) | 2,764 of 3,996 bytes |
| `$0FEF64-$0FF0A5` | The Z80's program | 306 of 322 bytes |

Everything else (the vectors and header, graphics, stage and music data) is included from your ROM as it is. Inside the regions, bytes the tracer has not reached as code are kept as `dc.b` data. Some code addresses are still plain numbers, so the source reassembles but its code can't be moved yet.

## Tracing code

The tracer follows code from the entry points in `config/`. Most of the game is reached through pointers held in RAM, which can't be followed by reading the ROM alone, so a sweep of scripted play (`python tools/coverage_sweep.py`, then `python tools/codemap.py`) records where each computed jump goes. The tracer also writes the translator's two lists, `config/recomp_functions.txt` and `config/recomp_sites.txt`: addresses only, no game code.
