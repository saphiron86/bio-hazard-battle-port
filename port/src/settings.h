// Menu settings remembered between runs, in settings.ini in the user's app data folder
// (on Windows %APPDATA%\BioHazardBattle\Port\settings.ini; on Linux
// ~/.local/share/BioHazardBattle/Port/settings.ini). As the Castle of Illusion port's
// settings.h, with the settings this port has so far.
#pragma once

#include <string>

#include "display.h"
#include "cheats.h"

// The settings the Mode menu switches together (as CoI's Quick Settings): Widescreen (the Wide
// Play Area comes with it), No Slowdown, Twin-Stick, Smooth Scrolling, Extra Sound Channels,
// Surround, Clear FM, Clean PSG, Model 1 Low-Pass (on in Classic only: the console's sound), Smooth Animations,
// Lighting Effects and Dark Cave.
// The upscalers, scanlines, the CRT shader and the volumes are free in every mode.
struct Look {
    bool widescreen = true;
    bool no_slowdown = true;
    bool smooth_scroll = true;
    bool extra_channels = true;
    bool surround = true;
    bool twin_stick = true;
    bool clear_fm = true;
    bool clean_psg = true;
    bool low_pass = false;
    bool smooth_enemies = true;
    bool lighting = true;
    bool dark_cave = true;
    bool operator==(const Look& o) const
    {
        return widescreen == o.widescreen && no_slowdown == o.no_slowdown && smooth_scroll == o.smooth_scroll
            && extra_channels == o.extra_channels && surround == o.surround && twin_stick == o.twin_stick
            && clear_fm == o.clear_fm && clean_psg == o.clean_psg && low_pass == o.low_pass
            && smooth_enemies == o.smooth_enemies && lighting == o.lighting && dark_cave == o.dark_cave;
    }
    bool operator!=(const Look& o) const { return !(*this == o); }
};

// Mode: Modern (the default: every one on), Classic (the original game: every one off), Custom
// (the player's own choices, as they were when Modern or Classic was last picked).
enum class Mode { Modern, Classic, Custom };
Look mode_look(Mode mode);

struct Settings {
#if defined(__linux__) && !defined(__ANDROID__)
    bool fullscreen = true;     // Steam Deck and Linux desktops start fullscreen
#else
    bool fullscreen = false;    // Windows starts in a window
#endif
    int scanlines = 0;          // percent: 0 (off), 25, 50, 75 or 100
    int hqx = 1;                // hqx scale: 2, 3 or 4; 1 = off; kCleanEdge = cleanEdge
    float clean_edge_line_width = 1.0f;     // cleanEdge's line width, 0.45-1.14
    bool widescreen = true;     // Video > Widescreen: 400 x 224 instead of the console's 320
    int debug_ship = 0;         // Debug > Ship Type: the Bioship Stage Select picks (0-3, stages.h)
    Cheats cheats;              // the Cheats menu
    bool no_slowdown = true;    // Enhancements > Gameplay > No Slowdown
    bool smooth_scroll = true;  // Enhancements > Graphics > Smooth Scrolling (with the GPU renderer)
    bool smooth_enemies = true; // Enhancements > Graphics > Smooth Animations (smooth_enemies.h)
    bool lighting = true;       // Enhancements > Graphics > Lighting Effects (lights.h; the GPU renderer's only)
    bool dark_cave = true;      // Enhancements > Graphics > Dark Cave (stage 4 in the dark; lights.h)
    bool twin_stick = true;     // Enhancements > Gameplay > Twin-Stick (main.cpp's kTwinStickPatches)
    bool clear_fm = true;       // Enhancements > Audio > Clear FM, Clean PSG, Model 1 Low-Pass (sound.h)
    bool clean_psg = true;
    bool low_pass = false;
    bool extra_channels = true; // Enhancements > Audio > Extra Sound Channels (sound.h)
    bool surround = true;       // Enhancements > Audio > Surround: Auto (5.1 or 7.1 when the device has them) or Off
    int surround_lfe = 80;      // Surround > LFE Low-Pass, Hz: 80 or 120
    int mode = 0;               // the Mode menu's choice (Mode); changing a Look setting by hand makes it Custom
    Look custom;                // Custom's settings, kept while Modern or Classic is in use
    bool vsync = true;
    bool show_fps = false;
    bool show_camera = false;   // Debug > Show Camera Position
    bool gpu_renderer = true;   // Debug > GPU Renderer (the CPU's when OpenGL 3.3 can't run it)
    int menu_size = 0;          // Video > Menu Size: 0 Auto (bigger on 4K), else percent (menu.cpp)
    int color_vision = 0;       // Video > Color Vision Deficiency: 0 off, 1 protanopia, 2 deuteranopia, 3 tritanopia (color_vision.h)
    int color_vision_strength = 100;    // its strength, percent: 25, 50, 75 or 100
    int save_slot = 1;          // Game > Save Slot: the save state slot Save and Load use (1-5)
    bool check_for_updates = true;  // Game > Check for Updates (GitHub's releases, at start-up)
    int master_volume = 100;    // Game > Volume > Master, in percent
    int music_volume = 100;     // Game > Volume > Music
    int effects_volume = 100;   // Game > Volume > Sound Effects
    int mouse_sensitivity = 30; // Game > Mouse Sensitivity: Twin-Stick's mouse aim, percent (window.cpp)
    int stick_deadzone = 40;    // Game > Stick Deadzone: how far a stick goes before it counts, in percent (bindings.h)
    // Game > Controls...: the bindings are bindings.h's g_bindings, saved with these.
    CrtSettings crt;
};

// The Look part of the settings, and setting it.
Look look_of(const Settings& settings);
void set_look(Settings& settings, const Look& look);

// Reads the settings file. A missing file or unknown keys leave the defaults in place. If the
// Look settings don't match the mode's (a file from before modes, or edited), the mode is Custom.
Settings load_settings();

// Writes all settings; prints a warning if the file can't be written.
void save_settings(const Settings& settings);
// The settings file's lines, as they are now.
std::string settings_text(const Settings& settings);

// The folder that holds the settings file, ending in a slash (empty if there is none).
// BHB_SETTINGS_DIR (testing): another folder in its place, which must exist.
std::string settings_folder();
