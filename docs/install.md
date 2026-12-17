---
title: Installing
nav_order: 2
---

# Installing

You need your own dump of the US/European release of the game. It is not included and can't be downloaded here.

| Hash  | Value                                      |
|-------|--------------------------------------------|
| Size  | 1,048,576 bytes (1 MB), any name ending in `.bin`, `.gen` or `.md` |
| SHA-1 | `dca9d505302ce9ff1f98c4da95505139c7d3cafc` |
| MD5   | `2d6764f7a96bb8b640a0d18102756ed2`         |
| CRC32 | `95B0EA2B`                                 |

The port runs the game as on an NTSC (60 Hz) console. Other releases of the game are not supported.

## Windows

The downloads are on the [Releases](https://github.com/saphiron86/bio-hazard-battle-port/releases) page.

1. Download `bhb-port-windows.zip` and unzip it anywhere.
2. Put your ROM in the `rom` folder beside `bhb.exe`.
3. Start `bhb.exe`. Press F1, or a controller's View button, for the menu, and F2, F3 or F4 for Modern, Classic or Custom.

The window is drawn with OpenGL 3.3, which any graphics driver from the last decade provides. Settings, save states and screenshots are kept in `%APPDATA%\BioHazardBattle\Port` (Debug > Open Settings Folder).


The [Controls](controls.md) page shows how to play with a controller, or with a keyboard and mouse.

## Linux

64-bit Linux with glibc 2.29 or later (SteamOS, Bazzite, Ubuntu 20.04 and newer, and most other current distributions) and OpenGL 3.3.

1. Download `bhb-port-linux.tar.gz` and unpack it anywhere.
2. Put your ROM in the `rom` folder beside `bhb`.
3. Start `bhb`. It starts fullscreen; F11 switches to a window.

Settings, save states and screenshots are kept in `~/.local/share/BioHazardBattle/Port`.

## Android

Android 7.0 or later, on a 64-bit phone with OpenGL ES 3.0.

1. Download `bhb-port-android.apk` on the phone and open it (Android asks you to allow installs from your browser or file manager first).
2. On first start, pick your ROM with the file picker. It is copied into the app, so it is asked for only once.
3. Play with the on-screen controls or a USB or Bluetooth controller. The menu button, or Back, opens the menu.

The on-screen controls follow the mode. In Twin-Stick, the left stick moves, the right stick aims and fires while it is pushed, and the Wall button beside it holds the Plasma Wall; in Classic, Fire and Charge buttons take the right stick's place. Outside a stage (the title, its menu, Options and Player Select) they become a D-pad, a Select button and Start, and in Twin-Stick tapping a menu item picks it. A controller's input hides them, and a touch shows them again.
