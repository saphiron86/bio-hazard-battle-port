// Smooth Animations (Enhancements > Graphics, on in Modern): large enemies the game animates
// with a few drawings are shown with a new pose every frame instead, made from the game's own
// drawings (read from the ROM) with motion data kept here (pivots, angles, how the drawings
// move into each other). Display only: the game's code, RAM and timing are untouched. The
// pictures are the VDP's overlays (Vdp::overlays), drawn in place of the enemy's own sprites.
// See docs/investigation.md, "Smooth enemy animation".
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

class Vdp;

namespace smooth_enemies {

void set_timing(bool on);      // --smooth-time: the cost printed (as BHB_SMOOTH_TIME=1)
void set_enabled(bool on);
bool enabled();

// When the game's sprite builder has just left a new table (main.cpp's check_sprite_builder):
// `owners` gives the object (RAM address) of each of its entries from `first` on (the entries
// before it are the header), `count` entries in all. The objects are as the builder saw them.
void table_built(const uint8_t* ram, const uint8_t* rom, size_t rom_size, const std::vector<uint16_t>& owners,
                 int first, int count);

// When that table is sent to the VDP (it shows from the next frame).
void table_sent();

// Before a frame's lines are drawn: the overlays and hidden sprites for the table shown.
void apply(Vdp& vdp);

// Forget everything (a reset, a loaded state).
void clear();

// A drawing read from the ROM (as the sprite builder reads it): its pixels counted by colour
// index (0-15), the centre of its pixels from the object's origin (unflipped) and its size.
// False if it has no pixels. (For lights.h: a light's colour and place.)
bool drawing_stats(const uint8_t* rom, size_t size, int index, int count[16], float& cx, float& cy, int& w, int& h,
                   float* left = nullptr);

// The same drawing's colour indices, w x h from (left, up) left of and above the object's origin.
// False if it has no pixels.
bool drawing_pixels(const uint8_t* rom, size_t size, int index, int left, int up, int w, int h, uint8_t* out);

}  // namespace smooth_enemies
