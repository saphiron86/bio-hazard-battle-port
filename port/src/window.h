// The playable window (SDL3 and OpenGL): the picture, the sound, keyboard and controllers, and
// the F1 menu. See window.cpp.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "cheats.h"

struct LayeredFrame;
struct GlowOverlay;
class Surround;

struct WindowHost {
    // Called once, when the window has given all its settings and before the first frame: the
    // game's code is translated for them here.
    std::function<void()> start;
    // Runs one frame with these controller buttons (Bus::buttons bits): the picture into
    // `pixels` (0xAARRGGBB, width = pixels.size() / 224) and the frame's sound, stereo, appended
    // to `audio`.
    std::function<void(uint8_t pad1, uint8_t pad2, std::vector<uint32_t>& pixels, std::vector<int16_t>& audio)> run_frame;
    // Game > Reset: the console's power switched off and on.
    std::function<void()> reset;
    // Save states, between frames: the machine as bytes, and loading them (false, with the
    // reason, if it can't: then nothing changes).
    std::function<std::vector<uint8_t>()> save;
    std::function<bool(const std::vector<uint8_t>&, std::string&)> load;
    // A state's time saved (seconds since 1970) and the stage it was saved in (1-8, 0: not in a
    // stage); false if it isn't one this port can load.
    std::function<bool(const std::vector<uint8_t>&, int64_t& time, int& stage)> state_info;
    // The stage being played now (1-8), 0 outside one: for screenshots' names.
    std::function<int()> stage;
    // In a game: a stage, or between two of them, where the Bioships still fly and fire.
    std::function<bool()> in_game;
    // The game is paused (Start in a stage: bit 7 of $FFF1FC), or in its attract demo: the window
    // doesn't hold the mouse.
    std::function<bool()> paused;
    // Debug > Show Camera Position: the stage's camera, level pixels.
    std::function<void(int& x, int& y)> camera;
    // Debug > Stage Select: a new game started at this stage (1-8), with the title screens run
    // through at once.
    std::function<void(int stage, int ship)> go_to_stage;
    // Debug > View Credits: the credits, started by the game's own code on the title screen
    // after a reset (entered at once, unseen).
    std::function<void()> go_to_credits;
    // Debug > Original Stage Select: the game's own hidden stage select screen, its code entered
    // the same way.
    std::function<void()> go_to_stage_select;
    // Debug > GPU Renderer: started or stopped with the window's OpenGL context current; returns
    // whether it draws now. frame_texture draws the last frame run on the GPU and returns its
    // texture (the frame's size), or 0 when the GPU renderer is off.
    std::function<bool(bool on)> set_gpu_renderer;
    std::function<unsigned(std::vector<uint32_t>& pixels)> frame_texture;
    // Video > Widescreen: frames 400 pixels wide (40 more each side) instead of 320.
    std::function<void(bool)> set_widescreen;
    // The Wide Play Area: played across all 400 pixels. The window keeps it on, so it comes with
    // widescreen (Video > Widescreen, Modern); off when the ROM isn't the one the patches are for.
    std::function<void(bool)> set_wide_play;
    std::function<bool()> wide_play_available;
    // Enhancements > Gameplay > No Slowdown: a late frame's work is finished before vertical blanking.
    std::function<void(bool)> set_no_slowdown;
    // Enhancements > Graphics > Smooth Scrolling (only asked for with the GPU renderer); and the
    // texels per game pixel across the last frame run had (4 with it on, else 1).
    std::function<void(bool)> set_smooth_scroll;
    std::function<void(bool)> set_smooth_enemies;   // Enhancements > Graphics > Smooth Animations
    std::function<void(bool)> set_glow;             // Enhancements > Graphics > Visual Effects (lights.h)
    std::function<void(bool)> set_dark_cave;        // Enhancements > Graphics > Dark Cave (lights.h)
    // The glow's composite: by the GPU renderer into its picture (`bake`: the CRT shader's way),
    // or by the display after upscaling, from glow_overlay (after frame_texture each frame).
    std::function<void(bool bake)> set_glow_bake;
    std::function<void(GlowOverlay&)> glow_overlay;
    std::function<int()> picture_scale;
    // Smooth Scrolling with an upscaler (hqx, cleanEdge; set before each frame): frames are drawn
    // as layers at whole pixels instead of the flat picture, and layered_frame gives the last
    // one (false: the last frame was flat).
    std::function<void(bool)> set_layered;
    std::function<bool(LayeredFrame&)> layered_frame;
    // The Cheats menu.
    std::function<void(const Cheats&)> set_cheats;
    // Game > Volume's Music and Sound Effects (percent), and Enhancements > Audio > Extra Sound
    // Channels.
    std::function<void(int music, int effects, bool extra)> set_audio;
    // Enhancements > Audio > Clear FM, Clean PSG and Model 1 Low-Pass.
    std::function<void(bool clear_fm, bool clean_psg, bool low_pass)> set_filters;
    // Surround: the sound also kept as its parts (music, effects), and those parts mixed for 6
    // or 8 speakers at the Master gain, appended to `out` (and let go).
    std::function<void(bool)> set_surround;
    // Enhancements > Gameplay > Twin-Stick, and a player's aim from now on: a direction (x, y;
    // y down). Without one, the last stays.
    std::function<void(bool)> set_twin_stick;
    std::function<void(int player, float x, float y)> set_aim;
    // Twin-Stick: the players (1 or 2) picked on the title menu since last asked; 0: none.
    std::function<int()> start_chosen;
    // Twin-Stick: the game's vertical menu, while one is up (its first item's X and Y in the
    // console's screen pixels, the items 16 apart; how many; the cursor), and moving its cursor.
    std::function<bool(int& x, int& y, int& count, int& cursor)> game_menu;
    std::function<void(int item)> game_menu_pick;
    // Twin-Stick: while Player Select is up, the player's cursor (0-3: the ships left to right,
    // top to bottom); -1 otherwise.
    std::function<int(int player)> player_select;
    // Twin-Stick: while Options is up, its cursor (0-3: Level, Lives, Sound Test, Exit); -1
    // otherwise.
    std::function<int()> options;
    // The attract sequence is up (the Sega logo, the title, the demo).
    std::function<bool()> attract;
    std::function<void(Surround&, float gain, std::vector<int16_t>& out)> mix_surround;
    int sample_rate = 0;
    double frame_rate = 0;      // the console's, for pacing
    // --surround 6|8 with the window (testing): that many channels whatever the device reports,
    // the device opened asking for them (so Windows gets them: a virtualizer such as Windows
    // Sonic or Dolby Atmos for Headphones can take them). Surround > Off still plays stereo.
    int force_surround = 0;
    double refresh_override = 0;    // --refresh HZ: the display taken to run at HZ (testing the pacing)
    bool pacing_log = false;    // --pacing-log: each second, pictures and game frames per picture (stderr)
    std::vector<int> shots;     // --shot-at FRAME: a screenshot (as the Screenshot key) once that many frames have run
};

// Runs until the window is closed; returns the exit code.
int run_window(WindowHost& host);
