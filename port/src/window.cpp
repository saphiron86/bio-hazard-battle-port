// The playable window, as the Castle of Illusion port's: an OpenGL 3.3 window where the display
// (display.cpp, CoI's) draws the frame, through an upscaler or the CRT shader if chosen, and the
// F1 menu (menu.cpp) draws over it; an audio stream for the sound; the keyboard and up to two
// controllers as the console's pads. Settings are kept in settings.ini (settings.h).
//
// Pacing, as CoI's: with V-Sync on a display at a whole multiple of 60 Hz (60, 120, 180, 240),
// each game frame is shown for exactly that many refreshes, counted by refresh, so every picture
// lasts the same time (the game runs a fraction faster or slower than the console's 59.92 Hz to
// match, and the sound is resampled the same way). On a display at 120 Hz or more that isn't a
// multiple (144, 165), the port times its own pictures at twice the console's rate, 119.84 a
// second, each game frame shown for exactly two of them: with G-Sync or FreeSync the display
// refreshes as each picture comes, so every frame lasts the same time (counted by refresh at 144,
// frames would last 2 or 3 refreshes, 2.4 on average: a stutter in a steady scroll); without it
// the pictures land on its refreshes as unevenly as before. Neither can be asked of the display
// through SDL, so this needs no setting. At other rates, or without V-Sync, game frames come due
// by the clock. Either way a small correction to the sound's rate (at most 2%) holds the
// sound waiting to be played near 50 ms. (Until Smooth Scrolling this port ran frames whenever the
// sound queue ran low, which at 60 Hz gave some refreshes no new frame and some two: a judder
// that shows in a steady scroll.)
//
// Keys and buttons are Game > Controls...'s (bindings.h, CoI's): by default arrows, Z = A,
// X = B, C = C, Enter = Start for player 1 and WASD, F/G/H, Tab for player 2; the first controller
// is player 1's, the second player 2's (d-pad or left stick, X = A, A = B, B = C, Menu = Start on
// an Xbox pad). Fixed: F1 or View (let go) the menu; F2, F3, F4 Mode > Modern, Classic, Custom; Alt+Enter
// or F11 full screen; Ctrl+R reset;
// Alt+F4 quits.
//
// Save states, as CoI has them: F5 saves, F7 loads (remappable); on a controller, View held with
// LB saves and with RB loads (and then the menu stays as it was). The slot is Game > Save Slot's
// (1-5); the files are states/slotN.state in the settings folder, each with a picture of the
// game as it was saved (slotN.ppm, Save Slot's tooltips). What happened shows as a notice.
// Screenshots (F12, Share; remappable): screenshots/ in the settings folder (screenshot.h).
#include "window.h"
#include "frame_timing.h"
#include "stages.h"

#include "bindings.h"
#include "bus.h"
#include "color_vision.h"
#include "controls_menu.h"
#include "display.h"
#include "menu.h"
#include "opposites.h"
#include "screenshot.h"
#include "settings.h"
#include "update_check.h"
#include "surround.h"
#include "touch.h"
#ifdef __ANDROID__
#include "android_pacing.h"
#endif
#if defined(__linux__) && !defined(__ANDROID__)
#include "icon_data.h"
#endif

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

constexpr int kHeight = 224;
constexpr int kSlots = 5;
#ifdef __ANDROID__
constexpr const char* kMenuHint = "Tap the menu button or press Back to open the Menu";
#else
constexpr const char* kMenuHint = "Press F1 to open the Menu";
#endif

std::string state_path(int slot)
{
    const std::string dir = settings_folder();
    return dir.empty() ? dir : dir + "states/slot" + std::to_string(slot) + ".state";
}

bool read_file(const std::string& path, std::vector<uint8_t>& out)
{
    std::ifstream f(std::filesystem::u8path(path), std::ios::binary);
    if (!f)
        return false;
    out.assign(std::istreambuf_iterator<char>(f), {});
    return true;
}

struct Pads {
    SDL_Gamepad* pad[2] = {};

    void added(SDL_JoystickID id)
    {
        for (SDL_Gamepad* p : pad)
            if (p && SDL_GetGamepadID(p) == id)
                return;
        for (SDL_Gamepad*& p : pad)
            if (!p) {
                p = SDL_OpenGamepad(id);
                if (p)
                    std::printf("Controller %d: %s\n", int(&p - pad) + 1, SDL_GetGamepadName(p));
                return;
            }
    }
    void removed(SDL_JoystickID id)
    {
        for (SDL_Gamepad*& p : pad)
            if (p && SDL_GetGamepadID(p) == id) {
                SDL_CloseGamepad(p);
                p = nullptr;
            }
    }
};

}  // namespace

int run_window(WindowHost& host)
{
#ifdef __ANDROID__
    // Landscape only, either way up, and always fullscreen. Back (the gesture or button) opens
    // and closes the menu instead of closing the app (as CoI's).
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
#endif
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }
    Settings settings = load_settings();
    settings.save_slot = std::clamp(settings.save_slot, 1, kSlots);
    color_vision::set(settings.color_vision, settings.color_vision_strength);
    controls_menu_init(&settings);
    if (host.set_wide_play)
        host.set_wide_play(true);                   // (it comes with widescreen)
    if (host.set_widescreen)
        host.set_widescreen(settings.widescreen);
    if (host.set_no_slowdown)
        host.set_no_slowdown(settings.no_slowdown);
    if (host.set_cheats)
        host.set_cheats(settings.cheats);
    const bool wide_play_available = host.wide_play_available && host.wide_play_available();

    // The sound: a stream on the default device, opened in its own format (as CoI's).
    const SDL_AudioSpec spec = {SDL_AUDIO_S16, 2, host.sample_rate};
    const SDL_AudioSpec forced = {SDL_AUDIO_S16, host.force_surround, host.sample_rate};
    const SDL_AudioDeviceID audio_device = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,
                                                               host.force_surround ? &forced : nullptr);
    SDL_AudioStream* audio = nullptr;
    if (audio_device) {
        audio = SDL_CreateAudioStream(&spec, nullptr);
        if (audio && !SDL_BindAudioStream(audio_device, audio)) {
            SDL_DestroyAudioStream(audio);
            audio = nullptr;
        }
        SDL_ResumeAudioDevice(audio_device);
    }
    if (!audio)
        std::fprintf(stderr, "no sound: %s\n", SDL_GetError());
    // Surround: the stream takes 6 or 8 channels while the device has them (and the setting is
    // Auto), and stereo otherwise. Looked at again now and then: the device may change, or its
    // speakers. The sound already queued keeps the format it came in.
    Surround surround(host.sample_rate);
    std::vector<int16_t> surround_audio;
    int surround_channels = 0;                      // 0: stereo
    auto update_surround = [&] {
        SDL_AudioSpec device;
        int wanted = 0;
        const bool known = audio && SDL_GetAudioDeviceFormat(audio_device, &device, nullptr);
        if (known && settings.surround)
            wanted = host.force_surround ? host.force_surround : device.channels >= 8 ? 8 : device.channels >= 6 ? 6 : 0;
        if (wanted)
            surround.set(wanted, settings.surround_lfe);
        if (wanted == surround_channels)
            return;
        surround_channels = wanted;
        std::printf("Surround: %s%s (the device: %d channels)\n", wanted == 8 ? "7.1" : wanted == 6 ? "5.1" : "off (stereo)",
                    host.force_surround && wanted ? ", forced" : "", known ? device.channels : 0);
        surround.clear();
        if (host.set_surround)
            host.set_surround(wanted != 0);
        const SDL_AudioSpec format = {SDL_AUDIO_S16, wanted ? wanted : 2, host.sample_rate};
        SDL_SetAudioStreamFormat(audio, &format, nullptr);
    };
    update_surround();
    auto audio_frame_bytes = [&] { return (surround_channels ? surround_channels : 2) * 2; };

    // All the settings that change the game's code are in: translated for them, before the window
    // is there (it would stand black meanwhile).
    if (host.set_audio)
        host.set_audio(settings.music_volume, settings.effects_volume, settings.extra_channels);
    if (host.set_twin_stick)
        host.set_twin_stick(settings.twin_stick);
    if (host.start)
        host.start();

    // OpenGL 3.3 core: the display draws the frame (through the CRT shader when it is on)
    // and the menu draws over it at the window's own resolution.
