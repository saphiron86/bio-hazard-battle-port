---
title: Drawing the picture
parent: Technical notes
nav_order: 4
---

# Drawing the picture

## The GPU renderer

The console's picture is drawn on the graphics card. As each line is reached, the port records what the video chip would read: its registers, scroll, colours and sprites, and the parts of video memory that changed. One shader then draws every pixel.

The CPU can draw the same picture, and does if OpenGL 3.3 isn't available. `--gpu-vdp-check` draws every frame both ways and compares them. Over about 102,000 frames, covering every stage, the titles, the credits and the ending, none differed.

## Smooth Scrolling

The game scrolls in whole pixels, so a background moving half a pixel a frame really moves 1, 0, 1, 0, which shows as judder on a big screen. Smooth Scrolling works out each layer's real speed from its recent movement and draws it at the fraction of a pixel where it should be. The picture is drawn eight times as wide to make room for those fractions.

Sprites that belong to the level move with it. The ship, its shots and most enemies are placed on the screen rather than in the level, so they are left alone and never wobble against it.

## Upscalers with Smooth Scrolling

hqx and cleanEdge need whole game pixels, so they can't work on that wide picture. With either on, each frame is drawn as separate layers at whole pixels. Each layer is enlarged by itself, then moved by its fraction as they are stacked.

## Frame pacing

With V-Sync on a 60 or 120 Hz display, the game runs exactly one frame per 60th of a second's refreshes, and the sound is resampled by the tiny difference from the console's 59.92 Hz. At rates that don't divide evenly, such as 144 or 165 Hz, the port times two pictures per game frame itself, which is even on a G-Sync or FreeSync display.
