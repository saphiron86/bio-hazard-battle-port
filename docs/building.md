---
title: Building the port
nav_order: 6
---

# Building the port

The port (`port/`) runs the game's 68000 code as native code from its own translator, with the Musashi interpreter alongside. It has its own VDP renderer, an SDL 3 window and a Dear ImGui menu. Sound runs the game's own code, with a Z80 core, ymfm for the YM2612 and a built-in SN76489 PSG.

It needs CMake 3.20 or later, a C++20 compiler (on Windows the Visual Studio Build Tools are enough) and Python 3.10 or later. The window is drawn with OpenGL 3.3.

## Windows

```bash
python tools/fetch_deps.py
```

```bash
cmake -S port -B build/port
```

```bash
cmake --build build/port --config Release --target bhb
```

Put your ROM in the repository's `rom/` folder, then run `build/port/Release/bhb.exe`. It looks for a `rom` folder beside `bhb.exe`, then in the current folder and up to three folders above it.

A Release build opens only the game window. Add `--console` to also show a terminal window with its messages.

## Making a release

`python tools/package_release.py` builds the port afresh and makes `releases/VERSION/bhb-port-windows.zip`, with the version set in `port/CMakeLists.txt`.

## Running without a window

With `--frames N`, `bhb` runs N frames with no window, for testing:

```bash
build/port/Release/bhb --frames 600 --capture 600 build/title.bmp --wav build/title.wav --state-hash build/hashes.txt
```

That saves frame 600's picture, the sound, and one hash of the machine's state per frame, so two builds can be compared frame by frame. `--help` lists every option.

## Checks

| Command | What it checks |
|---------|----------------|
| `python tools/native_sweep.py` | Every scripted scenario gives the same frames on the translator and the interpreter |
| `python tools/weapon_check.py --strict` | Every Bioship with every weapon and power stays in translated code |
| `python tools/test_attract_start.py` | Pressing Start in the attract demos leaves nothing of them on the title or Player Select |
| `bhb --frames N --gpu-vdp-check` | The graphics card and the CPU draw every frame the same |
