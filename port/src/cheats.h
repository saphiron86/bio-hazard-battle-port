// Cheats (the Cheats menu), as the Castle of Illusion port's. Invincibility, Infinite Lives,
// Infinite Continues, Rapid Fire, Fast Movement and Fast Plasma Wall Charge patch the ROM in
// memory (main.cpp, k...Patches); Max Energy Seed Power holds the Power Star's power at full
// each frame.
#pragma once

struct Cheats {
    bool invincibility = false;
    bool infinite_lives = false;
    bool max_power = false;         // the Power Star's weapon always at full power (three seeds)
    bool infinite_continues = false;
    bool rapid_fire = false;        // four times the autofire rate and shots on screen
    bool fast_movement = false;     // every Bioship 1.5 times as fast
    bool fast_charge = false;       // the Plasma Wall fully charged in 10 frames

    bool any() const
    {
        return invincibility || infinite_lives || max_power || infinite_continues || rapid_fire || fast_movement
               || fast_charge;
    }
};
