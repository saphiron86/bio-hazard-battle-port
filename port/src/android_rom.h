// Android: asks the player for their ROM with the system's file picker. See android_rom.cpp.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// The ROM kept in the app's private storage (rom/bhb.bin), or "" if there is none yet.
std::string android_kept_rom();

// Asks for the ROM until a file is chosen that is_expected accepts (or the player chooses to use
// one it doesn't), keeps a copy in the app's private storage and returns its path. "" if the
// player quits.
std::string android_pick_rom(const std::function<bool(const std::vector<uint8_t>&)>& is_expected);