#ifdef __ANDROID__
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);       // OpenGL ES 3.0
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    settings.fullscreen = true;
#else
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_Window* window = SDL_CreateWindow("Bio-Hazard Battle", (settings.widescreen ? 400 : 320) * 3, kHeight * 3,
                                          SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE
                                              | (settings.fullscreen ? SDL_WINDOW_FULLSCREEN : 0));
    SDL_GLContext gl = window ? SDL_GL_CreateContext(window) : nullptr;
    if (!gl) {
        std::fprintf(stderr, "Could not create the window with OpenGL 3.3: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_MakeCurrent(window, gl);
#ifdef __ANDROID__
    android_pacing_init(window);
#endif
    touch_init(window);
#if defined(__linux__) && !defined(__ANDROID__)
    // The window's icon (Windows takes it from bhb.exe): icon/bhb.png, built in by CMakeLists.txt.
    if (SDL_Surface* icon = SDL_LoadPNG_IO(SDL_IOFromConstMem(kIconPng, sizeof(kIconPng)), true)) {
        SDL_SetWindowIcon(window, icon);
        SDL_DestroySurface(icon);
    }
#endif
    bool vsync_on = settings.vsync && SDL_GL_SetSwapInterval(1);
    if (!vsync_on)
        SDL_GL_SetSwapInterval(0);
    Display display;
    if (!display.init(window)) {
        std::fprintf(stderr, "Could not set up the display.\n");
        return 1;
    }
    menu_init(window, gl);
    bool gpu_running = settings.gpu_renderer && host.set_gpu_renderer && host.set_gpu_renderer(true);
    std::printf("GPU renderer: %s\n", gpu_running ? "on" : settings.gpu_renderer ? "failed (the CPU's draws)" : "off");
    auto apply_smooth_scroll = [&] {                // (the GPU renderer's only: CPU stays whole pixels)
        if (host.set_smooth_scroll)
            host.set_smooth_scroll(settings.smooth_scroll && gpu_running);
    };
    apply_smooth_scroll();
    auto apply_smooth_enemies = [&] {               // (likewise: visual enhancements are the GPU's)
        if (host.set_smooth_enemies)
            host.set_smooth_enemies(settings.smooth_enemies && gpu_running);
    };
    auto apply_glow = [&] {                         // (likewise: Visual Effects and Dark Cave)
        if (host.set_glow)
            host.set_glow(settings.lighting && gpu_running);
        if (host.set_dark_cave)
            host.set_dark_cave(settings.dark_cave && gpu_running);
    };
    apply_glow();
    // The upscaler (hqx, cleanEdge) as shown: off while the CPU draws (the setting is kept).
    auto shown_hqx = [&] { return gpu_running ? settings.hqx : 1; };
    apply_smooth_enemies();
    unsigned gpu_texture = 0;                       // the GPU renderer's last frame
    int layers_hqx = 1;                             // the upscaler the last frame's layers were drawn for (1: none)
    int layers_failed = 0;                          // the one draw_layers couldn't do (no hqx or cleanEdge program)
    menu_hint(kMenuHint, 5.0);
    if (settings.check_for_updates)
        update_check_start();

    // Game > Save Slot's lines: "Slot N: Empty", or when it was saved.
    std::string slot_labels[kSlots];
    auto update_slot_label = [&](int slot) {
        char label[96];
        std::vector<uint8_t> data;
        int64_t time = 0;
        int stage = 0;
        if (!read_file(state_path(slot), data))
            std::snprintf(label, sizeof(label), "Slot %d: Empty", slot);
        else if (!host.state_info(data, time, stage))
            std::snprintf(label, sizeof(label), "Slot %d: (can't be loaded)", slot);
        else {
            char when[32] = "";
            const std::time_t t = (std::time_t)time;
            if (const std::tm* tm = std::localtime(&t))
                std::strftime(when, sizeof(when), "%d %b %H:%M", tm);
            const std::string where = stage > 0 && stage <= kStages
                                          ? "Stage " + std::to_string(stage) + " " + kStageNames[stage - 1]
                                          : "Not in a stage";
            std::snprintf(label, sizeof(label), "Slot %d: %s, %s", slot, where.c_str(), when);
        }
        slot_labels[slot - 1] = label;
    };
    for (int slot = 1; slot <= kSlots; slot++)
        update_slot_label(slot);
    // Each slot's picture (Game > Save Slot's tooltips): the game as the window showed it when the
    // state was saved, at most kSlotPictureWidth pixels across, kept beside the state as
    // slotN.ppm (binary PPM, so it opens in an image viewer too). As CoI's.
    constexpr int kSlotPictureWidth = 640;
    SlotPicture slot_pictures[kSlots];
    auto slot_picture_path = [](int slot) {
        const std::string state = state_path(slot);
        return state.empty() ? state : state.substr(0, state.size() - 6) + ".ppm";   // (".state")
    };
    auto update_slot_picture = [&](int slot) {
        SlotPicture& p = slot_pictures[slot - 1];
        std::ifstream file(std::filesystem::u8path(slot_picture_path(slot)), std::ios::binary);
        std::string magic;
        int w = 0, h = 0, max = 0;
        if (file && file >> magic >> w >> h >> max && magic == "P6" && max == 255 && w > 0 && h > 0
            && w <= kSlotPictureWidth && h <= kSlotPictureWidth) {
            file.get();                             // (the one whitespace after the header)
            std::vector<uint8_t> rgb((size_t)w * h * 3);
            if (file.read(reinterpret_cast<char*>(rgb.data()), (std::streamsize)rgb.size())) {
                p.texture = display.rgb_texture(rgb.data(), w, h, p.texture);
                p.width = w, p.height = h;
                return;
            }
        }
        display.free_texture(p.texture);
        p = SlotPicture{};
    };
    // The picture just drawn (before the menu is drawn over it), shrunk, as slot `slot`'s.
    auto save_slot_picture = [&](int slot) {
        std::vector<uint8_t> rgb;
        int w = 0, h = 0;
        std::error_code ec;
        const std::string path = slot_picture_path(slot);
        if (!display.read_picture(rgb, w, h)) {
            std::filesystem::remove(std::filesystem::u8path(path), ec);
            update_slot_picture(slot);
            return;
        }
        const int tw = std::min(w, kSlotPictureWidth), th = std::max(1, std::min(kSlotPictureWidth, h * tw / w));
        std::vector<uint8_t> small((size_t)tw * th * 3);
        for (int y = 0; y < th; y++)                // each pixel the average of the ones it covers
            for (int x = 0; x < tw; x++) {
                const int x0 = x * w / tw, x1 = std::max(x0 + 1, (x + 1) * w / tw);
                const int y0 = y * h / th, y1 = std::max(y0 + 1, (y + 1) * h / th);
                for (int c = 0; c < 3; c++) {
                    int sum = 0;
                    for (int sy = y0; sy < y1; sy++)
                        for (int sx = x0; sx < x1; sx++)
                            sum += rgb[((size_t)sy * w + sx) * 3 + c];
                    small[((size_t)y * tw + x) * 3 + c] = (uint8_t)(sum / ((x1 - x0) * (y1 - y0)));
                }
            }
        if (FILE* f = std::fopen(path.c_str(), "wb")) {
            std::fprintf(f, "P6\n%d %d\n255\n", tw, th);
            const bool written = std::fwrite(small.data(), 1, small.size(), f) == small.size();
            if (std::fclose(f) != 0 || !written)
                std::filesystem::remove(std::filesystem::u8path(path), ec);
        }
        update_slot_picture(slot);
    };
    for (int slot = 1; slot <= kSlots; slot++)
        update_slot_picture(slot);
    int picture_slot = 0;                           // a save's picture is to be kept after this draw

    auto save_slot = [&] {
        const int slot = settings.save_slot;
        const std::string path = state_path(slot);
        bool ok = !path.empty();
        if (ok) {
            const std::vector<uint8_t> data = host.save();
            std::error_code ec;
            std::filesystem::create_directories(std::filesystem::u8path(path).parent_path(), ec);
            std::ofstream f(std::filesystem::u8path(path), std::ios::binary);
            f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
            ok = bool(f);
        }
        char text[96];
        if (ok) {
            std::snprintf(text, sizeof(text), "Saved to slot %d", slot);
            update_slot_label(slot);
            picture_slot = slot;
        } else {
            std::snprintf(text, sizeof(text), "Could not save to slot %d", slot);
            std::fprintf(stderr, "Could not write %s\n", path.c_str());
        }
        menu_notice(text, 2.0);
    };
    auto load_slot = [&] {
        const int slot = settings.save_slot;
        char text[160];
        std::vector<uint8_t> data;
        std::string error;
        if (!read_file(state_path(slot), data))
            std::snprintf(text, sizeof(text), "Slot %d is empty", slot);
        else if (!host.load(data, error))
            std::snprintf(text, sizeof(text), "Slot %d %s", slot, error.c_str());
        else {
            if (audio)
                SDL_ClearAudioStream(audio);    // (the old sound would play on over the new)
            std::snprintf(text, sizeof(text), "Loaded slot %d", slot);
        }
        menu_notice(text, 2.0);
    };
    // Twin-Stick's devices: the keyboard with the mouse (kKeyboard) and each controller (its SDL
    // id, never 0). Until one picks 2PLAY START on the title menu, all of them are player 1's
    // (only player 1's buttons work the game's menus); then that one is player 1's and every
    // other player 2's, until a reset, Stage Select or the next start picked. The device picking
    // is the last to press Start, A, B or C (`last_confirm`).
    constexpr SDL_JoystickID kKeyboard = 0;
    bool two_players = false;
    SDL_JoystickID player1_device = kKeyboard, last_confirm = kKeyboard;
    uint8_t was_held[3] = {};                       // the keyboard's, then each controller's buttons
    auto player_of = [&](SDL_JoystickID device) { return two_players && device != player1_device ? 1 : 0; };
    auto forget_players = [&] { two_players = false; };
    // Twin-Stick: the game's own screens work with the mouse while the window doesn't hold it.
    // A left click on the Sega logo, the title or the demo presses Start. In the vertical menus
    // (the title's, Continue) pointing at an item moves the cursor there, a left click picks it.
    // In Player Select and Options the cursor is stepped toward what the mouse points at with
    // the D-pad, as a player would (so the game's sounds play), and a click's buttons follow once
    // it is there. Every press goes through `presses`: held 2 frames, then 3 let go.
    int shown_width = 320;                          // the last picture's width in game pixels
    auto twin_on = [&] { return settings.twin_stick; };
    std::deque<uint8_t> presses;
    uint8_t press_now = 0;
    Opposites opposites[2];                         // each player's left with right, up with down
    int press_hold = 0, press_gap = 0;
    int ship_target = -1, options_target = -1;      // where the cursor is going (-1 nowhere)
    int ship_tried = -1, ship_tried_from = -1;      // Player Select's last step: to and from
    std::vector<uint8_t> on_arrival;                // a click's buttons, once it is there
    auto click_at_target = [&](std::initializer_list<uint8_t> buttons) { on_arrival.assign(buttons); };
    auto forget_input = [&] {                       // (a reset: nothing more from before it)
        forget_players();
        presses.clear();
        on_arrival.clear();
        press_hold = press_gap = 0;
        ship_target = options_target = ship_tried = ship_tried_from = -1;
    };
    // The mouse's place in the console's screen pixels (its 320 x 224, widescreen's strips
    // outside): false if no picture is drawn.
    auto to_game = [&](float mx, float my, float& gx, float& gy) {
        int px, py, pw, ph, out_w, out_h;
        display.picture_area(px, py, pw, ph);
        SDL_GetWindowSizeInPixels(window, &out_w, &out_h);
        if (pw <= 0 || ph <= 0)
            return false;
        const float density = SDL_GetWindowPixelDensity(window);
        const float top = float(out_h - py - ph);
        gx = (mx * density - px) / pw * shown_width - std::max(0, shown_width - 320) / 2;
        gy = (my * density - top) / ph * kHeight;
        return true;
    };
    auto ship_box = [&](float mx, float my) {       // Player Select's boxes: the screen's quarters
        float gx, gy;
        if (!host.player_select || menu_open() || host.player_select(0) < 0 || !to_game(mx, my, gx, gy))
            return -1;
        if (gx < 0 || gx >= 320 || gy < 24 || gy >= 218)
            return -1;
        return (gx >= 160 ? 1 : 0) + (gy >= 119 ? 2 : 0);
    };
    auto options_row = [&](float mx, float my) {    // Options: its rows from Y 80, 16 apart, from X 80
        float gx, gy;
        if (!host.options || menu_open() || host.options() < 0 || !to_game(mx, my, gx, gy))
            return -1;
        const int row = (int)std::floor((gy - 80 + 1) / 16.0f);
        return row < 0 || row > 3 || gx < 72 || gx > 252 ? -1 : row;
    };
    auto game_menu_item = [&](float mx, float my) {
        int x, y, count, cursor;
        float gx, gy;
        if (!host.game_menu || menu_open() || !host.game_menu(x, y, count, cursor) || !to_game(mx, my, gx, gy))
            return -1;
        // (Each item's band: its 14 rows of text and the gap under it; the texts are up to 12
        // characters.)
        const int item = (int)std::floor((gy - y + 1) / 16.0f);
        if (item < 0 || item >= count || gx < x - 8 || gx > x + 12 * 8 + 8)
            return -1;
        return item;
    };
    // A left click (or, on a touch screen, a tap outside a stage that is on no control) on the
    // game's screens, Twin-Stick: Start on the logo, the title or the demo; a menu's item
    // picked; Player Select's ship chosen. (Options' rows: a left click steps the row on.)
    auto left_click = [&](float mx, float my) {
        if (!twin_on())
            return;
        if (host.attract && host.attract() && !menu_open())
            presses.push_back(BTN_START);
        else if (const int item = game_menu_item(mx, my); item >= 0) {
            host.game_menu_pick(item);
            presses.push_back(BTN_A);
        } else if (const int ship = ship_box(mx, my); ship >= 0) {
            ship_target = ship;
            click_at_target({BTN_A});
        } else if (const int row = options_row(mx, my); row >= 0) {
            options_target = row;
            if (row == 3)
                click_at_target({BTN_A});
            else if (row == 2)
                click_at_target({BTN_RIGHT, BTN_A});
            else
                click_at_target({BTN_RIGHT});
        }
    };
    auto fullscreen = [&] { return (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0; };
    bool running = true;
    auto act = [&](const MenuChoice& choice) {
        switch (choice.action) {
        case MenuAction::Reset:
            forget_input();
            host.reset();
            if (audio)
                SDL_ClearAudioStream(audio);
            std::printf("Reset\n");
            break;
        case MenuAction::Exit: running = false; break;
        case MenuAction::ToggleWidescreen:
        case MenuAction::ToggleNoSlowdown:
        case MenuAction::ToggleTwinStick:
        case MenuAction::ToggleSmoothScroll:
        case MenuAction::ToggleSmoothEnemies:
        case MenuAction::ToggleLighting:
        case MenuAction::ToggleDarkCave:
        case MenuAction::ToggleExtraChannels:
        case MenuAction::ToggleSurround:
        case MenuAction::ToggleClearFm:
        case MenuAction::ToggleCleanPsg:
        case MenuAction::ToggleLowPass:
        case MenuAction::SetMode:
            if (choice.action == MenuAction::ToggleWidescreen)
                settings.widescreen = !settings.widescreen;
            else if (choice.action == MenuAction::ToggleNoSlowdown)
                settings.no_slowdown = !settings.no_slowdown;
            else if (choice.action == MenuAction::ToggleTwinStick)
                settings.twin_stick = !settings.twin_stick;
            else if (choice.action == MenuAction::ToggleSmoothScroll)
                settings.smooth_scroll = !settings.smooth_scroll;
            else if (choice.action == MenuAction::ToggleSmoothEnemies)
                settings.smooth_enemies = !settings.smooth_enemies;
            else if (choice.action == MenuAction::ToggleLighting)
                settings.lighting = !settings.lighting;
            else if (choice.action == MenuAction::ToggleDarkCave)
                settings.dark_cave = !settings.dark_cave;
            else if (choice.action == MenuAction::ToggleExtraChannels)
                settings.extra_channels = !settings.extra_channels;
            else if (choice.action == MenuAction::ToggleSurround)
                settings.surround = !settings.surround;
            else if (choice.action == MenuAction::ToggleClearFm)
                settings.clear_fm = !settings.clear_fm;
            else if (choice.action == MenuAction::ToggleCleanPsg)
                settings.clean_psg = !settings.clean_psg;
            else if (choice.action == MenuAction::ToggleLowPass)
                settings.low_pass = !settings.low_pass;
            if (choice.action == MenuAction::SetMode) {
                // As CoI's Quick Settings: leaving Custom keeps its settings for coming back.
                const Mode mode = (Mode)std::clamp(choice.mode, 0, (int)Mode::Custom);
                if ((Mode)settings.mode == Mode::Custom)
                    settings.custom = look_of(settings);
                set_look(settings, mode == Mode::Custom ? settings.custom : mode_look(mode));
                settings.mode = (int)mode;
            } else if ((Mode)settings.mode != Mode::Custom && look_of(settings) != mode_look((Mode)settings.mode)) {
                settings.mode = (int)Mode::Custom;  // one of its settings changed by hand
            }
            apply_smooth_scroll();
            apply_smooth_enemies();
            apply_glow();
            if (host.set_no_slowdown)
                host.set_no_slowdown(settings.no_slowdown);
            if (host.set_widescreen)
                host.set_widescreen(settings.widescreen);
            update_surround();
            save_settings(settings);
            break;
        case MenuAction::GoToStage:
            if (host.go_to_stage) {
                forget_input();
                host.go_to_stage(choice.stage, settings.debug_ship);
                if (audio)
                    SDL_ClearAudioStream(audio);
                std::printf("Stage %d\n", choice.stage);
            }
            break;
        case MenuAction::ToggleGpuRenderer:
            settings.gpu_renderer = !settings.gpu_renderer;
            if (host.set_gpu_renderer)
                gpu_running = host.set_gpu_renderer(settings.gpu_renderer);
            apply_smooth_scroll();
            apply_smooth_enemies();
            apply_glow();
            save_settings(settings);
            break;
        case MenuAction::ViewCredits:
            if (host.go_to_credits) {
                forget_input();
                host.go_to_credits();
                if (audio)
                    SDL_ClearAudioStream(audio);
                std::printf("Credits\n");
            }
            break;
        case MenuAction::OriginalStageSelect:
            if (host.go_to_stage_select) {
                forget_input();
                host.go_to_stage_select();
                if (audio)
                    SDL_ClearAudioStream(audio);
                std::printf("Stage select\n");
            }
            break;
        case MenuAction::ToggleFullscreen:
            // (The new state is decided first: the switch may or may not have happened when
            // SDL_SetWindowFullscreen returns, so the window can't be asked afterwards.)
            settings.fullscreen = !fullscreen();
            SDL_SetWindowFullscreen(window, settings.fullscreen);
            save_settings(settings);
            break;
        case MenuAction::OpenSettingsFolder:
            // file:///C:/... on Windows, file:///home/... elsewhere (the path starts with its own /).
            if (const std::string dir = settings_folder();
                !dir.empty() && !SDL_OpenURL(((dir[0] == '/' ? "file://" : "file:///") + dir).c_str()))
                std::fprintf(stderr, "Could not open %s: %s\n", dir.c_str(), SDL_GetError());
            break;
        case MenuAction::OpenReleases:
            if (!SDL_OpenURL(kReleasesUrl))
                std::fprintf(stderr, "Could not open %s: %s\n", kReleasesUrl, SDL_GetError());
            break;
        case MenuAction::ToggleUpdateCheck:
            settings.check_for_updates = !settings.check_for_updates;
            if (settings.check_for_updates)
                update_check_start();
            save_settings(settings);
            break;
        case MenuAction::SaveState: save_slot(); break;
        case MenuAction::LoadState: load_slot(); break;
        case MenuAction::ChooseSaveSlot:
            settings.save_slot = std::clamp(choice.save_slot, 1, kSlots);
            save_settings(settings);
            break;
        case MenuAction::None: break;
        }
        if (choice.cheats_changed && host.set_cheats)
            host.set_cheats(settings.cheats);
        if (choice.save_settings || choice.cheats_changed)
            save_settings(settings);
    };

    Pads pads;
    std::vector<uint32_t> pixels;
    std::vector<int16_t> sound;
    const double native_hz = host.frame_rate;
    const uint64_t frame_ns = uint64_t(1e9 / native_hz);
    uint64_t next_frame = SDL_GetTicksNS(), last_tick = next_frame;
    double owed = 0;                                // game frames due but not yet run (V-Sync, by the clock)
    int refreshes_per_frame = 0, refresh_phase = 0; // locked to a multiple of 60 Hz (0: not locked)
    int pacing = -1;                                // the pacing now: 0 clock, 1 locked, 2 timed pictures
    uint64_t next_picture = 0;                      // timed pictures: when the next one is due
    float audio_ratio = 1.0f;
    float fps = 0, game_fps = 0;
    int fps_shown = 0, fps_run = 0;
    long long fps_run_total = 0;                    // game frames run (--shot-at)
    uint64_t fps_since = SDL_GetTicksNS();
    bool view_combo = false;                        // View was held with LB or RB (no menu as it's let go)
    bool screenshot_due = false;
    // Twin-Stick: in a stage, unpaused, with the menu closed, the window holds the mouse (hidden,
    // relative motion) and its movement aims player 1's Power Star, like a stick: the motion adds
    // up in `mouse_aim`, kept within kMouseReach of the middle, and the aim is its direction. So the
    // aim is the player's alone, not changed by the ship moving. Game > Mouse Sensitivity scales
    // the motion (100%: kMouseReach of the window's units from one side to the middle). F1 (the
    // menu), pausing or leaving the window lets the mouse go; so does Escape, until a click in the
    // window (which doesn't fire). The right stick takes over until the mouse moves.
    constexpr float kMouseReach = 60.0f;
    bool mouse_aims = false, mouse_held = false;
    bool mouse_let_go = false;                      // (Escape)
    int in_game_for = 0;                            // frames (the attract demo's last two look like a game)
    bool buttons_up_first = false;                  // (the click taking the mouse back: not a shot)
    float mouse_aim[2] = {0, 0};
    // The window's first picture, which holds everything up, is a black one, before the game
    // starts. Classic starts the game at once, as it always has.
    if ((Mode)settings.mode != Mode::Classic)
        display.show_black();
    while (running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            const bool finger = e.type >= SDL_EVENT_FINGER_DOWN && e.type <= SDL_EVENT_FINGER_CANCELED;
            if (!finger || !menu_open())            // the menu takes touches as clicks while open
                touch_event(e);
            if (float tx, ty; touch_tap(tx, ty) && !menu_open()) {
                int ww, wh;                         // (a tap on the game's screens: as a click)
                SDL_GetWindowSize(window, &ww, &wh);
                left_click(tx * ww, ty * wh);
            }
#ifdef __ANDROID__
            if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_AC_BACK && !e.key.repeat) {
                menu_toggle();                      // Back opens and closes the menu
                touch_release();
                continue;
            }
            if (e.type == SDL_EVENT_DID_ENTER_FOREGROUND)   // the window has a new surface
                android_pacing_set_window(window);
#endif
            if (menu_event(e))
                continue;
            // A touch also comes as a mouse click and movement (for the menu, above): the game
            // takes touches from the touch controls only, so a finger on the D-pad isn't a shot.
            if ((e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP)
                && e.button.which == SDL_TOUCH_MOUSEID)
                continue;
            if (e.type == SDL_EVENT_MOUSE_MOTION && e.motion.which == SDL_TOUCH_MOUSEID)
                continue;
            // Buttons bound to the menu, Save, Load and Screenshot (not View held with one: below).
            if (const int pressed = controls_pad_pressed(); pressed != bindings::kPadNone) {
                SDL_Gamepad* pad = SDL_GetGamepadFromID(e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION ? e.gaxis.which : e.gbutton.which);
                const bool view = pad && SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_BACK);
                if (pressed == bindings::g_bindings.at(bindings::Pad, 0, bindings::Menu)) {
                    menu_toggle(true);
                    continue;
                }
                if (!view && !menu_open() && (pressed == bindings::g_bindings.at(bindings::Pad, 0, bindings::SaveState)
                                              || pressed == bindings::g_bindings.at(bindings::Pad, 0, bindings::LoadState))) {
                    act({pressed == bindings::g_bindings.at(bindings::Pad, 0, bindings::SaveState) ? MenuAction::SaveState
                                                                                                    : MenuAction::LoadState});
                    continue;
                }
                if (pressed == bindings::g_bindings.at(bindings::Pad, 0, bindings::Screenshot)) {
                    screenshot_due = true;
                    continue;
                }
            }
            switch (e.type) {
            case SDL_EVENT_QUIT: running = false; break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                if (mouse_let_go && !menu_open()) {
                    mouse_let_go = false;
                    buttons_up_first = true;
                }
                // Options: a left click steps the row's setting on (Right), a right click back
                // (Left), and Sound Test then plays it (A); on Exit, either leaves (A).
                if (const int row = mouse_held ? -1 : options_row(e.button.x, e.button.y);
                    row >= 0 && (e.button.button == SDL_BUTTON_LEFT || e.button.button == SDL_BUTTON_RIGHT)) {
                    const uint8_t step = e.button.button == SDL_BUTTON_LEFT ? BTN_RIGHT : BTN_LEFT;
                    options_target = row;
                    if (row == 3)
                        click_at_target({BTN_A});
                    else if (row == 2)
                        click_at_target({step, BTN_A});
                    else
                        click_at_target({step});
                } else if (!mouse_held && e.button.button == SDL_BUTTON_LEFT)
                    left_click(e.button.x, e.button.y);
                break;
            case SDL_EVENT_MOUSE_MOTION:
                if (!mouse_held) {
                    if (const int item = game_menu_item(e.motion.x, e.motion.y); item >= 0)
                        host.game_menu_pick(item);
                    else if (const int row = options_row(e.motion.x, e.motion.y); row >= 0 && on_arrival.empty())
                        options_target = row;
                    else if (const int ship = ship_box(e.motion.x, e.motion.y); ship >= 0 && on_arrival.empty())
                        ship_target = ship;
                }
                if (mouse_held && (e.motion.xrel || e.motion.yrel)) {
                    const float scale = std::clamp(settings.mouse_sensitivity, 5, 200) / 100.0f;
                    mouse_aim[0] += e.motion.xrel * scale;
                    mouse_aim[1] += e.motion.yrel * scale;
                    const float length = std::sqrt(mouse_aim[0] * mouse_aim[0] + mouse_aim[1] * mouse_aim[1]);
                    if (length > kMouseReach) {
                        mouse_aim[0] *= kMouseReach / length;
                        mouse_aim[1] *= kMouseReach / length;
                    }
                    mouse_aims = true;
                }
                break;
            case SDL_EVENT_GAMEPAD_ADDED: pads.added(e.gdevice.which); break;   // (also sent for pads present at startup)
            case SDL_EVENT_GAMEPAD_REMOVED: pads.removed(e.gdevice.which); break;
            // The Xbox View button opens and closes the menu as it is let go; held, LB saves a
            // state and RB loads it, and then the menu stays as it was.
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
                if (e.gbutton.button == SDL_GAMEPAD_BUTTON_BACK)
                    view_combo = false;
                else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER || e.gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) {
                    SDL_Gamepad* pad = SDL_GetGamepadFromID(e.gbutton.which);
                    if (pad && SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_BACK)) {
                        view_combo = true;
                        act({e.gbutton.button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER ? MenuAction::SaveState : MenuAction::LoadState});
                    }
                }
                break;
            case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
            case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:    // (kept, however the window got there)
                if (settings.fullscreen != (e.type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN)) {
                    settings.fullscreen = e.type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN;
                    save_settings(settings);
                }
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_UP:
                if (e.gbutton.button == SDL_GAMEPAD_BUTTON_BACK) {
                    if (!view_combo)
                        menu_toggle(true);
                    view_combo = false;
                }
                break;
            case SDL_EVENT_KEY_DOWN: {
                if (e.key.repeat)
                    break;
                const SDL_Keycode key = e.key.key;
                const bool ctrl = e.key.mod & SDL_KMOD_CTRL, alt = e.key.mod & SDL_KMOD_ALT;
                if (key == SDLK_F1)
                    menu_toggle();
                else if (key == SDLK_ESCAPE && mouse_held)  // (Twin-Stick: the mouse let go)
                    mouse_let_go = true;
                else if (key == SDLK_F2 || key == SDLK_F3 || key == SDLK_F4) {   // Mode: Modern, Classic, Custom
                    MenuChoice mode;
                    mode.action = MenuAction::SetMode;
                    mode.mode = int(key - SDLK_F2);
                    act(mode);
                } else if (key == SDLK_F11 || (alt && key == SDLK_RETURN))
                    act({MenuAction::ToggleFullscreen});
                else if (ctrl && key == SDLK_R)
                    act({MenuAction::Reset});
                else if (const int code = e.key.scancode; code == bindings::g_bindings.at(bindings::Keyboard, 0, bindings::Menu))
                    menu_toggle();
                else if (code == bindings::g_bindings.at(bindings::Keyboard, 0, bindings::SaveState))
                    act({MenuAction::SaveState});
                else if (code == bindings::g_bindings.at(bindings::Keyboard, 0, bindings::LoadState))
                    act({MenuAction::LoadState});
                else if (code == bindings::g_bindings.at(bindings::Keyboard, 0, bindings::Screenshot))
                    screenshot_due = true;
                break;
            }
            default: break;
            }
        }
        if (touch_menu_tapped()) {
            menu_toggle();
            touch_release();
        }
        menu_hint_text(SDL_HasGamepad() ? "Press the View button to open the Menu" : kMenuHint);
        if (vsync_on != settings.vsync) {           // V-Sync, as the menu has it
            vsync_on = settings.vsync && SDL_GL_SetSwapInterval(1);
            if (!vsync_on)
                SDL_GL_SetSwapInterval(0);
            owed = 0;
            next_frame = last_tick = SDL_GetTicksNS();
        }

        // How many frames to run now (see the top). Locked only while the swaps really wait for
        // the refresh and pictures keep up with it: shown faster, V-Sync isn't working; slower
        // (a picture taking longer than a refresh), counting refreshes would run the game slow.
        // The game goes on while the menu is open, as in CoI, without the keyboard's keys while
        // the menu has them.
        const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window));
        double refresh = host.refresh_override > 0 ? host.refresh_override : mode ? mode->refresh_rate : 0.0;
