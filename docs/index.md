---
title: Home
nav_order: 1
---

# Bio-Hazard Battle: PC port

An unofficial PC port of the US and European Sega Genesis release of *Bio-Hazard Battle* (1992), with a widescreen play area, twin-stick aiming, no slowdown, smoother scrolling and modern display and sound options.

> **AI disclosure:** This project was made with extensive use of AI. Most of the code, tools and documentation were written by Claude, Anthropic's AI coding assistant, under my direction: I chose the features, play-tested the changes and decided what went in. Expect the kinds of mistakes AI-written code can contain, and please report any you find in [Issues](https://github.com/saphiron86/bio-hazard-battle-port/issues).

**No game data is included.** The repository contains no ROM, graphics, sound, level data or game code. The port runs the game from your own dump of the cartridge.

[Download the latest release](https://github.com/saphiron86/bio-hazard-battle-port/releases){: .btn .btn-primary }
[View on GitHub](https://github.com/saphiron86/bio-hazard-battle-port){: .btn }

## What it adds

- **Widescreen you play in:** 400 x 224, and the game is played across all of it. The ship flies into the extra 40 pixels on each side, and enemies show, shoot and can be shot there.
- **Twin-Stick:** aim the Power Star with the right stick or the mouse while you fly.
- **No Slowdown:** busy scenes run at full speed.
- **Smooth Scrolling:** the backgrounds move in even steps, using fractions of a pixel.
- **Smooth Animations:** many of the enemies, from the giant centipede to the homing missiles, get a new pose every frame.
- **Visual Effects:** shots, explosions and glowing creatures light up the scene around them, and skies, clouds and mountains are blended smooth in place of their dither.
- **Sound:** effects that no longer cut off the music, 5.1 and 7.1 surround, and cleaner sound chips.

## Don't want all of that?

**Classic** mode (F3) is the original game, as on the console.

## Playing

- [Installing](install.md): the ROM you need and setting up on Windows.
- [Controls](controls.md): the controller, keyboard and mouse, with and without Twin-Stick.
- [Settings](settings.md): the port's menu, every setting and what it does, and command-line options.
- [Stages and Bioships](stages.md): the eight stages, the four ships and what each Energy Seed gives them.

## For developers

- [Building the port](building.md)
- [The disassembly](disassembly.md): a byte-identical disassembly generated from your ROM, and the tracer.
- [Technical notes](technical.md): the translator, sound, widescreen, and drawing the picture.

## Legal

- [Credits and licences](credits.md)
