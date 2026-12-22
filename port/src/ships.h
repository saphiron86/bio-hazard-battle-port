// Visual Effects: the Bioships drawn smoothly. The game has five drawings of a ship's roll, though
// it keeps the tilt ($4A of the ship's object) much finer, and two to four of each ship's idle;
// here each frame has a pose of its own, worked out from those drawings (read from the player's
// ROM). Orestes' sails, which the game draws every other frame, are see-through and glow; so
// does Hecuba's vent, its dots a plume. Display only. See docs/investigation.md.
#pragma once

#include <cstddef>
#include <cstdint>

namespace ships {

constexpr int kWidth = 76, kHeight = 52;            // a picture, with room for the glow
constexpr int kLeft = 38, kUp = 26;                 // its top left from the ship's origin

// False if the ROM's drawings aren't as expected (then the ships stay as the game draws them).
bool usable(const uint8_t* rom, size_t rom_size);

// Which ship (0-3: Orestes, Electra, Hecuba, Polyxena) has `first` as its first drawing; -1: none.
int which(int first);

// The game's own choice of drawing (0-9) at a tilt ($4A, $10-$4F0) and the counter $F1F3.
int drawing(int ship, int tilt, int clock);

// The pose's picture, in the 16 colours of the ship's palette line (0xAARRGGBB): RGBA, the colour
// already times the cover; light alone (a glow) has colour and no cover. False if the ROM has none.
bool draw(const uint8_t* rom, size_t rom_size, int ship, int tilt, int clock, const uint32_t* colors, uint8_t* rgba);

// The hull as the air meets it, for stage 1's plasma sheath: how far (pixels from the ship's origin)
// it reaches along the way it falls, (kFallX, kFallY), a ship that faces right, at kUnder places
// across, kUnderStep apart about the origin and growing towards the tail; softened, and
// rounded towards a bow over the whole ship (the air is pushed ahead of it, no outline), falling away
// past the ends (`nose`, `tail`: across); `most`: the farthest it reaches. False before usable() has been true.
constexpr float kFallX = 0.3872f, kFallY = 0.9220f;
constexpr int kUnder = 40;
constexpr float kUnderStep = 2.0f;
struct Underside {
    float reach[kUnder];
    float nose, tail, most;
};
bool underside(int ship, int tilt, Underside& out);

}  // namespace ships