#ifdef __ANDROID__
        if (vsync_on && android_pacing_active())
            refresh = android_pacing_rate();
#endif
        const int multiple = refresh > 0 ? (int)std::lround(refresh / native_hz) : 0;
        bool pictures_off = fps > refresh * 1.03 || (fps > 0 && fps < refresh * 0.95);
#ifdef __ANDROID__
        // Swappy (android_pacing.cpp) shows every picture for the same number of the panel's
        // refreshes, about a 60th of a second each: the game is locked to that rate, whatever the
        // phone reports (as CoI's).
        if (vsync_on && android_pacing_active())
            pictures_off = false;
#endif
        const bool locked = vsync_on && multiple >= 1 && std::fabs(refresh - multiple * native_hz) < multiple && !pictures_off;
        // Timed pictures, two a game frame: at 120 Hz or more, not locked (see the top).
        const bool timed = vsync_on && !locked && refresh >= 2 * native_hz - 1;
        const int now_pacing = locked ? 1 : timed ? 2 : 0;
        if (now_pacing != pacing || (locked ? multiple : 0) != refreshes_per_frame) {   // counts afresh
            pacing = now_pacing;
            refreshes_per_frame = locked ? multiple : 0;
            refresh_phase = 0;
            owed = 0;
            next_frame = last_tick = next_picture = SDL_GetTicksNS();
        }
        int frames = 0;
        if (locked || timed) {
            // Timed: a picture that couldn't be shown in time is skipped, its game frame still
            // counted, so the game keeps its speed and only pictures are lost.
            int steps = 1;
            if (timed) {
                const uint64_t now = SDL_GetTicksNS(), period = frame_ns / 2;
                if (now >= next_picture + period) {
                    const uint64_t late = (now - next_picture) / period;
                    if (late > 8)
                        next_picture = now;         // a stall: the timing afresh
                    else
                        steps += (int)late, next_picture += late * period;
                }
            }
            const int per_frame = locked ? multiple : 2;
            for (int i = 0; i < steps; i++) {
                if (refresh_phase == 0)
                    frames++;
                refresh_phase = (refresh_phase + 1) % per_frame;
            }
        } else if (vsync_on) {                      // by the clock, rounded: steady refreshes, steady counts
            const uint64_t now = SDL_GetTicksNS();
            owed += (now - last_tick) * 1e-9 * native_hz;
            last_tick = now;
            frames = (int)(owed + 0.5);
            if (frames > 3)
                frames = 3, owed = 3;
            owed -= frames;
        } else {
            const uint64_t now = SDL_GetTicksNS();
            while (next_frame <= now && frames < 4) {
                next_frame += frame_ns;
                frames++;
            }
            if (frames == 4)
                next_frame = now + frame_ns;
        }
        // The sound plays faster or slower with the game when it is locked, plus a small
        // correction that holds the queue near 50 ms: a part for how far it is now, and a part
        // that builds up while it stays off (a display or sound card whose clock differs a little).
        if (audio) {
            // Run dry, or under 5 ms (at the start, a reset, a stall): 50 ms of silence first. Left to the
            // correction below, the queue would take ten seconds to get there, with every small
            // delay meanwhile a gap in the sound.
            if (frames > 0 && SDL_GetAudioStreamQueued(audio) < host.sample_rate / 200 * audio_frame_bytes()) {
                const std::vector<uint8_t> silence((size_t)(host.sample_rate / 20) * audio_frame_bytes());
                SDL_PutAudioStreamData(audio, silence.data(), (int)silence.size());
            }
            static double drift = 0;
            float ratio = locked ? (float)(refresh / (multiple * native_hz)) : 1.0f;
            const double queued_ms = SDL_GetAudioStreamQueued(audio) * 1000.0 / ((double)audio_frame_bytes() * host.sample_rate);
            drift = std::clamp(drift + (queued_ms - 50.0) * 1e-5 / 60.0, -0.015, 0.015);
            ratio *= (float)(1.0 + std::clamp((queued_ms - 50.0) / 50.0 * 0.01 + drift, -0.02, 0.02));
            if (std::fabs(ratio - audio_ratio) > 0.0005f) {
                SDL_SetAudioStreamFrequencyRatio(audio, ratio);
                audio_ratio = ratio;
            }
        }
        bindings::set_stick_deadzone(settings.stick_deadzone);
        static int surround_check = 0;
        if (surround_check++ % 30 == 0)
            update_surround();
        if (host.set_audio)
            host.set_audio(settings.music_volume, settings.effects_volume, settings.extra_channels);
        if (host.set_filters)
            host.set_filters(settings.clear_fm, settings.clean_psg, settings.low_pass);
        // Game > Volume: the percentage squared (as loudness is heard), so 100% is exactly 1.
        const float gain = float(settings.master_volume * settings.master_volume) / 10000.0f;
        // Twin-Stick: each player's right stick aims, past the deadzone; player 1 also has the
        // mouse, held by the window while playing.
        const bool twin = settings.twin_stick;
        if (menu_open())
            mouse_let_go = false;                   // (closing the menu takes it back)
        // (In a game, between its stages too: the ships still fire there.)
        const bool in_game = host.in_game && host.in_game();
        in_game_for = in_game ? std::min(in_game_for + frames, 10) : 0;
        // (Not on Android: its mouse is the touch screen's, which the touch controls have.)
