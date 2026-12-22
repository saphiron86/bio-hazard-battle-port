// Visual Effects: the Power Star's smooth roll with the Spin Laser ($124-$127), and the flash
// round it as the laser fires ($128-$12A). The game has four drawings of the roll, 8 frames each,
// and three of the flash, 4 frames each; here each frame has a pose of its own, worked out from
// those drawings (read from the player's ROM). Display only. See docs/investigation.md.
#pragma once

#include <cstddef>
#include <cstdint>

namespace power_star {

constexpr int kStar = 0x124, kFlash = 0x128;        // the first drawings
constexpr int kSize = 16, kColors = 8;              // a picture's pixels across and down
constexpr int kRoll = 32, kFlashFrames = 12;        // the poses: frames round the roll, and of the flash

// A pose's picture: for each pixel, how much of colours 0-7 of its palette line it holds (their
// sum its cover). Its top left is 8 left of and 8 above the object. Null if the ROM has none.
const float* star(const uint8_t* rom, size_t rom_size, int frame);
const float* flash(const uint8_t* rom, size_t rom_size, int frame);

// How far above drawing `index`'s sprite the pictures' top is.
int lead(int index);

}  // namespace power_star
