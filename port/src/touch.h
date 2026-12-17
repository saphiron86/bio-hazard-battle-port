// On-screen touch controls (Android): a D-pad, a right stick that aims and fires (Classic: a
// Fire button), a Plasma Wall (Charge) button, Start and a menu button, drawn over the game. See touch.cpp.
#pragma once

#include <SDL3/SDL.h>

#include <cstdint>

// The window the controls are drawn over (its safe area keeps them off a camera cutout).
void touch_init(SDL_Window* window);

// The controls are showing (no controller in use).
bool touch_shown();

// Passes an event to the touch controls: fingers press them, and a controller hides them
// until the screen is touched again.
void touch_event(const SDL_Event& event);

// The game buttons the fingers hold (BTN_* in bus.h). in_stage: playing a stage (outside one,
// in the title and its menus, a tap on the right stick presses A, to choose).
uint8_t touch_buttons(bool in_stage);

// The right stick's direction (x right, y down, each -1 to 1), when a finger holds it past
// its middle.
bool touch_aim(float& x, float& y);

// Twin-Stick on (the right stick and the Plasma Wall button) or off (Classic: a Fire button, A,
// and a Charge button, B, in their places).
void touch_set_twin_stick(bool on);

// Playing a stage (the stick, Fire and Plasma Wall) or not (the game's screens and menus: a
// D-pad, Select and Start, and taps passed on as clicks).
void touch_set_in_stage(bool on);

// A tap outside a stage that landed on no control, once: where (0-1 across and down the window).
bool touch_tap(float& x, float& y);

// True once after the menu button is tapped.
bool touch_menu_tapped();

// Lets go of every finger (the menu opened over them).
void touch_release();

// Draws the controls, if they are showing, into the current ImGui frame (behind the menu).
void touch_draw();
