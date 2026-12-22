// The F1 menu, from the Castle of Illusion port's menu.cpp: the same bar, notices, hint, CRT
// settings window, frame counter and controller handling, with the menus and items this port
// has so far (Game, Video, Enhancements > Graphics, Debug).
#include "menu.h"
#include "touch.h"
#include "stages.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "bindings.h"
#include "controls_menu.h"

#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_opengl3.h"

namespace {

bool g_open = false;
SDL_Window* g_menu_window = nullptr;
bool g_focus_bar = false;                           // put the nav cursor on the first menu next frame
int g_last_menu = 0;                                // index of the top-level menu last opened
// Short messages at the top of the screen (menu_notice): each until its time is up, fading
// out over its last half second.
struct Notice {
    std::string text;
    Uint64 until;
};
std::vector<Notice> g_notices;

void draw_notices()
{
    const Uint64 now = SDL_GetTicks();
    g_notices.erase(std::remove_if(g_notices.begin(), g_notices.end(), [&](const Notice& n) { return now >= n.until; }),
                    g_notices.end());
    if (g_notices.empty())
        return;
    const ImGuiViewport* view = ImGui::GetMainViewport();
    const float top = view->Pos.y + (g_open ? ImGui::GetFrameHeight() : 0.0f) + 8.0f;
    float fade = 1.0f;
    for (const Notice& n : g_notices)
        fade = std::min(fade, std::max(0.0f, (float)(n.until - now) / 500.0f));
    ImGui::SetNextWindowPos(ImVec2(view->Pos.x + view->Size.x / 2, top), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.7f * std::min(1.0f, fade));
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, std::min(1.0f, fade));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize
                                 | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing
                                 | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("##notices", nullptr, flags))
        for (const Notice& n : g_notices)
            ImGui::TextUnformatted(n.text.c_str());
    ImGui::End();
    ImGui::PopStyleVar();
}

// The launch hint (menu_hint): top left, until its time is up, fading out over the last half
// second; its text can change while it shows.
Notice g_hint;

void draw_hint()
{
    const Uint64 now = SDL_GetTicks();
    if (g_hint.text.empty() || now >= g_hint.until || g_open)
        return;
    const float fade = std::min(1.0f, (float)(g_hint.until - now) / 500.0f);
    const ImGuiViewport* view = ImGui::GetMainViewport();
    SDL_Rect safe;                                  // clear of a phone's camera cut-out
    float left = view->Pos.x + 8.0f, top = view->Pos.y + 8.0f;
    if (SDL_GetWindowSafeArea(g_menu_window, &safe) && safe.w > 0) {
        left = std::max(left, (float)safe.x + 8.0f);
        top = std::max(top, (float)safe.y + 8.0f);
    }
    ImGui::SetNextWindowPos(ImVec2(left, top), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.7f * fade);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, fade);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize
                                 | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing
                                 | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("##hint", nullptr, flags))
        ImGui::TextUnformatted(g_hint.text.c_str());
    ImGui::End();
    ImGui::PopStyleVar();
}

bool g_crt_window = false;                          // the CRT settings window is open
bool g_focus_crt_window = false;
constexpr const char* kCrtWindow = "CRT Shader Settings";

bool crt_window_focused()
{
    const ImGuiWindow* w = ImGui::GetCurrentContext()->NavWindow;
    return g_crt_window && w && std::strcmp(w->Name, kCrtWindow) == 0;
}

