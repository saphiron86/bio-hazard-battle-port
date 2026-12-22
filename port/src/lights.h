// Lights from the game's objects, for the GPU renderer's lighting (gpu_vdp.h's light pass;
// Enhancements > Graphics > Visual Effects and Dark Cave). Shared by every lighting effect:
//
// - Visual Effects (--glow): shots and bullets glow in their own colours; explosions flash and
//   throw sparks that cool to embers; a shot hitting throws a few sparks; in stage 1 the Bioship
//   glows with the heat of the descent through the atmosphere (a plasma sheath).
//   Some creatures glow softly (stage 5's jellyfish and see-through fish, stage 4's crystals),
//   and stage 4's crystal caves glow from their own colours, with glints on the crystals' points
//   (a plane glow: drawn by the GPU renderer from plane A's pixels, see PlaneGlow).
// - Dark Cave (--dark-cave): stage 4 in the dark, lit by a light round each Bioship, the Power
//   Star, every light above and a faint one on each enemy (so none is hidden; the boss more).
//
// The lights are found in the object RAM, not in the picture: when the game's sprite builder
// leaves a new table (main.cpp's check_sprite_builder), every object is looked at as the builder
// saw it, and those whose drawing (+$26, the first drawing of their set) is in the table of light
// kinds give a light at the centre of their drawing's pixels, its colour taken from the drawing's
// own pixels in the palette as shown. The lights go with that table to the VDP (table_sent), so
// they move with the sprites they belong to. The sparks and embers are the port's own, moved each
// table; they start afresh after a reset or a loaded state. See docs/investigation.md, "Lighting".
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "backdrop.h"
#include "scenery.h"

namespace lights {

// What gives the light.
enum Kind : uint16_t {
    PlayerShot = 1,         // the plasma beam, the Plasma Wall, every Power Star weapon
    Muzzle = 2,             // the Power Star's flash as it fires, the Plasma Wall's charge
    Spark = 4,              // a player's shot hitting ($00F194), and the sparks it throws
    EnemyShot = 8,          // enemy bullets, bolts and missiles
    Explosion = 16,         // explosions' clouds, and their sparks and embers
    Ship = 32,              // the Dark Cave's light round a Bioship and the Power Star (no glow)
    Enemy = 64,             // the Dark Cave's faint light on every other object (no glow)
    Sheath = 128,           // stage 1's plasma sheath round a Bioship (a shape of its own)
    Creature = 256,         // a creature's soft glow (jellyfish, see-through fish, crystals)
    Beam = 512,             // a great beam (stage 6's destroyer)
};

// A light: a round light at (x0, y0), or a line of light from (x0, y0) to (x1, y1) (a row of
// tiles: the Spin Laser), in game pixels from the console's picture's top left (the strips are
// below 0 and past 320). r, g, b: the glow's colour, premultiplied by its strength (0-1 each,
// may go over 1); `light`: how far it lights the dark (the Dark Cave; 0-1). A Sheath is drawn
// as its own shape: its bow at (x1, y1) facing away from (x0, y0), its streaks back to there,
// `radius` its size, `time` the frame (its flicker); with `ship` 0-3 (ships.h) its bow follows that
// Bioship's underside at `tilt`, the ship's origin at (ox, oy).
struct Light {
    float x0, y0, x1, y1;
    float radius;
    float r, g, b;
    float light = 0.0f;
    float time = 0.0f;
    uint16_t kind = 0;
    int16_t ship = -1, tilt = 0;
    float ox = 0.0f, oy = 0.0f;
};

// A glow from a plane's own pixels (stage 4's crystal caves): plane A's pixels whose colour index
// (0-63) is in `mask`, at level x `lo` to `hi` (the picture's x plus `camera`, $FFF22A; faded in
// at the ends), shown in plane A (not covered) glow in their own colour times `gain`; pixels of colour
// `spark` that end a point (one neighbour of that colour at most) glint now and then.
struct PlaneGlow {
    bool on = false;
    uint32_t mask[2] = {};
    int spark = -1;
    int lo = 0, hi = 0, camera = 0;
    float gain = 0.0f;
    float time = 0.0f;
};

// The sky of stage 1's descent and of the ending's climb back to the mother ship, its dithering
// blended out: plane B's sky picture (palette line 3, colours 50 and 57-63) as a smooth gradient,
// the clouds (colour 55: sprites, and plane A's, which are in front of the ships) as soft ones,
// the starfield's dust (colour 60) as a haze. And in space above it an aurora.
struct Sky {
    bool on = false;
    bool starfield = false;     // the planes show the starfield (stage 1's start), not the sky
    bool cloud_a = false;       // plane A's colour 55 is clouds (else the mother ship's grey)
    float aurora = 0.0f;        // how bright (0: none)
    float shift = 0.0f;         // how far up the picture it has moved, pixels
    float time = 0.0f;
};

// Colours the game steps through a table, shown moving evenly instead (stage 4's lava and its
// crystal caves): where a line shows `from` for palette colour `index`, it shows `to`.
struct SmoothColor {
    int index;
    uint32_t from, to;      // 0xAARRGGBB
};

// Visual Effects (the glow, sparks and embers, the sheath, the sky, the still backgrounds) and Dark Cave, each on its own;
// the lights are found while either is on.
void set_lighting(bool on);
void set_dark_cave(bool on);
bool enabled();
bool lighting();                // (Visual Effects on)
// How Visual Effects draws a drawing (an object's +$26) its own way: 0 not; 1 blended, its dots
// made to be seen through (the Bond's burst as it hits, $00F7C2); 2-4 the Spin Laser's beam
// ($00EFC6) at power 1-3, as a double helix; 5 and 6 the Power Star with it, and its flash
// (power_star.h); 7 stage 6's clouds ($01257E), blended as 1 but apart from it and a little fuller.
int own_drawing(int first);

// When the builder has just left a new table: `ram` the 68000's 64 KB, `colors` the 64 colours
// as shown (Vdp::color: 0xAARRGGBB), `margin` the pixels shown past each side of the console's 320.
// (`playing`: the stage in play, 1-8, or 0; `shown`: that, or the stage still shown as it fades out
// after it; `score_bar`: whether the score bar is up.)
void table_built(const uint8_t* ram, const uint8_t* rom, size_t rom_size, const uint32_t* colors, int margin,
                 int playing, int shown, bool score_bar, const uint8_t* vram);
// When that table is sent to the VDP (in vertical blanking): its lights are shown with it.
void table_sent();
// Before a frame's first line: the lights of the table the VDP shows in it. (The table sent at
// the end of a frame shows only in the next, so the lights wait for it too.)
void frame_start();
// The lights of the frame drawn, and how dark it is (the Dark Cave: 0 none, 1 dark; it fades
// in at stage 4's start and out at its end).
const std::vector<Light>& shown();
float shown_darkness();
const PlaneGlow& shown_plane_glow();
const Sky& shown_sky();
const std::vector<SmoothColor>& shown_colors();
const scenery::Picture* shown_scenery();        // (stage 2's far creatures: scenery.h; null: none)
const backdrop::Shown& shown_backdrop();       // (Visual Effects' still backgrounds: backdrop.h)
void wait_for_backdrops(bool wait);             // (headless: a frame's picture never depends on the time)
// The light left where none falls in the dark (the composite's ambient).
constexpr float kAmbient = 0.2f;
// Forget them (a reset, a loaded state): the sparks and embers too.
void clear();

}  // namespace lights
