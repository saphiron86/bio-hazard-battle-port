// The stages' and Bioships' names, from the game's instruction booklet (Debug > Stage Select and
// Ship Type, save slot labels).
#pragma once

constexpr int kStages = 8;
constexpr const char* kStageNames[kStages] = {
    "Reentry",              // 1
    "City Ruins",           // 2
    "Forest",               // 3
    "Bauxite Mine",         // 4
    "Oceania",              // 5
    "Flying Destroyer",     // 6
    "Biowar Lab Grounds",   // 7
    "Biowar Lab Core",      // 8
};

// The Bioships, in the Player Select screen's order (top left, top right, bottom left, bottom
// right): the value the game keeps at $FFF247 (player 1's ship).
constexpr int kShips = 4;
constexpr const char* kShipNames[kShips] = {"Orestes", "Electra", "Hecuba", "Polyxena"};
constexpr const char* kShipSpeeds[kShips] = {"fast", "slow", "fast", "slow"};