// The CRT settings window. Changes apply at once; returns true when one is finished
// (a slider released, a box ticked), so the caller saves the settings.
bool crt_settings_window(CrtSettings& c)
{
    bool save = false;
    if (g_focus_crt_window) {
        ImGui::SetNextWindowFocus();
        g_focus_crt_window = false;
    }
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetMainViewport()->Size.x * 0.5f, ImGui::GetMainViewport()->Size.y * 0.5f),
                            ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    if (ImGui::Begin(kCrtWindow, &g_crt_window, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse)) {
        auto done = [&] { save |= ImGui::IsItemDeactivatedAfterEdit(); };
        save |= ImGui::Checkbox("CRT shader on", &c.enabled);

        ImGui::SeparatorText("Beam");
        // The shader's sharpness values are negative exponents; show them as positive numbers.
        float scan = -c.scanline_sharpness, pix = -c.pixel_sharpness;
        if (ImGui::SliderFloat("Scanline sharpness", &scan, 1.0f, 24.0f, "%.1f"))
            c.scanline_sharpness = -scan;
        done();
        ImGui::SetItemTooltip("Higher: thinner scanlines with darker gaps between them.");
        if (ImGui::SliderFloat("Pixel sharpness", &pix, 0.5f, 12.0f, "%.1f"))
            c.pixel_sharpness = -pix;
        done();
        ImGui::SetItemTooltip("Higher: crisper pixels across; lower: softer, blended pixels.");
        ImGui::SliderFloat("Glow", &c.glow, 0.0f, 0.5f, "%.3f");
        done();
        ImGui::SetItemTooltip("A soft halo around bright areas.");
        ImGui::SliderFloat("Brightness", &c.brightness, 0.5f, 2.0f, "%.2f");
        done();

        ImGui::SeparatorText("Phosphor mask");
        static const char* kMasks[] = {"None", "Slot mask", "Aperture grille", "Stretched VGA", "VGA"};
        save |= ImGui::Combo("Mask type", &c.mask_type, kMasks, IM_ARRAYSIZE(kMasks));
        ImGui::SliderFloat("Mask dark", &c.mask_dark, 0.0f, 1.0f, "%.2f");
        done();
        ImGui::SetItemTooltip("Brightness of the unlit phosphors: lower is a stronger mask.");
        ImGui::SliderFloat("Mask light", &c.mask_light, 1.0f, 2.0f, "%.2f");
        done();
        ImGui::SetItemTooltip("Brightness of the lit phosphors, to make up for the dark ones.");
        ImGui::SliderInt("Mask size", &c.mask_size, 1, 4);
        done();
        ImGui::SetItemTooltip("Screen pixels per phosphor: raise it on very large or high-DPI screens.");

        ImGui::SeparatorText("Screen shape");
        ImGui::SliderFloat("Curvature across", &c.curvature_x, 0.0f, 0.125f, "%.3f");
        done();
        ImGui::SliderFloat("Curvature down", &c.curvature_y, 0.0f, 0.125f, "%.3f");
        done();

        ImGui::Spacing();
        if (ImGui::Button("Reset to defaults")) {
            const bool on = c.enabled;
            c = CrtSettings();
            c.enabled = on;
            save = true;
        }
    }
    ImGui::End();
    return save;
}

}  // namespace

// The menu's size (Video > Menu Size): the style unscaled, and the scale it was last given.
// Auto is the display's own scale, or more for a big window: from 1080 lines up the menu
// grows in half steps (2x at 4K), so it reads from a couch. A percent is of the display's
// scale.
static ImGuiStyle g_base_style;
static float g_scale = 0;

static void apply_scale(int menu_size)
{
    float scale = SDL_GetDisplayContentScale(SDL_GetDisplayForWindow(g_menu_window));
    if (!(scale > 0))
        scale = 1.0f;
    if (menu_size > 0)
        scale *= menu_size / 100.0f;
    else {
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(g_menu_window, &w, &h);
        scale = std::max(scale, std::max(1.0f, std::floor(h / 1080.0f * 2) / 2));
    }
    if (scale == g_scale)
        return;
    g_scale = scale;
    ImGuiStyle& style = ImGui::GetStyle();
    style = g_base_style;
    style.ScaleAllSizes(scale);
    style.FontScaleDpi = scale;
}

void menu_init(SDL_Window* window, SDL_GLContext gl_context)
{
    g_menu_window = window;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;                       // window positions are not kept
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;

    ImGui::StyleColorsDark();
    ImGui::GetStyle().FontSizeBase = 18.0f;
    g_base_style = ImGui::GetStyle();
    apply_scale(0);

    ImGui_ImplSDL3_InitForOpenGL(window, gl_context);
#ifdef __ANDROID__
    ImGui_ImplOpenGL3_Init("#version 300 es");     // OpenGL ES 3.0
#else
    ImGui_ImplOpenGL3_Init("#version 330 core");
#endif
    ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_AutoAll);   // any connected pad
}

void menu_shutdown()
{
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
}

bool menu_event(const SDL_Event& event)
{
    if (controls_capture_event(event))              // a key or button to bind
        return true;
    ImGui_ImplSDL3_ProcessEvent(&event);
    if (!g_open)
        return false;
    const ImGuiIO& io = ImGui::GetIO();
    switch (event.type) {
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        // B in the CRT settings window closes it; with no menu open, there is nothing left
        // to go back from, so B closes the menu. (With a menu open, ImGui closes that menu.)
        if (event.gbutton.button == SDL_GAMEPAD_BUTTON_EAST && crt_window_focused()) {
            g_crt_window = false;
            return true;
        }
        if (event.gbutton.button == SDL_GAMEPAD_BUTTON_EAST && controls_window_focused()) {
            controls_window_close();
            return true;
        }
        if (event.gbutton.button == SDL_GAMEPAD_BUTTON_EAST
            && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
            menu_toggle();
            return true;
        }
        return false;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        // The port's own hotkeys always reach it: once a menu has been opened and closed, the
        // bar keeps the keyboard, and F1 couldn't close the menu until a click elsewhere.
        if (event.key.key == SDLK_F1 || event.key.key == SDLK_F11
            || event.key.key == SDLK_F2 || event.key.key == SDLK_F3 || event.key.key == SDLK_F4
            || (event.key.key == SDLK_RETURN && (event.key.mod & SDL_KMOD_ALT)))
            return false;
        if (!io.WantTextInput && event.key.scancode != SDL_SCANCODE_UNKNOWN
            && (event.key.scancode == (SDL_Scancode)bindings::g_bindings.at(bindings::Keyboard, 0, bindings::Menu)
                || event.key.scancode == (SDL_Scancode)bindings::g_bindings.at(bindings::Keyboard, 0, bindings::Screenshot)))
            return false;
        return io.WantCaptureKeyboard;
    case SDL_EVENT_TEXT_INPUT:
        return io.WantCaptureKeyboard;
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_MOUSE_WHEEL:
        return io.WantCaptureMouse;
    default:
        return false;
    }
}