#ifdef __ANDROID__
        const bool hold_mouse = false;
#else
        const bool hold_mouse = twin && !menu_open() && !mouse_let_go && (mouse_held ? in_game : in_game_for > 3)
                                && !(host.paused && host.paused()) && (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS);
#endif
        if (hold_mouse != mouse_held) {
            SDL_SetWindowRelativeMouseMode(window, hold_mouse);
            mouse_held = hold_mouse;
        }
        if (host.set_twin_stick)
            host.set_twin_stick(twin);
        touch_set_twin_stick(twin);
        touch_set_in_stage(in_game);
        if (twin && host.set_aim && frames > 0) {
            const float threshold = 32767.0f * std::clamp(settings.stick_deadzone, 10, 90) / 100.0f;
            for (SDL_Gamepad* gamepad : pads.pad) {
                if (menu_open() || !gamepad)
                    continue;
                const float x = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHTX);
                const float y = SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHTY);
                if (x * x + y * y > threshold * threshold) {
                    const int p = player_of(SDL_GetGamepadID(gamepad));
                    host.set_aim(p, x, y);
                    if (p == player_of(kKeyboard))
                        mouse_aims = false;
                }
            }
            float tx, ty;                           // the touch controls' right stick: player 1's
            if (!menu_open() && touch_aim(tx, ty))
                host.set_aim(0, tx * 32767.0f, ty * 32767.0f);
            // (A small movement from the middle is not yet an aim: the last one stays.)
            if (mouse_aims && mouse_held && mouse_aim[0] * mouse_aim[0] + mouse_aim[1] * mouse_aim[1] > 64.0f)
                host.set_aim(player_of(kKeyboard), mouse_aim[0], mouse_aim[1]);
        }
        for (int i = 0; i < frames; i++) {
            const bool keys = !menu_wants_keyboard() && !(SDL_GetModState() & SDL_KMOD_ALT);
            uint8_t pad[2] = {0, 0};
            if (!twin) {
                for (int p = 0; p < 2; p++)
                    pad[p] = (keys ? bindings::keyboard_buttons(p) : 0)
                           | (menu_open() || !pads.pad[p] ? 0 : bindings::pad_buttons(pads.pad[p], p));
            } else {
                // Twin-Stick: only its own bindings, each device's player's (Controls > Twin-Stick
                // Player 1 and 2). With the keyboard, the mouse's left button fires (A) and its
                // right, held, charges the Plasma Wall (B).
                // Outside a game (the title, its menus, Player Select) the console's bindings work
                // too: the keyboard's player 1 keys (the arrows, Z, X, C, Enter), each
                // controller's own player's buttons.
                const bool in_menus = !(host.in_game && host.in_game());
                uint8_t held[3] = {};
                const int keyboard_player = player_of(kKeyboard);
                if (keys)
                    held[0] = bindings::keyboard_buttons(keyboard_player, bindings::TwinStick)
                            | (in_menus ? bindings::keyboard_buttons(0) : 0);
                if (mouse_held) {
                    const SDL_MouseButtonFlags mouse = SDL_GetMouseState(nullptr, nullptr);
                    if (!(mouse & (SDL_BUTTON_LMASK | SDL_BUTTON_RMASK)))
                        buttons_up_first = false;
                    if (!buttons_up_first)
                        held[0] |= (mouse & SDL_BUTTON_LMASK ? BTN_A : 0) | (mouse & SDL_BUTTON_RMASK ? BTN_B : 0);
                }
                // Player Select and Options: the cursor stepped toward where the mouse is, then
                // a click's buttons.
                if (presses.empty() && press_hold == 0 && press_gap == 0) {
                    const int ship = ship_target >= 0 && host.player_select ? host.player_select(keyboard_player) : -1;
                    const int row = options_target >= 0 && host.options ? host.options() : -1;
                    if (ship_target >= 0 && ship < 0)
                        ship_target = -1, on_arrival.clear();
                    if (options_target >= 0 && row < 0)
                        options_target = -1, on_arrival.clear();
                    // Player Select goes straight there, diagonally too, so the other player's
                    // ship is never in the way; that ship itself can't be had (the cursor stayed).
                    if (ship_target >= 0 && ship != ship_target) {
                        if (ship == ship_tried_from && ship_target == ship_tried) {
                            ship_target = ship_tried = ship_tried_from = -1;
                            on_arrival.clear();
                        } else {
                            ship_tried = ship_target, ship_tried_from = ship;
                            presses.push_back(((ship ^ ship_target) & 1 ? (ship_target & 1 ? BTN_RIGHT : BTN_LEFT) : 0)
                                              | ((ship ^ ship_target) & 2 ? (ship_target & 2 ? BTN_DOWN : BTN_UP) : 0));
                        }
                    }
                    else if (options_target >= 0 && row != options_target)   // (its rows wrap round)
                        presses.push_back(((options_target - row) & 3) <= 2 ? BTN_DOWN : BTN_UP);
                    else if (ship_target >= 0 || options_target >= 0) {
                        presses.insert(presses.end(), on_arrival.begin(), on_arrival.end());
                        on_arrival.clear();
                        ship_target = options_target = ship_tried = ship_tried_from = -1;
                    }
                }
                if (press_hold > 0) {
                    held[0] |= press_now;
                    if (--press_hold == 0)
                        press_gap = 3;
                } else if (press_gap > 0) {
                    press_gap--;
                } else if (!presses.empty()) {
                    press_now = presses.front();
                    presses.pop_front();
                    press_hold = 1;                 // (this frame and the next)
                    held[0] |= press_now;
                }
                pad[keyboard_player] |= held[0];
                for (int i = 0; i < 2; i++)
                    if (pads.pad[i] && !menu_open()) {
                        const SDL_JoystickID id = SDL_GetGamepadID(pads.pad[i]);
                        const int p = player_of(id);
                        held[1 + i] = bindings::pad_buttons(pads.pad[i], p, bindings::TwinStick)
                                    | (in_menus ? bindings::pad_buttons(pads.pad[i], p) : 0);
                        pad[p] |= held[1 + i];
                    }
                constexpr uint8_t kConfirm = BTN_START | BTN_A | BTN_B | BTN_C;
                for (int d = 0; d < 3; d++) {
                    if (held[d] & kConfirm & ~was_held[d])
                        last_confirm = d == 0 ? kKeyboard : SDL_GetGamepadID(pads.pad[d - 1]);
                    was_held[d] = held[d];
                }
            }
            if (!menu_open())                       // the touch controls: player 1's
                pad[0] |= touch_buttons(host.in_game && host.in_game());
            for (int p = 0; p < 2; p++)
                pad[p] = opposites[p](pad[p]);

            sound.clear();
            // Smooth Scrolling with an upscaler: the frame in layers at whole pixels (they work
            // on whole pixels), each upscaled and moved by its fraction (Display::draw_layers).
            layers_hqx = settings.smooth_scroll && gpu_running && !settings.crt.enabled && shown_hqx() != layers_failed
                                 && ((shown_hqx() >= 2 && shown_hqx() <= 4) || shown_hqx() == kCleanEdge) ? shown_hqx() : 1;
            if (host.set_layered)
                host.set_layered(layers_hqx > 1);
            frame_timing::frame_done();             // (--frame-time: the last frame's parts)
            {
                frame_timing::Scope timed(frame_timing::Emulate);
                host.run_frame(pad[0], pad[1], pixels, sound);
            }
            frame_timing::Scope sound_timed(frame_timing::Sound);
            if (const int players = host.start_chosen ? host.start_chosen() : 0) {
                two_players = players == 2;
                player1_device = last_confirm;
                if (two_players) {
                    SDL_Gamepad* starter = player1_device == kKeyboard ? nullptr : SDL_GetGamepadFromID(player1_device);
                    std::printf("Two players: player 1 on %s, player 2 on the %s\n",
                                starter ? SDL_GetGamepadName(starter) : "the keyboard and mouse",
                                starter ? "keyboard and mouse or the other controller" : "controller");
                }
            }
            fps_run++;
            fps_run_total++;
            std::vector<int16_t>* heard = &sound;
            if (surround_channels && host.mix_surround) {
                surround_audio.clear();
                host.mix_surround(surround, gain, surround_audio);
                heard = &surround_audio;
            } else if (gain != 1.0f) {
                for (int16_t& s : sound)
                    s = int16_t(std::clamp(int(s * gain), -32768, 32767));
            }
            if (audio && !heard->empty())
                SDL_PutAudioStreamData(audio, heard->data(), int(heard->size() * sizeof(int16_t)));
            if (audio && SDL_GetAudioStreamQueued(audio) > host.sample_rate / 5 * audio_frame_bytes())
                SDL_ClearAudioStream(audio);        // more than 200 ms behind (a stall): dropped
        }

        frame_timing::Scope present_timed(frame_timing::Present);
        frame_timing::gpu_begin();
        const int old_mode = settings.color_vision, old_strength = settings.color_vision_strength;
        int camera_x = 0, camera_y = 0;
        if (settings.show_camera && host.camera)
            host.camera(camera_x, camera_y);
        static std::string update_tag;
        if (update_tag.empty() && settings.check_for_updates && !(update_tag = update_available()).empty())
            menu_notice(("Update available! " + update_tag + " is out: see Game in the Menu").c_str(), 8.0);
        act(menu_frame({fullscreen(), &settings.crt, &settings.scanlines, &settings.hqx, &settings.clean_edge_line_width,
                        &settings.vsync, &settings.show_fps, fps, game_fps, settings.save_slot, slot_labels, slot_pictures, nullptr,
                        &settings.color_vision, &settings.color_vision_strength, &settings.menu_size,
                        settings.widescreen, wide_play_available, settings.no_slowdown, settings.twin_stick,
                        settings.smooth_scroll, settings.smooth_enemies, settings.extra_channels, settings.surround, settings.clear_fm, settings.clean_psg,
                        settings.low_pass, &settings.surround_lfe,
                        surround_channels, settings.mode,
                        host.stage ? host.stage() : 0, &settings.debug_ship, &settings.cheats,
                        &settings.show_camera, camera_x, camera_y, &settings.gpu_renderer, gpu_running,
                        settings.check_for_updates, update_tag.empty() ? nullptr : update_tag.c_str(),
                        settings.lighting, settings.dark_cave}));
        if (settings.color_vision != old_mode || settings.color_vision_strength != old_strength)
            color_vision::set(settings.color_vision, settings.color_vision_strength);

        if (!pixels.empty()) {
            const int width = int(pixels.size() / kHeight);
            // (The GPU renderer's last frame stays shown while no frame runs: paused, or between frames.)
            if (frames > 0) {
                frame_timing::Scope timed(frame_timing::GpuRenderer);
                // The glow: laid over by the display after upscaling (hqx, cleanEdge, sharp
                // pixels); baked into the GPU renderer's picture for the CRT shader.
                if (host.set_glow_bake)
                    host.set_glow_bake(settings.crt.enabled);
                gpu_texture = gpu_running && host.frame_texture ? host.frame_texture(pixels) : 0;
                display.glow = GlowOverlay{};
                if (gpu_running && host.glow_overlay && !settings.crt.enabled)
                    host.glow_overlay(display.glow);
            }
            display.source_texture = gpu_running ? gpu_texture : 0;
            const int logical_width = width / std::max(1, host.picture_scale ? host.picture_scale() : 1);
            shown_width = logical_width;
            LayeredFrame layered;
            if (host.layered_frame && host.layered_frame(layered)) {
                // (With the upscaler they were made for: the menu may just have turned it off.)
                if (gpu_running && layers_hqx > 1 && !display.draw_layers(layered, settings.scanlines, layers_hqx))
                    layers_failed = layers_hqx;     // (flat from the next frame)
            } else {
                display.draw(pixels.data(), width, kHeight, logical_width, settings.crt, settings.scanlines, shown_hqx());
            }
            display.source_texture = 0;
        }
        if (picture_slot) {                         // a save's picture, without the menu over it
            save_slot_picture(picture_slot);
            picture_slot = 0;
        }
        for (int shot : host.shots)                 // --shot-at: shots/FRAME.png, written at once
            if (fps_run_total - frames < shot && fps_run_total >= shot) {
                std::vector<uint8_t> rgba;
                int sw = 0, sh = 0;
                display.read_window_rgba(rgba, sw, sh);
                screenshot::save_now(std::move(rgba), sw, sh,
                                     screenshot::folder() + "/../shots/" + std::to_string(shot) + ".png");
            }
        if (screenshot_due) {                       // the picture as shown, without the menu or notices
            screenshot_due = false;
            std::vector<uint8_t> rgba;
            int sw = 0, sh = 0;
            display.read_window_rgba(rgba, sw, sh);
            screenshot::save(std::move(rgba), sw, sh, host.stage());
        }
        if (const char* saved = screenshot::result())
            menu_notice(saved, 2.0);
        menu_render();
        frame_timing::gpu_end();
        present_timed.stop();
        frame_timing::Scope swap_timed(frame_timing::Swap);
