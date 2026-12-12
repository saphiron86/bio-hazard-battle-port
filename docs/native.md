---
title: Native code
parent: Technical notes
nav_order: 1
---

# Native code

The game's 68000 code runs as machine code that `bhb` translates from your ROM as it starts: 1,983 functions, about 27,000 instructions, in about a third of a second. The translator carries no game code, only lists of addresses (`config/recomp*.txt`).

Each scanline's share of the code runs natively, interrupts and exceptions included. The Musashi interpreter is the fallback for anything not translated, and `--no-native` runs everything on it.

## What this game needed

- **The program counter's top byte.** The vectors carry their own number in the top byte, so the vertical blanking interrupt runs at `$1E007BB8`. The 68000 ignores that byte, but it ends up in every return address on the stack, so translated code keeps it.
- **Data after calls.** The text printer reads its string from just after the call and returns past it. The translator's config marks such routines.
- **Decimal arithmetic.** The score uses the 68000's BCD instructions, flags included.

`tools/native_sweep.py` runs scripted scenarios over every stage, ship and level, two players and the ending, on the interpreter and on translated code. All 61 gave the same machine state on every frame.

## Patches

Features that change how the game plays are small patches to the ROM in memory, put in and taken out between frames: the Wide Play Area, Twin-Stick, Extra Sound Channels and the cheats. Your ROM file is never changed. New routines go in the ROM's unused space, and each set carries a word that keeps the game's own start-up checksum right. Classic mode has none of them.

The cheats and Twin-Stick are left out of the attract demo. It replays recorded button presses, so it only plays out properly as it was recorded.

## No Slowdown

Each frame the game moves its objects, builds its sprite list and then waits for vertical blanking. In busy scenes the work doesn't fit in a frame, and the game updates every other frame: half speed.

With No Slowdown, when vertical blanking comes and the game isn't waiting yet, the 68000 is given the extra time it needs first. The picture is already drawn and the sound chips don't run meanwhile, so to the game it is simply a faster processor, and the music keeps its tempo.

The same goes for loading. The game turns interrupts off while it unpacks some of its graphics, and its music, which runs from the interrupt at each vertical blanking, stops until it is done: the title theme halts for 5 frames as the Sega logo gives way to the title screen. With No Slowdown the loading gets the extra time too, and the music plays on. Without it, the pause is there as on the console.