bool menu_open() { return g_open; }

void menu_toggle(bool from_gamepad)
{
    g_open = !g_open;
    g_focus_bar = g_open && from_gamepad;
    if (!g_open) {
        controls_capture_cancel();
        ImGui::ClosePopupsExceptModals();
        ImGui::SetWindowFocus(nullptr);             // drop keyboard focus with the menu
    }
}

bool menu_wants_keyboard() { return g_open && (ImGui::GetIO().WantCaptureKeyboard || controls_capturing()); }

MenuChoice menu_frame(const MenuState& state)
{
    apply_scale(state.menu_size ? *state.menu_size : 0);
    controls_menu_new_frame();
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();

    MenuChoice choice;
    if (g_open && ImGui::BeginMainMenuBar()) {
        ImGuiWindow* bar = ImGui::GetCurrentWindow();
        // Choosing an item closes its menu and ImGui hands focus back to the window focused
        // before the bar, which here is none, so a controller would be left with nothing to
        // move. Put the controller back on the menu it used instead. (Not for the mouse and
        // keyboard: an unfocused bar lets the game have the arrow keys.)
        const ImGuiContext& g = *ImGui::GetCurrentContext();
        const bool refocus = g_focus_bar
            || (g.NavInputSource == ImGuiInputSource_Gamepad && g.NavWindow != bar && !g_crt_window && !controls_window_open()
                && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId));
        if (g_focus_bar)
            g_last_menu = 0;
        g_focus_bar = false;
        int index = 0;
        auto begin_menu = [&](const char* label) {
            const bool open = ImGui::BeginMenu(label);
            if (refocus && index == g_last_menu) {
                // Like tapping ImGui's menu-layer button: focus the bar with this menu selected.
                ImGui::FocusWindow(bar);
                ImGui::SetFocusID(ImGui::GetItemID(), bar);
                ImGui::SetNavCursorVisible(true);
            }
            if (open)
                g_last_menu = index;
            index++;
            return open;
        };
#ifdef __ANDROID__
        // A phone's rounded corners cut into the bar's left end, where "Game" was hard to tap:
        // the menus start two characters in (past the safe area's left edge too). Only with a
        // touch screen (a TV has square corners). As CoI's.
        {
            int touches = 0;
            SDL_free(SDL_GetTouchDevices(&touches));
            if (touches > 0) {
                float left = ImGui::GetFontSize() * 2.0f;
                SDL_Rect safe;
                if (SDL_GetWindowSafeArea(g_menu_window, &safe) && safe.w > 0)
                    left += (float)safe.x;
                ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), left));
            }
        }