#ifdef __ANDROID__
        if (!android_pacing_swap())
#endif
        SDL_GL_SwapWindow(window);                  // (waits for the refresh with V-Sync)
        swap_timed.stop();

        fps_shown++;
        if (host.pacing_log) {                      // --pacing-log: how many pictures each game frame got
            static int run_counts[8], last_run_picture = 0, pictures = 0, gaps[4];
            static uint64_t last_swap = 0;
            const uint64_t swapped = SDL_GetTicksNS();
            if (last_swap) {                        // time from swap to swap: <7.6, <11, <15.3, more (ms)
                const double ms = (swapped - last_swap) / 1e6;
                gaps[ms < 7.6 ? 0 : ms < 11 ? 1 : ms < 15.3 ? 2 : 3]++;
            }
            last_swap = swapped;
            pictures++;
            if (frames > 0) {
                run_counts[std::min(pictures - last_run_picture, 7)]++;
                last_run_picture = pictures;
            }
            static uint64_t since = SDL_GetTicksNS();
            if (SDL_GetTicksNS() - since >= 1000000000) {
                std::fprintf(stderr, "pacing %d (refresh %.2f): frames held 1/2/3/4+ pictures: %d %d %d %d; "
                             "swap gaps <7.6/<11/<15.3/more ms: %d %d %d %d\n", pacing, refresh,
                             run_counts[1], run_counts[2], run_counts[3], run_counts[4] + run_counts[5] + run_counts[6] + run_counts[7],
                             gaps[0], gaps[1], gaps[2], gaps[3]);
                std::fill(std::begin(run_counts), std::end(run_counts), 0);
                std::fill(std::begin(gaps), std::end(gaps), 0);
                since = SDL_GetTicksNS();
            }
        }
        const uint64_t now = SDL_GetTicksNS();
        if (now - fps_since >= 500000000) {
            fps = fps_shown * 1e9f / (now - fps_since);
            game_fps = fps_run * 1e9f / (now - fps_since);
            fps_shown = fps_run = 0;
            fps_since = now;
        }
        // Timed pictures: wait for the next one's time (a little behind: no wait, so the next
        // ones catch up). Without V-Sync nothing waits for the refresh: a short sleep keeps this
        // loop from spinning (the clock still sets the pace).
        if (pacing == 2) {
            next_picture += frame_ns / 2;
            const uint64_t after = SDL_GetTicksNS();
            if (next_picture > after)
                SDL_DelayPrecise(next_picture - after);
            else if (after - next_picture > 4 * (frame_ns / 2))
                next_picture = after;               // far behind (a stall): the timing afresh
        } else if (!vsync_on && !frames) {
            SDL_Delay(1);
        }
    }
    screenshot::finish();
    menu_shutdown();
    if (host.set_gpu_renderer)
        host.set_gpu_renderer(false);
    display.shutdown();
    if (audio)
        SDL_DestroyAudioStream(audio);
    if (audio_device)
        SDL_CloseAudioDevice(audio_device);
    for (SDL_Gamepad* p : pads.pad)
        if (p)
            SDL_CloseGamepad(p);
    SDL_GL_DestroyContext(gl);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
