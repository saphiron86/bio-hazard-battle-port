// On-screen touch controls (Android), after the Castle of Illusion port's.
//
// Sized from the screen's height so they sit under the thumbs on any phone: the left stick at
// the bottom left moves the Bioship (eight ways, as the console's D-pad); the right stick at the bottom right aims the Power Star as a
// controller's right stick does in Twin-Stick, and holds A (fire) while it is pushed; the Plasma
// Wall button beside it holds B (charges the wall, which goes off when it is let go; while it is
// held the stick only aims, as fire would stop the charge). With Twin-Stick off (Classic) the stick gives way to a
// Fire button (A), and the Plasma Wall button is Charge (B). Start sits
// at the bottom in the middle and the menu button in the top right corner. A finger that lands
// on either stick steers it wherever it slides; any other finger presses whichever
// button it is over. Outside a stage (the title, its menus, Player Select, Options, Continue)
// the left stick is a D-pad (four ways) and a Select button (A) takes the right stick's and the
// Plasma Wall's places; a tap anywhere else is passed on as the mouse's click is on a PC
// (touch_tap). They show on Android while no controller is in use: a controller's buttons
// hide them, a touch brings them back.

#include "touch.h"

#include "bus.h"

#include "imgui.h"

#include <algorithm>
#include <utility>
#include <cmath>
#include <vector>

namespace {

enum class Holds { Button, Dpad, Stick };

struct Finger {
    SDL_FingerID id;
    float x, y;                                     // in ImGui's display units
    Holds holds;
};

SDL_Window* g_window = nullptr;
std::vector<Finger> g_fingers;
bool g_menu_tapped = false;
bool g_twin = true;                                 // Twin-Stick: the stick; else a Fire button
bool g_in_stage = true;                             // playing a stage (else the menus' layout)
bool g_tapped = false;                              // a tap not on a control, for the game's screens
float g_tap_x = 0, g_tap_y = 0;                     // (0-1 across and down the window)
#ifdef __ANDROID__
bool g_shown = true;
#else
bool g_shown = false;                               // desktops have a keyboard
#endif

struct Layout {
    float u;                                        // a hundredth of the screen's height
    ImVec2 dpad; float dpad_radius;
    ImVec2 stick; float stick_radius;
    ImVec2 wall; float wall_radius;                 // the Plasma Wall button
    ImVec2 start, start_half;                       // centre and half size
    ImVec2 menu; float menu_radius;
    ImVec2 select; float select_radius;             // outside a stage: Select (A)
};

Layout layout()
{
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    Layout l;
    const float u = l.u = size.y / 100.0f, w = size.x, h = size.y;
    l.dpad_radius = 18 * u;
    l.dpad = ImVec2(24 * u, h - 27 * u);
    l.stick_radius = g_twin ? 18 * u : 12 * u;      // (Classic: the Fire button, in the stick's place)
    l.stick = ImVec2(w - 24 * u, h - 27 * u);
    // The Plasma Wall: beside the stick at its bottom left, low on the screen, its edge 1.5 from
    // the stick's ring (28 from its middle: 16 down from it, 23 to the left).
    l.wall_radius = 8.5f * u;
    l.wall = ImVec2(l.stick.x - 23 * u, l.stick.y + 16 * u);
    l.start = ImVec2(w / 2, h - 6 * u);
    l.start_half = ImVec2(8 * u, 3 * u);
    // The menu button keeps inside the safe area: phones draw into the camera's cutout, which
    // sits in a corner in landscape.
    float right = w, top = 0;
    SDL_Rect safe;
    if (g_window && SDL_GetWindowSafeArea(g_window, &safe) && safe.w > 0) {
        right = (float)(safe.x + safe.w);
        top = (float)safe.y;
    }
    l.menu = ImVec2(right - 7 * u, top + 7 * u);
    l.menu_radius = 4.5f * u;
    l.select = l.stick;
    l.select_radius = 12 * u;
    return l;
}

float distance(ImVec2 a, float x, float y)
{
    return std::hypot(x - a.x, y - a.y);
}

uint8_t dpad_buttons(const Layout& l, float x, float y)
{
    const float dx = x - l.dpad.x, dy = y - l.dpad.y;
    if (std::hypot(dx, dy) < 0.25f * l.dpad_radius)
        return 0;
    if (!g_in_stage) {                              // the menus' D-pad: four ways, no diagonals
        static constexpr uint8_t kWays[4] = {BTN_RIGHT, BTN_DOWN, BTN_LEFT, BTN_UP};
        return kWays[(int)std::lround(std::atan2(dy, dx) / (3.14159265f / 2)) & 3];
    }
    // Eight sectors of 45 degrees: the diagonals press two directions.
    const int sector = (int)std::lround(std::atan2(dy, dx) / (3.14159265f / 4)) & 7;
    static constexpr uint8_t kSectors[8] = {
        BTN_RIGHT, BTN_RIGHT | BTN_DOWN, BTN_DOWN, BTN_DOWN | BTN_LEFT,
        BTN_LEFT, BTN_LEFT | BTN_UP, BTN_UP, BTN_UP | BTN_RIGHT};
    return kSectors[sector];
}

// The stick pushed past a fifth of its reach: a direction (and fire).
bool stick_pushed(const Layout& l, const Finger& f)
{
    return g_twin && f.holds == Holds::Stick && distance(l.stick, f.x, f.y) >= 0.2f * l.stick_radius;
}

uint8_t finger_buttons(const Layout& l, const Finger& f, bool in_stage)
{
    switch (f.holds) {
    case Holds::Dpad:                               // (the left stick)
        return dpad_buttons(l, f.x, f.y);
    case Holds::Stick:
        return !g_twin || stick_pushed(l, f) || !in_stage ? BTN_A : 0;
    case Holds::Button:
        break;
    }
    uint8_t b = 0;
    if (!g_in_stage) {
        if (distance(l.select, f.x, f.y) < 1.3f * l.select_radius)
            b |= BTN_A;
    } else if (distance(l.wall, f.x, f.y) < 1.3f * l.wall_radius)
        b |= BTN_B;
    if (std::fabs(f.x - l.start.x) < l.start_half.x + 2 * l.u && std::fabs(f.y - l.start.y) < l.start_half.y + 3 * l.u)
        b |= BTN_START;
    return b;
}

}  // namespace

