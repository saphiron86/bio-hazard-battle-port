# Bio-Hazard Battle: PC port

> **AI disclosure:** This project was made with extensive use of AI. Most of the code, tools and documentation were written by Claude, Anthropic's AI coding assistant, under my direction: I chose the features, play-tested the changes and decided what went in. Expect the kinds of mistakes AI-written code can contain, and please report any you find in [Issues](https://github.com/saphiron86/bio-hazard-battle-port/issues).

An unofficial PC (Windows and Linux) and Android port of the US and European Sega Genesis release of *Bio-Hazard Battle* (1992), with a widescreen play area, twin-stick aiming, no slowdown, smoother scrolling and modern display and sound options.

**No game data is included.** This repository contains no ROM, graphics, sound, level data or game code. The port runs the game from your own dump of the cartridge.

**Based on the Castle of Illusion port:** much of this project's code was developed for my [Castle of Illusion PC port](https://github.com/saphiron86/castle-of-illusion-port), and modified here as this game needed.

**Documentation:** the [project site](https://saphiron86.github.io/bio-hazard-battle-port/) covers the [controls](https://saphiron86.github.io/bio-hazard-battle-port/controls.html) with pictures, [every setting](https://saphiron86.github.io/bio-hazard-battle-port/settings.html), the [stages and Bioships](https://saphiron86.github.io/bio-hazard-battle-port/stages.html), and the [technical notes](https://saphiron86.github.io/bio-hazard-battle-port/technical.html).

## Features

- **Classic mode:** the original game, exactly as it was on the console. The game's own code runs, translated to native code as it starts, and one key (F3) switches to it from the enhanced Modern mode. The display filters below stay yours to choose.
- **Widescreen you play in:** 400 x 224 (about 16:9), and the game is played across all of it. The ship flies into the extra 40 pixels on each side, and enemies show, shoot and can be shot there.
- **Twin-Stick:** aim the Power Star with a controller's right stick or the mouse while you fly, for one or two players.
- **No Slowdown:** busy scenes run at full speed.
- **Smooth Scrolling:** the backgrounds move in even steps, using fractions of a pixel.
- **Smooth Animations:** many of the enemies, from the giant centipede to the homing missiles, get a new pose every frame.
- **Visual Effects:** shots, explosions and glowing creatures light up the scene around them, skies, clouds and mountains are blended smooth in place of their dither, an aurora hangs over stage 1, and Dark Cave makes stage 4's caves dark but for that light.
- **Display options:** HQ2x-HQ4x and cleanEdge upscalers, scanlines, and a CRT shader with adjustable mask, glow and curvature.
- **Sound options:** effects on channels of their own so they don't cut off the music, 5.1 and 7.1 surround, cleaner FM and square-wave chips, and volume sliders.
- **Save states:** five slots, each with a picture.
- **Cheats:** invincibility, infinite lives and continues, full weapon power, rapid fire, fast movement and a fast Plasma Wall charge.
- **Controllers and touch:** remappable keyboard and controller buttons, with tabs of their own for Twin-Stick, and on-screen controls on Android.
- **Color Vision Deficiency settings:** recolour the game for protanopia, deuteranopia or tritanopia.
- **Screenshots:** F12 or the Share button saves a PNG.

## How to play

You need your own dump of the US/European release: a 1,048,576-byte (1 MB) `.bin`, `.gen` or `.md` file, SHA-1 `dca9d505302ce9ff1f98c4da95505139c7d3cafc`, CRC32 `95B0EA2B`. Download the latest release from the [Releases](https://github.com/saphiron86/bio-hazard-battle-port/releases) page, or [build the port](#building) yourself.

### Windows

1. Unzip `bhb-port-windows.zip` anywhere.
2. Put your ROM in the `rom` folder beside `bhb.exe`.
3. Start `bhb.exe`. F1, or a controller's View button, opens the menu.

### Linux

64-bit Linux with glibc 2.29 or later (SteamOS, Bazzite, Ubuntu 20.04 and newer, and most other current distributions) and OpenGL 3.3.

1. Unpack `bhb-port-linux.tar.gz` anywhere.
2. Put your ROM in the `rom` folder beside `bhb`.
3. Start `bhb`. It starts fullscreen; F11 switches to a window.

### Android

Android 7.0 or later, on a 64-bit phone with OpenGL ES 3.0.

1. Download `bhb-port-android.apk` on the phone and open it (Android asks you to allow installs from your browser or file manager first).
2. On first start, pick your ROM with the file picker. It is copied into the app, so it is asked for only once.
3. Play with the on-screen controls or a USB or Bluetooth controller. The menu button, or Back, opens the menu.

### Controls

| | Twin-Stick: keyboard and mouse | Twin-Stick: controller | Classic: keyboard | Classic: controller |
|---|---|---|---|---|
| Move | W, A, S, D | left stick or D-pad | arrows | left stick or D-pad |
| Aim | mouse | right stick | | |
| Fire (A) | left click or Space | RT | Z | X |
| Plasma Wall (B, C): hold | right click or Left Shift | LT or A | X or C | A or B |
| Start / Pause | Enter | Menu | Enter | Menu |

| | Keyboard | Controller |
|---|---|---|
| Port menu | F1 | View |
| Modern / Classic / Custom | F2 / F3 / F4 | |
| Save / load state | F5 / F7 | View + LB / View + RB |
| Screenshot | F12 | Share |
| Full screen | F11 or Alt+Enter | |
| Reset | Ctrl+R | |

These are the defaults, for player 1: Game > Controls... changes them. Twin-Stick is on in Modern, the mode the port starts in. [Controls](https://saphiron86.github.io/bio-hazard-battle-port/controls.html) has pictures, player 2's keys and how two players share the devices.

## Building

Requirements: CMake 3.20 or later, a C++20 compiler (the Visual Studio Build Tools on Windows) and Python 3.10 or later.

```
python tools/fetch_deps.py
cmake -S port -B build/port
cmake --build build/port --config Release --target bhb
```

The program is `build/port/Release/bhb.exe`. [Building the port](https://saphiron86.github.io/bio-hazard-battle-port/building.html) has more, with running it without a window for testing. [The disassembly](https://saphiron86.github.io/bio-hazard-battle-port/disassembly.html) describes the tools that make a byte-identical disassembly from your ROM.

## Legal

This is a fan project. It is not affiliated with, endorsed or sponsored by Sega. *Bio-Hazard Battle*, Sega and Genesis are trademarks of their respective owners, used here only to name the game this port runs. You must supply your own copy of the game; please do not ask for, or share, ROMs.

The project's own code is under the MIT License ([LICENSE](LICENSE)). Third-party libraries and their licences are listed in [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt) and on the [Credits](https://saphiron86.github.io/bio-hazard-battle-port/credits.html) page.
