// Visual Effects: small living things far behind stage 2, made of the game's own drawings, shrunk.
// Now and then a few of its chain snakes ($2F2) and a bomber ($30B) pass in the sky, behind both
// layers; and the boss's tentacles ($33D) reach out of the holes in the ruined towers on the far
// layer, behind all that is near. Scenery only: the game knows nothing of them.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace scenery {

// One picture, drawn here and laid in by the renderer (gpu_vdp.cpp): colours times cover. Rows 0-223
// are the sky's, by the screen (column 96 is the game's left edge); the rows from 224 the towers', by
// plane B's own pixels.
struct Picture {
    static constexpr int kW = 512, kSky = 224, kH = kSky + 512, kLeft = 96;
    std::vector<uint32_t> px = std::vector<uint32_t>((size_t)kW * kH);      // R, G, B, A in bytes
    int from[2] = {kH, kH}, to[2] = {0, 0};                                 // each part's rows drawn on
    uint32_t serial = 0;
};

// The picture for the stage's place now (null: none in view). `ticks`: frames played in it; `level`
// its palette's fade; `cam_x`, `cam_y` the camera, `far_x` the far map's column at the screen's left (or up to 32 before it).
// Stays as it is for the next few calls only.
const Picture* stage2(const uint8_t* rom, size_t rom_size, int ticks, float level, int cam_x, int cam_y, int far_x);

}  // namespace scenery
