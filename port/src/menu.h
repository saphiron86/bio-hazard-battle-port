// The F1 menu: a Dear ImGui menu bar over the game, from the Castle of Illusion port's
// (menu.cpp there), with the items this port has so far.
#pragma once

#include <SDL3/SDL.h>

#include <string>

#include "display.h"
#include "cheats.h"

// A save slot's picture (Game > Save Slot's tooltips): an OpenGL texture, 0 for none.
struct SlotPicture {
    unsigned texture = 0;
    int width = 0, height = 0;
};

struct MenuState {
    bool fullscreen;
    CrtSettings* crt;           // edited in place by the CRT settings window
    int* scanlines;             // simple scanline strength in percent, edited in place
    int* hqx;                   // hqx scale (1 = off), edited in place
    float* clean_edge_line_width;   // edited in place
    bool* vsync;                // edited in place
    bool* show_fps;             // edited in place
    float fps, game_fps;        // frames shown and game frames run per second, for the counter
    // Save states (Game > Save, Load, Save Slot): the slot in use (1-5), each slot's line
    // (5), and why Save and Load are off now (nullptr: they aren't).
    int save_slot;
    const std::string* slot_labels;
    const SlotPicture* slot_pictures;   // (5) the game as each slot was saved
    const char* states_blocked;
    int* color_vision;          // Video > Color Vision Deficiency (0-3, color_vision.h), edited in place
    int* color_vision_strength; // its strength, percent, edited in place
    int* menu_size;             // Video > Menu Size: 0 Auto, else percent of the normal size; edited in place
    bool widescreen;            // Video > Widescreen, as it is now
    bool wide_play_available;   // the Wide Play Area's patches match the ROM (it comes with Widescreen)
    bool no_slowdown;           // Enhancements > Gameplay > No Slowdown, as it is now
    bool twin_stick;            // Enhancements > Gameplay > Twin-Stick, as it is set
    bool smooth_scroll;         // Enhancements > Graphics > Smooth Scrolling, as it is set
    bool smooth_enemies;        // Enhancements > Graphics > Smooth Animations, as it is set
    bool extra_channels;        // Enhancements > Audio > Extra Sound Channels, as it is set
    bool surround;              // Enhancements > Audio > Surround: Auto (true) or Off
    bool clear_fm, clean_psg, low_pass;   // Enhancements > Audio > Clear FM, Clean PSG, Model 1 Low-Pass
    int* surround_lfe;          // its LFE Low-Pass (80 or 120 Hz), edited in place
    int surround_channels;      // what plays now: 6 or 8 speakers, or 0 (stereo)
    int mode;                   // the Mode menu's choice (Mode in settings.h)
    int stage;                  // the stage being played (1-8), 0 outside one
    int* ship;                  // Debug > Ship Type (0-3), edited in place
    Cheats* cheats;             // the Cheats menu, edited in place
    bool* show_camera;          // Debug > Show Camera Position, edited in place
    int camera_x, camera_y;     // the stage's camera ($FFF22A, $FFF22E), shown while stage > 0
    bool* gpu_renderer;         // Debug > GPU Renderer, edited in place
    bool gpu_running;           // the GPU renderer draws now (it may not start)
    bool check_for_updates;     // Game > Check for Updates, as it is set
    const char* update_tag;     // a newer release's tag (nullptr: none found)
    bool lighting;              // Enhancements > Graphics > Visual Effects, as it is set
    bool dark_cave;             // Enhancements > Graphics > Dark Cave, as it is set
};

enum class MenuAction { None, Reset, Exit, ToggleWidescreen, ToggleNoSlowdown, ToggleTwinStick, ToggleSmoothScroll, ToggleSmoothEnemies, ToggleLighting, ToggleDarkCave, ToggleExtraChannels, ToggleSurround, ToggleClearFm, ToggleCleanPsg, ToggleLowPass, SetMode, ToggleFullscreen, OpenSettingsFolder, ToggleGpuRenderer, SaveState, LoadState, ChooseSaveSlot, GoToStage, OriginalStageSelect, ViewCredits, OpenReleases, ToggleUpdateCheck };

struct MenuChoice {
    MenuAction action = MenuAction::None;
    int save_slot = 1;          // for ChooseSaveSlot: 1-5
    int stage = 1;              // for GoToStage: 1-8
    int mode = 0;               // for SetMode: Mode (settings.h)
    bool save_settings = false; // a setting changed and should be saved
    bool cheats_changed = false;// a cheat was switched (saved too)
};

void menu_init(SDL_Window* window, SDL_GLContext gl_context);
void menu_shutdown();

// Passes an event to the menu. Returns true when the menu used it and the game should not.
bool menu_event(const SDL_Event& event);

bool menu_open();
// Shows or hides the menu. Opened from a controller, it takes the controller's focus at
// once (A selects, B goes back and, at the top level, closes the menu).
void menu_toggle(bool from_gamepad = false);

// True while the menu has keyboard focus, or a key is being bound (its keys must not reach the
// game).
bool menu_wants_keyboard();

// Builds this frame's menu and returns what the player chose; call menu_render after
// drawing the game.
MenuChoice menu_frame(const MenuState& state);
void menu_render();

// Shows a hint in the top left corner for `seconds` (hidden while the menu is open), and
// changes its text while it shows.
void menu_hint(const char* text, double seconds);
void menu_hint_text(const char* text);

// Shows a short message at the top of the screen for `seconds` (several stack, newest last).
void menu_notice(const char* text, double seconds);
