// The translator in the port (port/recomp, from the Castle of Illusion port): the game's 68000
// code runs as machine code translated from the player's ROM at start-up, with Musashi for
// anything translated code can't run. Every frame is the interpreter's exactly: same memory,
// registers and cycles.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "state_io.h"

extern "C" {
#include "m68k.h"
}

namespace native {

// Translates `rom` with config/recomp.txt and the tracer's lists (built in). Returns false,
// with a message, if it can't; the interpreter then runs everything. `variant` names the ROM's
// patches (0: none; main.cpp's Modern gameplay patches): each variant is translated once and
// kept, so calling again with one seen before only switches to it. Only between frames.
bool init(const std::vector<uint8_t>& rom, std::string* error, int variant = 0);

// --no-native, or before init: Musashi only.
extern bool live;
// BHB_NATIVE_STRICT=1: the run stops (exit 3) wherever the interpreter would run an
// instruction of the game's, saying where and why.
extern bool strict;
extern int frame;                       // the frame being run, for messages

// One scanline's slice of 68000 time, as m68k_execute(cycles): returns the cycles used.
int cpu_execute(int cycles);
// A 68000 reset, as m68k_pulse_reset.
void cpu_reset();
// A register between slices, wherever it's kept.
uint32_t cpu_reg(m68k_register_t r);

// Save states: the 68000 (Musashi's registers, with translated code's written back first) and
// the reset cycles still to eat. Between frames only. load_cpu: false if the data is damaged.
void save_cpu(StateWriter& w);
bool load_cpu(StateReader& r);

// The instruction running (translated code's, or Musashi's previous PC).
uint32_t current_pc();

// The end-of-run report: how much was translated, what the interpreter ran.
void report();

}  // namespace native
