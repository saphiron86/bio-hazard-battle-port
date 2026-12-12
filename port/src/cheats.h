// Cheats (the Cheats menu), as the Castle of Illusion port's. Invincibility, Infinite Lives and
// Infinite Continues patch the ROM in memory (main.cpp, kCheatPatches); Max Energy Seed Power
// holds the Power Star's power at full each frame.
#pragma once

struct Cheats {
    bool invincibility = false;
    bool infinite_lives = false;
    bool max_power = false;         // the Power Star's weapon always at full power (three seeds)
    bool infinite_continues = false;

    bool any() const { return invincibility || infinite_lives || max_power || infinite_continues; }
};
