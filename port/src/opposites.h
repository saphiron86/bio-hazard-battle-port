// Left with right, or up with down: a D-pad can't hold both, but two keys can (or a stick and a
// D-pad), and the game's direction table ($00DA40) has no direction for them, so the ship stopped
// for as long as they overlapped. The one pressed last wins; let go of it and the other holds.
#pragma once

#include <cstdint>

#include "bus.h"

class Opposites {                                   // one player's, asked once a frame
public:
    uint8_t operator()(uint8_t held)
    {
        const uint8_t pressed = held & ~was_;
        was_ = held;
        out_ = one(one(held, pressed, BTN_LEFT | BTN_RIGHT, BTN_RIGHT), pressed, BTN_UP | BTN_DOWN, BTN_DOWN);
        return out_;
    }

private:
    uint8_t one(uint8_t held, uint8_t pressed, uint8_t both, uint8_t other) const
    {
        if ((held & both) != both)
            return held;
        uint8_t keep = pressed & both;              // pressed last
        if (keep == 0)
            keep = out_ & both;                     // neither is new: as it was
        if (keep == 0 || keep == both)
            keep = other;                           // both at once: either will do
        return (uint8_t)((held & ~both) | keep);
    }

    uint8_t was_ = 0, out_ = 0;
};
