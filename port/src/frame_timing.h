// --frame-time (testing): where each frame's time goes, printed every 5 seconds (stderr; logcat
// on Android): the mean, the 99th percentile and the longest of each part, in milliseconds.
//
// CPU parts: the 68000 and the rest of the console (emulate), the VDP's lines (lines: drawn on
// the CPU, or captured for the GPU renderer), Smooth Animations (smooth), finding the lights
// (lights: lights.h), the sound's mix
// and queueing (sound), the GPU renderer's frame (gpu renderer: its CPU side), the upscaler,
// scanlines and menu (present: their CPU side), and the swap (swap: with V-Sync it waits there).
// Idle: the frame less the CPU work, the time to spare (in the swap or the window's own pacing). GPU: the GPU's own time for the frame's drawing (timer queries), when
// the driver has them. Frame: from one frame's start to the next.
#pragma once

#include <cstdint>

namespace frame_timing {

enum Part { Emulate, Lines, Smooth, Lights, Sound, GpuRenderer, Present, Swap, kCpuParts };

void set_enabled(bool on);
bool enabled();

// A part's time is added from construction to destruction (nothing when off).
struct Scope {
    explicit Scope(Part p);
    ~Scope() { stop(); }
    void stop();                            // (the time so far; nothing more after)
    Part part;
    uint64_t start;
};

void add(Part p, uint64_t ns);              // (taken back from the part it is inside: Emulate for
                                            // Lines, Smooth and Lights, Present for GpuRenderer)
void gpu_begin();                           // around the frame's GL drawing (needs the context)
void gpu_end();
void frame_done();                          // at each game frame's start: the last one's recorded

}  // namespace frame_timing