void touch_init(SDL_Window* window)
{
    g_window = window;
    if (SDL_IsTV())                                 // no touch screen: a remote or a controller
        g_shown = false;
}

bool touch_shown()
{
    return g_shown;
}

void touch_event(const SDL_Event& event)
{
    switch (event.type) {
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_MOTION: {
        const ImVec2 size = ImGui::GetIO().DisplaySize;
        const float x = event.tfinger.x * size.x, y = event.tfinger.y * size.y;
        for (Finger& f : g_fingers)
            if (f.id == event.tfinger.fingerID) {
                f.x = x;
                f.y = y;
                return;
            }
        if (event.type != SDL_EVENT_FINGER_DOWN)
            return;
#ifdef __ANDROID__
        g_shown = true;
#endif
        if (!g_shown)
            return;
        const Layout l = layout();
        if (distance(l.menu, x, y) < 2 * l.menu_radius) {
            g_menu_tapped = true;
            return;
        }
        if (!g_in_stage) {                          // the menus: D-pad, Select, Start, or a tap
            const bool start = std::fabs(x - l.start.x) < l.start_half.x + 2 * l.u
                               && std::fabs(y - l.start.y) < l.start_half.y + 3 * l.u;
            const bool dpad = distance(l.dpad, x, y) < 1.3f * l.dpad_radius;
            if (!dpad && !start && distance(l.select, x, y) >= 1.3f * l.select_radius) {
                g_tapped = true;
                g_tap_x = event.tfinger.x, g_tap_y = event.tfinger.y;
                return;
            }
            g_fingers.push_back({event.tfinger.fingerID, x, y, dpad ? Holds::Dpad : Holds::Button});
            break;
        }
        // The Plasma Wall button comes first where its touch area meets the stick's.
        const Holds holds = distance(l.dpad, x, y) < 1.3f * l.dpad_radius ? Holds::Dpad
                          : distance(l.wall, x, y) < 1.3f * l.wall_radius ? Holds::Button
                          : distance(l.stick, x, y) < 1.3f * l.stick_radius ? Holds::Stick
                                                                            : Holds::Button;
        g_fingers.push_back({event.tfinger.fingerID, x, y, holds});
        break;
    }
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED:
        for (size_t i = 0; i < g_fingers.size(); i++)
            if (g_fingers[i].id == event.tfinger.fingerID) {
                g_fingers.erase(g_fingers.begin() + i);
                break;
            }
        break;
    case SDL_EVENT_GAMEPAD_ADDED:
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        g_shown = false;
        g_fingers.clear();
        break;
    default:
        break;
    }
}

