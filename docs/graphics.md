---
title: Drawing the picture
parent: Technical notes
nav_order: 4
---

# Drawing the picture

## The GPU renderer

The console's picture is drawn on the graphics card. As each line is reached, the port records what the video chip would read: its registers, scroll, colours and sprites, and the parts of video memory that changed. One shader then draws every pixel.

The CPU can draw the same picture, and does if OpenGL 3.3 isn't available. The visual enhancements (Smooth Scrolling, Smooth Animations, Visual Effects, Dark Cave and the upscalers) need the GPU renderer: with the CPU drawing, they are off and greyed out in the menu, and come back with the GPU renderer. `--gpu-vdp-check` draws every frame both ways and compares them. Over about 102,000 frames, covering every stage, the titles, the credits and the ending, none differed.

## Smooth Scrolling

The game scrolls in whole pixels, so a background moving half a pixel a frame really moves 1, 0, 1, 0, which shows as judder on a big screen. Smooth Scrolling works out each layer's real speed from its recent movement and draws it at the fraction of a pixel where it should be. The picture is drawn eight times as wide to make room for those fractions.

Sprites that belong to the level move with it. The ship, its shots and most enemies are placed on the screen rather than in the level, so they are left alone and never wobble against it.

## Upscalers with Smooth Scrolling

hqx and cleanEdge need whole game pixels, so they can't work on that wide picture. With either on, each frame is drawn as separate layers at whole pixels. Each layer is enlarged by itself, then moved by its fraction as they are stacked. The GPU renderer draws all eight layers in one pass; `--gpu-layers-check` also draws them on the CPU and compares every layer of every frame.

## Smooth animations

Some large enemies hold each drawing for several frames while they move every frame, so they seem to jerk from pose to pose. For most of them the game's memory says exactly where between two drawings each one is: the rail gunner's barrel keeps its true aim, the centipede's, worm's and serpent's heads their direction or phase (which the rest of the body follows), and the palm trees and dragonflies how far into the drawing they are. Smooth Animations draws that pose every frame in place of the game's sprite.

- The **rail gunner's** barrel is turned the rest of the way from the nearest drawing.
- The **centipedes**, **palm trees** and **dragonflies' wings** are morphed between the two nearest drawings. How each part of a drawing moves into the next was worked out once and is kept in the port as motion data. That data has no pictures in it: the drawings themselves are always read from your ROM.
- The **dragonflies' tails** slide each column of the wave to its in-between height.
- The **winged worms'** see-through wings are rebuilt row by row between drawings, with the white glint as real transparency.
- **Stage 7's winged worm** is morphed the same way: its beating wing, each segment's swinging leg and the swaying tail. The wing's checkered dither is blended into real see-through green, and its highlights into smooth shading.
- The **finned serpent's** fins sweep round their balls, its head turns, and its tail turns right round with its markings moving over the surface.
- The **crab-walker** is different: the game moves each of its pieces only every few frames, so there is no pose in between to read. Its pieces are shown four frames late, gliding from step to step, with the legs kept joined at the knee and the swinging arm turning at the elbow. The crab itself is where the game has it; only the picture lags.

- The **small enemies that turn** (homing missiles, small jellyfish and stage 8's viruses) are turned to their true heading, instead of the nearest of a few drawings.
- The **bees**, **green bats**, **squids**, **worms** and the **shell flyers' tails** follow a line or a wing's bone traced through the drawings, which keeps shapes only a pixel or two wide whole.
- **Stage 4's slime**, its drops and the **pink columns** are morphed by their outlines.

The pictures are drawn at the game's own resolution, so they work with every display option.

## Frame pacing

With V-Sync on a 60 or 120 Hz display, the game runs exactly one frame per 60th of a second's refreshes, and the sound is resampled by the tiny difference from the console's 59.92 Hz. At rates that don't divide evenly, such as 144 or 165 Hz, the port times two pictures per game frame itself, which is even on a G-Sync or FreeSync display.
