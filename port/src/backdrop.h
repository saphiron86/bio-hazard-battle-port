// Visual Effects: a stage's still backgrounds with their dithering blended out (stage 3's clouds,
// mountains and far jungle, stage 6's destroyer, stage 7's sky). Each is made once, in the
// background, from the level's own maps in the player's ROM; the GPU renderer looks it up by a
// plane pixel's place in the level (docs/investigation.md, "Still backgrounds").
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace backdrop {

// A pixel: bits 0-7 the colour index it was made for plus 1 (0: left as drawn; a plane pixel of
// any other colour is too), 8-15 its tone along the path, 16-23 how much of it covers what lies
// behind, 24-31 how much darker it is (where that isn't 0, its own colour is only darkened).
struct Layer {
    int x0 = 0, y0 = 0, w = 0, h = 0;       // in the level map's pixels
    std::vector<uint32_t> px;
    int second = -1;                        // a drawn pixel's cover leaves this colour (else what lies behind)
};

// The tones run along `path`, colours of the palette from the first (0) to the last (255), so they
// follow its fades and flashes.
struct Picture {
    int stage = -1;
    int serial = 0;
    int path_length = 0;
    uint8_t path[8] = {};
    int repeat = 64;                        // left of the level's start: how far in it is repeated from
    bool lava = false;                      // stage 4's lake: other meanings, see stage4 in backdrop.cpp
    float rows[16][16] = {};                // (its surface: how much of colours 48-63 map rows 168-183 hold)
    bool veil = false;                      // a sprite behind the first map's clouds shows through by their cover
    Layer layer[2];                         // the level's first map ($FFF1BC) and its second ($FFF1C0)
};

// What a frame shows: the picture, and from where in the level its maps' 512 pixels are held.
struct Shown {
    const Picture* picture = nullptr;
    int from[2] = {};
    float light = 0;                        // the lava's (0: none here), pulsing with its colours
    float time = 0;                         // (the game's frames, for its flow)
    int camera = 0;                         // ($FFF22A)
};

// Stage `stage`'s picture (1, 2, 3, 5 and 6 have one), its maps and tile art at `map` and `art` in the
// ROM, `vram` the 64 KB of video memory. Called once a frame: the first call for a stage starts
// making it; null until it is ready (`wait`: waits for it).
const Picture* get(int stage, const uint8_t* rom, size_t rom_size, const uint32_t map[2], uint32_t art,
                   const uint8_t* vram, bool wait);
bool has(int stage);

}  // namespace backdrop