uint8_t touch_buttons(bool in_stage)
{
    if (!g_shown)
        return 0;
    const Layout l = layout();
    uint8_t b = 0;
    for (const Finger& f : g_fingers)
        b |= finger_buttons(l, f, in_stage);
    // Twin-Stick in a stage: the Plasma Wall held, the right stick only aims (fire, which is
    // autofire, would keep the wall from charging).
    if (g_twin && in_stage && (b & BTN_B))
        for (const Finger& f : g_fingers)
            if (f.holds == Holds::Stick)
                b &= uint8_t(~BTN_A);
    return b;
}

void touch_set_twin_stick(bool on)
{
    g_twin = on;
}

void touch_set_in_stage(bool on)
{
    if (on != g_in_stage)                           // (the controls change under the fingers)
        g_fingers.clear();
    g_in_stage = on;
}

bool touch_tap(float& x, float& y)
{
    if (!std::exchange(g_tapped, false))
        return false;
    x = g_tap_x, y = g_tap_y;
    return true;
}

bool touch_aim(float& x, float& y)
{
    if (!g_shown)
        return false;
    const Layout l = layout();
    for (const Finger& f : g_fingers)
        if (stick_pushed(l, f)) {
            const float dx = f.x - l.stick.x, dy = f.y - l.stick.y, length = std::hypot(dx, dy);
            x = dx / length;
            y = dy / length;
            return true;
        }
    return false;
}

bool touch_menu_tapped()
{
    const bool tapped = g_menu_tapped;
    g_menu_tapped = false;
    return tapped;
}

void touch_release()
{
    g_fingers.clear();
}

