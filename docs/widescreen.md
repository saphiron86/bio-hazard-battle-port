---
title: Widescreen
parent: Technical notes
nav_order: 3
---

# Widescreen

The console draws 320 x 224. The port draws 400 x 224, about 16:9: the original view with 40 more pixels on each side.

## Filling the strips

The game keeps its background planes filled well past the view, so most stages simply have more to show. The level in the strips is drawn from the stage's own map, so it doesn't come in column by column at the edges. A few places end exactly where the console's screen did, and need rules of their own:

- **Stage 1's mothership** is drawn in exactly 40 columns, so the right strip mirrors its last pixels to carry the hull on. The ending uses the same picture and the same rule.
- **Stage 1's starfield** repeats at a distance that doesn't show the same stars twice.
- **Stage 3's boss,** the hollow tree, is cut off at the edge of the console's view, so its trunk is mirrored about the hollow to close it.
- **Stage 8's final arena** has its walls at the console's edges. They are moved out to the edges of the wide screen.

## The Wide Play Area

Showing more isn't enough: the game itself only counts objects as on screen inside its 320 pixels. Outside them, enemies can't shoot or be hit, and the ship can't follow. So with Widescreen on, a set of patches lets the game be played across all 400:

- The ship's limits and the test for what is on screen reach the new edges.
- Every weapon reaches the right edge. The Plasma Wall and the Spin Laser had their own stopping points at the console's edge, and the Seeker Laser only looked for targets inside it.
- Stage 4's swinging pods are made a little sooner so that they come in from the edge, and stage 6's beam goes on to the left edge.

Enemies still arrive when they always did: the game makes them at the same moments, so they reach the original view at the same time as on the console.

`--wide` gives the wide picture with the console's own play area, and `--wide-play` the Wide Play Area, in runs without a window.