#endif
        if (begin_menu("Game")) {
            if (ImGui::MenuItem("Reset", "Ctrl+R"))
                choice.action = MenuAction::Reset;
            ImGui::Separator();
            const bool states = !state.states_blocked;
            const std::string save_key = bindings::key_label(bindings::g_bindings.at(bindings::Keyboard, 0, bindings::SaveState));
            const std::string load_key = bindings::key_label(bindings::g_bindings.at(bindings::Keyboard, 0, bindings::LoadState));
            if (ImGui::MenuItem("Save", save_key.c_str(), false, states))
                choice.action = MenuAction::SaveState;
            if (states)
                ImGui::SetItemTooltip("Saves the game as it is now to slot %d.", state.save_slot);
            else
                ImGui::SetItemTooltip("%s.", state.states_blocked);
            if (ImGui::MenuItem("Load", load_key.c_str(), false, states))
                choice.action = MenuAction::LoadState;
            if (states)
                ImGui::SetItemTooltip("Goes back to the game saved in slot %d.", state.save_slot);
            else
                ImGui::SetItemTooltip("%s.", state.states_blocked);
            if (ImGui::BeginMenu("Save Slot")) {
                for (int slot = 1; slot <= 5; slot++)
                {
                    if (ImGui::MenuItem(state.slot_labels[slot - 1].c_str(), nullptr, state.save_slot == slot)) {
                        choice.action = MenuAction::ChooseSaveSlot;
                        choice.save_slot = slot;
                    }
                    // The game as it was saved, a quarter of the window across in a small window
                    // down to a sixth in a large one, so it stays big enough to make out.
                    const SlotPicture& picture = state.slot_pictures[slot - 1];
                    if (picture.texture && picture.width > 0 && ImGui::BeginItemTooltip()) {
                        const ImVec2 screen = ImGui::GetIO().DisplaySize;
                        const float t = std::clamp((screen.x - 1280.0f) / (2560.0f - 1280.0f), 0.0f, 1.0f);
                        float w = screen.x * (0.25f + t * (1.0f / 6.0f - 0.25f));
                        float h = w * picture.height / picture.width;
                        if (h > screen.y * 0.5f)
                            h = screen.y * 0.5f, w = h * picture.width / picture.height;
                        ImGui::Image((ImTextureID)picture.texture, ImVec2(w, h));
                        ImGui::EndTooltip();
                    }
                }
                ImGui::EndMenu();
            }
            ImGui::Separator();
            choice.save_settings |= controls_menu_items();
            ImGui::Separator();
            if (state.update_tag) {
                char label[96];
                std::snprintf(label, sizeof label, "Get the Update (%s)...", state.update_tag);
                if (ImGui::MenuItem(label))
                    choice.action = MenuAction::OpenReleases;
                ImGui::SetItemTooltip("Opens the releases page on GitHub in your browser.");
            }
            if (ImGui::MenuItem("Check for Updates", nullptr, state.check_for_updates))
                choice.action = MenuAction::ToggleUpdateCheck;
            ImGui::SetItemTooltip("At start-up, asks GitHub whether a newer release is out (nothing else is sent).");
            ImGui::Separator();
            if (ImGui::MenuItem("Exit to desktop", "Alt+F4"))
                choice.action = MenuAction::Exit;
            ImGui::EndMenu();
        }
        if (begin_menu("Mode")) {
            static const char* const kNames[] = {"Modern", "Classic", "Custom"};
            static const char* const kKeys[] = {"F2", "F3", "F4"};
            const char* const tips[] = {
                state.wide_play_available
                    ? "The game updated:\n"
                      "- Widescreen: 400 x 224 (about 16:9), 40 more pixels each side, and the game is\n"
                      "  played across all of it: the ship flies, and enemies show and fight, there.\n"
                      "  Enemies still reach the console's 4:3 view when they always did.\n"
                      "- No Slowdown: busy scenes run at full speed.\n"
                      "- Twin-Stick: the right stick or the mouse aims the Power Star.\n"
                      "- Smooth Scrolling: the backgrounds move in even steps (with the GPU renderer).\n"
                      "- Extra Sound Channels: the effects no longer cut the music's notes.\n"
                      "- Surround: 5.1 or 7.1 when the sound device has the speakers.\n"
                      "- Clear FM and Clean PSG: the sound chips without their distortion."
                    : "The game updated (the Wide Play Area's patches do not match this ROM, so the\n"
                      "widescreen picture is played as on the console).",
                "The original game, as on the console: 4:3, played as it always was,\n"
                "slowdown included, the Power Star trailing the ship, in stereo with the\n"
                "effects taking the music's channels, through the Model 1's output filter.",
                "Your own choices of Widescreen, No Slowdown, Twin-Stick, Smooth Scrolling, Extra\n"
                "Sound Channels, Surround, Clear FM, Clean PSG and Model 1 Low-Pass, as they were\n"
                "before you last picked Modern or Classic.\n"
                "Changing any of them yourself switches to Custom."};
            for (int i = 0; i < 3; i++) {
                if (ImGui::MenuItem(kNames[i], kKeys[i], state.mode == i)) {
                    choice.action = MenuAction::SetMode;
                    choice.mode = i;
                }
                ImGui::SetItemTooltip("%s", tips[i]);
            }
            ImGui::EndMenu();
        }
        if (begin_menu("Video")) {
            if (ImGui::MenuItem("Widescreen", nullptr, state.widescreen))
                choice.action = MenuAction::ToggleWidescreen;
            ImGui::SetItemTooltip("%s", state.wide_play_available
                                            ? "Shows 400 x 224 (about 16:9) instead of the console's 320 x 224, and the game\n"
                                              "is played across all of it (the Wide Play Area): the ship flies into the extra\n"
                                              "40 pixels each side, and enemies show, shoot and can be shot there."
                                            : "Shows 400 x 224 (about 16:9) instead of the console's 320 x 224: 40 more pixels\n"
                                              "of the game on each side. (The Wide Play Area's patches do not match this ROM,\n"
                                              "so the game plays as on the console.)");
            if (ImGui::MenuItem("Fullscreen", "F11", state.fullscreen))
                choice.action = MenuAction::ToggleFullscreen;
            if (ImGui::MenuItem("V-Sync", nullptr, *state.vsync)) {
                *state.vsync = !*state.vsync;
                choice.save_settings = true;
            }
            ImGui::SetItemTooltip("Shows each picture in step with the display's refresh, so it never tears.\n"
                                  "On a 60 Hz display the game runs one frame per refresh.");
            if (ImGui::MenuItem("Show FPS", nullptr, *state.show_fps)) {
                *state.show_fps = !*state.show_fps;
                choice.save_settings = true;
            }
            if (ImGui::BeginMenu("Menu Size")) {
                for (int size : {0, 100, 150, 200, 250, 300}) {
                    char label[16];
                    if (size)
                        std::snprintf(label, sizeof(label), "%d%%", size);
                    else
                        std::snprintf(label, sizeof(label), "Auto");
                    if (ImGui::MenuItem(label, nullptr, *state.menu_size == size)) {
                        *state.menu_size = size;
                        choice.save_settings = true;
                    }
                }
                ImGui::EndMenu();
            }
            ImGui::SetItemTooltip("The size of this menu, its windows and the notices over the game.\n"
                                  "Auto: the display's own scale, and bigger on a big screen: 1.5x from 1620 lines,\n"
                                  "2x at 4K, for reading from across the room.");
            ImGui::Separator();
            if (ImGui::BeginMenu("Color Vision Deficiency")) {
                static const char* const kModes[] = {"Off", "Protanopia (red)", "Deuteranopia (green)", "Tritanopia (blue)"};
                static const char* const kTips[] = {
                    "The game's own colours.",
                    "For protanopia (less sensitive to red): reds and greens that look alike\n"
                    "are moved apart, mostly towards blue.",
                    "For deuteranopia (less sensitive to green): reds and greens that look alike\n"
                    "are moved apart, mostly towards blue.",
                    "For tritanopia (less sensitive to blue): blues and greens, and yellows and pinks,\n"
                    "that look alike are moved apart, towards red and green."};
                for (int i = 0; i < 4; i++) {
                    if (ImGui::MenuItem(kModes[i], nullptr, *state.color_vision == i) && *state.color_vision != i) {
                        *state.color_vision = i;
                        choice.save_settings = true;
                    }
                    ImGui::SetItemTooltip("%s", kTips[i]);
                }
                ImGui::Separator();
                if (ImGui::BeginMenu("Strength", *state.color_vision != 0)) {
                    for (int percent : {25, 50, 75, 100}) {
                        char label[8];
                        std::snprintf(label, sizeof(label), "%d%%", percent);
                        if (ImGui::MenuItem(label, nullptr, *state.color_vision_strength == percent)
                            && *state.color_vision_strength != percent) {
                            *state.color_vision_strength = percent;
                            choice.save_settings = true;
                        }
                    }
                    ImGui::EndMenu();
                }
                ImGui::SetItemTooltip("How far the colours are moved. Lower keeps closer to the game's own colours.");
                ImGui::EndMenu();
            }
            ImGui::SetItemTooltip("Recolours the game for a color vision deficiency, so colours that look alike\n"
                                  "look apart.");
            ImGui::EndMenu();
        }
        if (begin_menu("Enhancements")) {
            if (ImGui::BeginMenu("Gameplay")) {
                if (ImGui::MenuItem("No Slowdown", nullptr, state.no_slowdown))
                    choice.action = MenuAction::ToggleNoSlowdown;
                ImGui::SetItemTooltip("Busy scenes run at full speed. On the console the game slows to half\n"
                                      "speed when a frame's work doesn't fit in a frame; here it gets the time\n"
                                      "it needs, as on a faster processor. The music keeps its speed, and no longer\n"
                                      "stops for a moment while the title screen and others load.");
                if (ImGui::MenuItem("Twin-Stick", nullptr, state.twin_stick))
                    choice.action = MenuAction::ToggleTwinStick;
                ImGui::SetItemTooltip("Aim the Power Star yourself, with the right stick or the mouse.\n"
                                      "Controller: left stick moves, right trigger fires, left trigger charges.\n"
                                      "Keyboard and mouse: WASD moves, left button fires, right button charges;\n"
                                      "Escape lets the mouse go.\n"
                                      "See the project site's Controls page for full details.");
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Graphics")) {
                const bool gpu = state.gpu_renderer && *state.gpu_renderer && state.gpu_running;
                if (ImGui::MenuItem("Smooth Scrolling", nullptr, state.smooth_scroll && gpu, gpu))
                    choice.action = MenuAction::ToggleSmoothScroll;
                ImGui::SetItemTooltip("%s", !gpu ? "Needs the GPU renderer (Debug > GPU Renderer)."
                                                 : "The backgrounds and everything moving with them scroll in even steps,\n"
                                                   "using fractions of a pixel, instead of the game's uneven whole-pixel\n"
                                                   "steps.");
                if (ImGui::MenuItem("Smooth Animations", nullptr, state.smooth_enemies && gpu, gpu))
                    choice.action = MenuAction::ToggleSmoothEnemies;
                if (!gpu)
                    ImGui::SetItemTooltip("Needs the GPU renderer (Debug > GPU Renderer).");
                else
                    ImGui::SetItemTooltip("Large enemies the game animates with a few drawings (the rail gunners,\n"
                                          "centipedes, palm trees, dragonflies, winged worms, the finned serpent and\n"
                                          "the crab-walker) move with a new pose every frame, made from the game's\n"
                                          "own drawings. The crab-walker is shown 4 frames late to glide between steps.");
                if (ImGui::MenuItem("Visual Effects", nullptr, state.lighting && gpu, gpu))
                    choice.action = MenuAction::ToggleLighting;
                ImGui::SetItemTooltip("%s", !gpu ? "Needs the GPU renderer (Debug > GPU Renderer)."
                                                 : "Adds many modern visual effects to the game: glows, sparks, smoother\n"
                                                   "skies and more. Only the picture changes; the game plays the same.");
                if (ImGui::MenuItem("Dark Cave", nullptr, state.dark_cave && gpu, gpu))
                    choice.action = MenuAction::ToggleDarkCave;
                ImGui::SetItemTooltip("%s", !gpu ? "Needs the GPU renderer (Debug > GPU Renderer)."
                                                 : "Stage 4's caves are dark: lit by the Bioship's own light, the Power\n"
                                                   "Star, shots and explosions."); 
                ImGui::Separator();
                if (ImGui::BeginMenu("Upscaler", !state.crt->enabled && gpu)) {
                    for (int scale : {1, 2, 3, 4}) {
                        char label[8];
                        std::snprintf(label, sizeof(label), scale > 1 ? "HQ%dx" : "Off", scale);
                        if (ImGui::MenuItem(label, nullptr, *state.hqx == scale)) {
                            *state.hqx = scale;
                            choice.save_settings = true;
                        }
                        if (scale == 2)
                            ImGui::SetItemTooltip("Recommended to activate 25%% scanlines when using this mode.");
                    }
                    if (ImGui::MenuItem("cleanEdge", nullptr, *state.hqx == kCleanEdge)) {
                        *state.hqx = kCleanEdge;
                        choice.save_settings = true;
                    }
                    ImGui::SetItemTooltip("torcado's cleanEdge: keeps the pixel art's hard edges and redraws\n"
                                          "its diagonals and slopes as clean lines, at the window's size.");
                    ImGui::BeginDisabled(*state.hqx != kCleanEdge);
                    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10);
                    ImGui::SliderFloat("Line Width", state.clean_edge_line_width, 0.45f, 1.14f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
                    if (ImGui::IsItemDeactivatedAfterEdit())
                        choice.save_settings = true;
                    ImGui::SetItemTooltip("cleanEdge only. Lower: thinner diagonal lines, closer to the original\n"
                                          "pixels. Higher: bolder lines and rounder corners. Default 1.00.\n"
                                          "Ctrl+click to type a value.");
                    ImGui::EndDisabled();
                    ImGui::EndMenu();
                }
                ImGui::SetItemTooltip("%s", !gpu ? "Needs the GPU renderer (Debug > GPU Renderer)."
                                            : state.crt->enabled ? "Turn the CRT shader off to use hqx."
                                                               : "hqx: smooths the pixel art's edges and diagonals at 2, 3 or 4 times the size.");
                if (ImGui::BeginMenu("Scanlines", !state.crt->enabled)) {
                    for (int percent : {0, 25, 50, 75, 100}) {
                        char label[8];
                        std::snprintf(label, sizeof(label), percent ? "%d%%" : "Off", percent);
                        if (ImGui::MenuItem(label, nullptr, *state.scanlines == percent)) {
                            *state.scanlines = percent;
                            choice.save_settings = true;
                        }
                    }
                    ImGui::EndMenu();
                }
                ImGui::SetItemTooltip(state.crt->enabled ? "Turn the CRT shader off to use simple scanlines."
                                                         : "Dark lines between the game's lines, without the CRT shader's other effects.");
                if (ImGui::MenuItem("CRT Shader", nullptr, state.crt->enabled)) {
                    state.crt->enabled = !state.crt->enabled;
                    choice.save_settings = true;
                }
                ImGui::SetItemTooltip("Scanlines, a phosphor mask and glow, like a CRT television.");
                if (ImGui::MenuItem("CRT Shader Settings...")) {
                    g_crt_window = true;
                    g_focus_crt_window = true;
                }
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu("Audio")) {
                if (ImGui::MenuItem("Extra Sound Channels", nullptr, state.extra_channels))
                    choice.action = MenuAction::ToggleExtraChannels;
                ImGui::SetItemTooltip("The sound effects play on sound chips of their own, so the music keeps all\n"
                                      "its notes. Off: as on the console, where an effect takes one of the music's\n"
                                      "channels while it plays. The pause sound still stops the music.");
                if (ImGui::BeginMenu("Surround")) {
                    if (ImGui::MenuItem("Auto", nullptr, state.surround) && !state.surround)
                        choice.action = MenuAction::ToggleSurround;
                    ImGui::SetItemTooltip("5.1 or 7.1 when the sound device has the speakers, stereo otherwise.");
                    if (ImGui::MenuItem("Off", nullptr, !state.surround) && state.surround)
                        choice.action = MenuAction::ToggleSurround;
                    ImGui::SetItemTooltip("Stereo, as on the console.");
                    ImGui::Separator();
                    for (const int hz : {80, 120}) {
                        char label[32];
                        std::snprintf(label, sizeof(label), "LFE Low-Pass: %d Hz", hz);
                        if (ImGui::MenuItem(label, nullptr, *state.surround_lfe == hz) && *state.surround_lfe != hz) {
                            *state.surround_lfe = hz;
                            choice.save_settings = true;
                        }
                        ImGui::SetItemTooltip("The highest sounds the LFE channel (the subwoofer) is given.");
                    }
                    ImGui::Separator();
                    ImGui::TextDisabled("Playing: %s", state.surround_channels == 8 ? "7.1" : state.surround_channels == 6 ? "5.1" : "stereo");
                    ImGui::EndMenu();
                }
                ImGui::SetItemTooltip("The music plays from the front speakers as in stereo, with a quieter, slightly\n"
                                      "delayed copy in the surround speakers and its bass in the subwoofer. The\n"
                                      "effects play mostly from the centre speaker; explosions spread round the\n"
                                      "room, and the ship's death and the big explosions sweep from the front to\n"
                                      "the back.");
                if (ImGui::MenuItem("Clear FM", nullptr, state.clear_fm))
                    choice.action = MenuAction::ToggleClearFm;
                ImGui::SetItemTooltip("The FM sound chip without the \"ladder effect\", the distortion of the first\n"
                                      "consoles' YM2612 that adds a buzzy hiss to quiet notes and fades. It sounds\n"
                                      "as the later consoles' chip does. Off: as the first consoles.");
                if (ImGui::MenuItem("Clean PSG", nullptr, state.clean_psg))
                    choice.action = MenuAction::ToggleCleanPsg;
                ImGui::SetItemTooltip("The square-wave chip (high notes, drums and noise) without the faint,\n"
                                      "out-of-tune overtones the port's simpler mixing let through.");
                if (ImGui::MenuItem("Model 1 Low-Pass", nullptr, state.low_pass))
                    choice.action = MenuAction::ToggleLowPass;
                ImGui::SetItemTooltip("The authentic Genesis sound: the output filter of the first Mega Drive /\n"
                                      "Genesis (Model 1), which softens the treble for a warmer, a bit more muddy\n"
                                      "sound, as through the console's own audio out. Off: the full, clear sound.");
                ImGui::EndMenu();
            }
            ImGui::EndMenu();
        }
        if (state.cheats && begin_menu("Cheats")) {
            Cheats& c = *state.cheats;
            auto item = [&](const char* label, bool& on, const char* tip) {
                if (ImGui::MenuItem(label, nullptr, on)) {
                    on = !on;
                    choice.cheats_changed = true;
                }
                ImGui::SetItemTooltip("%s", tip);
            };
            item("Invincibility", c.invincibility,
                 "Enemies, their shots and the level's walls don't destroy the Bioship;\n"
                 "it flies through them, as just after coming back.");
            item("Infinite Lives", c.infinite_lives, "Losing a Bioship doesn't use up a life.");
            item("Max Energy Seed Power", c.max_power,
                 "The Power Star's weapon is always at full power, as after three Energy Seeds\n"
                 "of its colour.");
            item("Infinite Continues", c.infinite_continues, "Continuing doesn't use up continues.");
            item("Rapid Fire", c.rapid_fire,
                 "Holding the autofire button (A, or the right trigger with Twin-Stick) fires four\n"
                 "times as fast, and every weapon may have four times as many shots on screen.");
            item("Fast Movement", c.fast_movement, "Every Bioship flies 1.5 times as fast.");
            item("Fast Plasma Wall Charge", c.fast_charge, "The Plasma Wall charges fully in a sixth of a second instead of 1.3 seconds.");
            ImGui::EndMenu();
        }
        // Debug stays the last menu.
        if (begin_menu("Debug")) {
            if (ImGui::BeginMenu("Stage Select")) {
                for (int stage = 1; stage <= kStages; stage++) {
                    char label[64];
                    std::snprintf(label, sizeof(label), "Stage %d: %s", stage, kStageNames[stage - 1]);
                    if (ImGui::MenuItem(label, nullptr, stage == state.stage)) {
                        choice.action = MenuAction::GoToStage;
                        choice.stage = stage;
                    }
                }
                ImGui::EndMenu();
            }
            ImGui::SetItemTooltip("Starts a new game at the stage chosen (a reset, then the title screens\n"
                                  "run through by themselves in a moment), with the Bioship from Ship Type.");
            if (ImGui::BeginMenu("Ship Type")) {
                for (int ship = 0; ship < kShips; ship++) {
                    char label[64];
                    std::snprintf(label, sizeof(label), "%s (%s)", kShipNames[ship], kShipSpeeds[ship]);
                    if (ImGui::MenuItem(label, nullptr, state.ship && *state.ship == ship) && state.ship) {
                        *state.ship = ship;
                        choice.save_settings = true;
                    }
                }
                ImGui::EndMenu();
            }
            ImGui::SetItemTooltip("The Bioship Stage Select starts with. Remembered between runs.");
            if (ImGui::MenuItem("Original Stage Select"))
                choice.action = MenuAction::OriginalStageSelect;
            ImGui::SetItemTooltip("Opens the game's own hidden stage select, as its code on the title screen\n"
                                  "does (a reset, then the code entered by itself in a moment). Player Select\n"
                                  "follows, for a one-player game.");
            if (ImGui::MenuItem("View Credits"))
                choice.action = MenuAction::ViewCredits;
            ImGui::SetItemTooltip("Shows the staff credits, as the game's own code on the title screen\n"
                                  "does (a reset, then the code entered by itself in a moment).");
            if (ImGui::MenuItem("Show Camera Position", nullptr, state.show_camera && *state.show_camera) && state.show_camera) {
                *state.show_camera = !*state.show_camera;
                choice.save_settings = true;
            }
            ImGui::SetItemTooltip("Shows the stage and where its camera is in the level (the left edge of\n"
                                  "the console's picture), in hexadecimal, in the top right corner.\n"
                                  "Handy for saying where something went wrong.");
            if (ImGui::MenuItem("GPU Renderer", nullptr, state.gpu_renderer && *state.gpu_renderer) && state.gpu_renderer)
                choice.action = MenuAction::ToggleGpuRenderer;
            ImGui::SetItemTooltip(state.gpu_renderer && *state.gpu_renderer && !state.gpu_running
                                  ? "On, but the GPU renderer couldn't start (it needs OpenGL 3.3): the CPU draws."
                                  : "Draws the console's picture on the graphics card instead of the CPU: the same\n"
                                    "picture, with less work for the CPU. Remembered between runs.");
            ImGui::Separator();
            if (ImGui::MenuItem("Open Settings Folder"))
                choice.action = MenuAction::OpenSettingsFolder;
            ImGui::SetItemTooltip("Opens the folder that holds settings.ini and the save states.");
            ImGui::EndMenu();
        }
        // At the right, inside the safe area (clear of a phone's camera cutout): with the touch
        // controls showing, an X to tap (Back is an edge swipe away); otherwise how to close.
        float right = ImGui::GetWindowWidth();
        SDL_Rect safe;
        if (SDL_GetWindowSafeArea(g_menu_window, &safe) && safe.w > 0)
            right = std::min(right, (float)(safe.x + safe.w));
        const float spacing = ImGui::GetStyle().ItemSpacing.x * 2;
        if (touch_shown()) {
            const ImVec2 size(ImGui::GetFrameHeight() * 2.5f, ImGui::GetFrameHeight());
            ImGui::SameLine(right - size.x - spacing);
            if (ImGui::Button("X##close", size))
                menu_toggle();
        } else {
#ifdef __ANDROID__
            const char* hint = "Back to close";
#else
            const char* hint = "F1 to close";
#endif
            ImGui::SameLine(right - ImGui::CalcTextSize(hint).x - spacing);
            ImGui::TextDisabled("%s", hint);
        }
        ImGui::EndMainMenuBar();
    }
    if (g_open && g_crt_window && crt_settings_window(*state.crt))
        choice.save_settings = true;
    if (g_open)
        choice.save_settings |= controls_window();
    const bool show_camera = state.show_camera && *state.show_camera && state.stage > 0;
    if (*state.show_fps || show_camera) {
        const ImGuiViewport* view = ImGui::GetMainViewport();
        const float top = view->Pos.y + (g_open ? ImGui::GetFrameHeight() : 0.0f) + 6.0f;
        float right = view->Pos.x + view->Size.x - 6.0f;
        SDL_Rect safe;                              // clear of a phone's camera cut-out
        if (SDL_GetWindowSafeArea(g_menu_window, &safe) && safe.w > 0)
            right = std::min(right, (float)(safe.x + safe.w) - 6.0f);
        ImGui::SetNextWindowPos(ImVec2(right, top), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
        ImGui::SetNextWindowBgAlpha(0.5f);
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize
                                     | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing
                                     | ImGuiWindowFlags_NoSavedSettings;
        if (ImGui::Begin("##fps", nullptr, flags)) {
            if (*state.show_fps) {
                ImGui::Text("%.0f fps", state.fps);
                if (state.game_fps > 0.0f && std::fabs(state.game_fps - state.fps) > 0.5f)
                    ImGui::Text("game %.1f", state.game_fps);
            }
            if (show_camera)
                ImGui::Text("Stage %d  X %04X  Y %04X", state.stage, state.camera_x & 0xFFFF, state.camera_y & 0xFFFF);
        }
        ImGui::End();
    }
    draw_hint();
    draw_notices();
    if (!g_open)
        touch_draw();                               // (the touch controls, behind the notices; not with the menu open)
    ImGui::Render();
    return choice;
}

void menu_hint(const char* text, double seconds)
{
    g_hint = {text, SDL_GetTicks() + (Uint64)(seconds * 1000)};
}

void menu_hint_text(const char* text)
{
    g_hint.text = text;
}

void menu_notice(const char* text, double seconds)
{
    g_notices.push_back({text, SDL_GetTicks() + (Uint64)(seconds * 1000)});
}

void menu_render()
{
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}