void touch_draw()
{
    if (!g_shown)
        return;
    const Layout l = layout();
    const uint8_t held = touch_buttons(g_in_stage);
    ImDrawList* draw = ImGui::GetBackgroundDrawList();
    auto white = [](int alpha) { return IM_COL32(255, 255, 255, alpha); };
    const ImU32 fill = white(40), pressed = white(110), line = white(120), text = white(170);
    const float thick = 0.4f * l.u;

    // A stick: a ring and its knob, which follows the finger (kept inside the ring).
    auto stick = [&](ImVec2 centre, float radius, Holds holds, bool lit) {
        draw->AddCircleFilled(centre, radius, fill, 48);
        draw->AddCircle(centre, radius, line, 48, thick);
        ImVec2 knob = centre;
        for (const Finger& f : g_fingers)
            if (f.holds == holds) {
                float dx = f.x - centre.x, dy = f.y - centre.y;
                const float length = std::hypot(dx, dy), reach = 0.6f * radius;
                if (length > reach)
                    dx *= reach / length, dy *= reach / length;
                knob = ImVec2(centre.x + dx, centre.y + dy);
            }
        draw->AddCircleFilled(knob, 0.4f * radius, lit ? pressed : white(70), 32);
        draw->AddCircle(knob, 0.4f * radius, line, 32, thick);
    };

    ImFont* font = ImGui::GetFont();
    auto label = [&](ImVec2 centre, const char* s, float size) {
        const ImVec2 extent = font->CalcTextSizeA(size, 1e9f, 0, s);
        draw->AddText(font, size, ImVec2(centre.x - extent.x / 2, centre.y - extent.y / 2), text, s);
    };

    if (!g_in_stage) {
        // The menus' D-pad: a cross, each arm lit while pressed, and Select in the stick's place.
        const float arm = 0.36f * l.dpad_radius, reach = 0.95f * l.dpad_radius;
        const ImVec2 c = l.dpad;
        draw->AddCircleFilled(c, l.dpad_radius, white(20), 48);
        draw->AddCircle(c, l.dpad_radius, line, 48, thick);
        struct Arm { uint8_t button; float dx, dy; };
        static constexpr Arm kArms[4] = {{BTN_UP, 0, -1}, {BTN_DOWN, 0, 1}, {BTN_LEFT, -1, 0}, {BTN_RIGHT, 1, 0}};
        for (const Arm& a : kArms) {
            const ImVec2 p0(c.x + (a.dx ? a.dx * arm : -arm), c.y + (a.dy ? a.dy * arm : -arm));
            const ImVec2 p1(c.x + (a.dx ? a.dx * reach : arm), c.y + (a.dy ? a.dy * reach : arm));
            const ImVec2 lo(std::min(p0.x, p1.x), std::min(p0.y, p1.y)), hi(std::max(p0.x, p1.x), std::max(p0.y, p1.y));
            draw->AddRectFilled(lo, hi, held & a.button ? pressed : fill, 1.5f * l.u);
            draw->AddRect(lo, hi, line, 1.5f * l.u, 0, thick);
            // An arrow head on each arm, pointing out.
            const ImVec2 tip(c.x + a.dx * 0.8f * reach, c.y + a.dy * 0.8f * reach);
            const ImVec2 back(c.x + a.dx * 0.55f * reach, c.y + a.dy * 0.55f * reach);
            const float side = 0.16f * l.dpad_radius;
            draw->AddTriangleFilled(tip, ImVec2(back.x - a.dy * side, back.y - a.dx * side),
                                    ImVec2(back.x + a.dy * side, back.y + a.dx * side), text);
        }
        draw->AddRectFilled(ImVec2(c.x - arm, c.y - arm), ImVec2(c.x + arm, c.y + arm), fill);
        draw->AddCircleFilled(l.select, l.select_radius, held & BTN_A ? pressed : fill, 48);
        draw->AddCircle(l.select, l.select_radius, line, 48, thick);
        label(l.select, "SELECT", 3.8f * l.u);
    } else {
    // The left stick, lit while it moves the ship.
    stick(l.dpad, l.dpad_radius, Holds::Dpad, held & (BTN_UP | BTN_DOWN | BTN_LEFT | BTN_RIGHT));

    if (!g_twin) {                                  // Classic: Fire (A), in the stick's place
        draw->AddCircleFilled(l.stick, l.stick_radius, held & BTN_A ? pressed : fill, 48);
        draw->AddCircle(l.stick, l.stick_radius, line, 48, thick);
        label(l.stick, "FIRE", 4.5f * l.u);
    } else
        stick(l.stick, l.stick_radius, Holds::Stick, held & BTN_A);    // the right stick, lit while it fires

    // The Plasma Wall.
    draw->AddCircleFilled(l.wall, l.wall_radius, held & BTN_B ? pressed : fill, 40);
    draw->AddCircle(l.wall, l.wall_radius, line, 40, thick);
    label(l.wall, g_twin ? "WALL" : "CHARGE", (g_twin ? 3.5f : 2.8f) * l.u);
    }

    const ImVec2 s0(l.start.x - l.start_half.x, l.start.y - l.start_half.y), s1(l.start.x + l.start_half.x, l.start.y + l.start_half.y);
    draw->AddRectFilled(s0, s1, held & BTN_START ? pressed : fill, l.start_half.y);
    draw->AddRect(s0, s1, line, l.start_half.y, 0, thick);
    label(l.start, "START", 3.5f * l.u);

    // Menu: three bars in a circle.
    draw->AddCircleFilled(l.menu, l.menu_radius, fill, 24);
    draw->AddCircle(l.menu, l.menu_radius, line, 24, thick);
    for (int i = -1; i <= 1; i++) {
        const float y = l.menu.y + i * 0.35f * l.menu_radius, half = 0.5f * l.menu_radius;
        draw->AddLine(ImVec2(l.menu.x - half, y), ImVec2(l.menu.x + half, y), text, thick);
    }
}
