#include "settings.h"

#include <algorithm>
#include <SDL3/SDL.h>

#include "bindings.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>

namespace {

// One "key = value" line per setting: true/false for switches, numbers for the rest;
// lines starting with '#' are comments.
struct Entry {
    const char* key;
    std::function<std::string(const Settings&)> get;
    std::function<void(Settings&, const std::string&)> set;   // ignores values it can't read
};

template <typename Field>
Entry entry(const char* key, Field field)
{
    return {key,
            [field](const Settings& s) {
                const auto& v = field(const_cast<Settings&>(s));
                using T = std::decay_t<decltype(v)>;
                if constexpr (std::is_same_v<T, bool>)
                    return std::string(v ? "true" : "false");
                else if constexpr (std::is_same_v<T, std::string>)
                    return v;
                else
                    return std::to_string(v);
            },
            [field](Settings& s, const std::string& text) {
                auto& v = field(s);
                using T = std::decay_t<decltype(v)>;
                char* end = nullptr;
                if constexpr (std::is_same_v<T, bool>) {
                    if (text == "true" || text == "false")
                        v = text == "true";
                } else if constexpr (std::is_same_v<T, std::string>) {
                    v = text;
                } else if constexpr (std::is_same_v<T, int>) {
                    long n = std::strtol(text.c_str(), &end, 10);
                    if (end != text.c_str() && *end == '\0')
                        v = (int)n;
                } else {
                    float f = std::strtof(text.c_str(), &end);
                    if (end != text.c_str() && *end == '\0')
                        v = f;
                }
            }};
}

#define FIELD(member) [](Settings& s) -> auto& { return s.member; }

// The keys are the Castle of Illusion port's.
const Entry kEntries[] = {
    entry("fullscreen", FIELD(fullscreen)),
    entry("scanlines", FIELD(scanlines)),
    entry("hqx", FIELD(hqx)),
    entry("clean_edge_line_width", FIELD(clean_edge_line_width)),
    entry("vsync", FIELD(vsync)),
    entry("show_fps", FIELD(show_fps)),
    entry("show_camera", FIELD(show_camera)),
    entry("gpu_renderer", FIELD(gpu_renderer)),
    entry("menu_size", FIELD(menu_size)),
    entry("color_vision", FIELD(color_vision)),
    entry("color_vision_strength", FIELD(color_vision_strength)),
    entry("widescreen", FIELD(widescreen)),
    entry("no_slowdown", FIELD(no_slowdown)),
    entry("smooth_scrolling", FIELD(smooth_scroll)),
    entry("smooth_enemy_animation", FIELD(smooth_enemies)),
    entry("lighting_effects", FIELD(lighting)),
    entry("dark_cave", FIELD(dark_cave)),
    entry("extra_sound_channels", FIELD(extra_channels)),
    entry("twin_stick", FIELD(twin_stick)),
    entry("clear_fm", FIELD(clear_fm)),
    entry("clean_psg", FIELD(clean_psg)),
    entry("model1_low_pass", FIELD(low_pass)),
    entry("surround", FIELD(surround)),
    entry("surround_lfe", FIELD(surround_lfe)),
    entry("mode", FIELD(mode)),
    entry("custom_widescreen", FIELD(custom.widescreen)),
    entry("custom_no_slowdown", FIELD(custom.no_slowdown)),
    entry("custom_smooth_scrolling", FIELD(custom.smooth_scroll)),
    entry("custom_smooth_enemy_animation", FIELD(custom.smooth_enemies)),
    entry("custom_lighting_effects", FIELD(custom.lighting)),
    entry("custom_dark_cave", FIELD(custom.dark_cave)),
    entry("custom_extra_sound_channels", FIELD(custom.extra_channels)),
    entry("custom_twin_stick", FIELD(custom.twin_stick)),
    entry("custom_clear_fm", FIELD(custom.clear_fm)),
    entry("custom_clean_psg", FIELD(custom.clean_psg)),
    entry("custom_model1_low_pass", FIELD(custom.low_pass)),
    entry("custom_surround", FIELD(custom.surround)),
    entry("cheat_invincibility", FIELD(cheats.invincibility)),
    entry("cheat_infinite_lives", FIELD(cheats.infinite_lives)),
    entry("cheat_max_power", FIELD(cheats.max_power)),
    entry("cheat_infinite_continues", FIELD(cheats.infinite_continues)),
    entry("cheat_rapid_fire", FIELD(cheats.rapid_fire)),
    entry("cheat_fast_movement", FIELD(cheats.fast_movement)),
    entry("cheat_fast_charge", FIELD(cheats.fast_charge)),
    entry("debug_ship", FIELD(debug_ship)),
    entry("save_slot", FIELD(save_slot)),
    entry("check_for_updates", FIELD(check_for_updates)),
    entry("master_volume", FIELD(master_volume)),
    entry("music_volume", FIELD(music_volume)),
    entry("effects_volume", FIELD(effects_volume)),
    entry("stick_deadzone", FIELD(stick_deadzone)),
    entry("mouse_sensitivity", FIELD(mouse_sensitivity)),
    entry("crt_shader", FIELD(crt.enabled)),
    entry("crt_scanline_sharpness", FIELD(crt.scanline_sharpness)),
    entry("crt_pixel_sharpness", FIELD(crt.pixel_sharpness)),
    entry("crt_mask_type", FIELD(crt.mask_type)),
    entry("crt_mask_dark", FIELD(crt.mask_dark)),
    entry("crt_mask_light", FIELD(crt.mask_light)),
    entry("crt_mask_size", FIELD(crt.mask_size)),
    entry("crt_curvature_x", FIELD(crt.curvature_x)),
    entry("crt_curvature_y", FIELD(crt.curvature_y)),
    entry("crt_glow", FIELD(crt.glow)),
    entry("crt_brightness", FIELD(crt.brightness)),
};

std::string settings_path()
{
    const std::string dir = settings_folder();
    return dir.empty() ? "" : dir + "settings.ini";
}

std::string trim(const std::string& s)
{
    size_t first = s.find_first_not_of(" \t\r"), last = s.find_last_not_of(" \t\r");
    return first == std::string::npos ? "" : s.substr(first, last - first + 1);
}

}  // namespace

std::string settings_folder()
{
    if (const char* test = SDL_getenv("BHB_SETTINGS_DIR"); test && *test) {
        std::string path = test;
        if (path.back() != '/' && path.back() != '\\')
            path += '/';
        return path;
    }
    char* dir = SDL_GetPrefPath("BioHazardBattle", "Port");     // created if missing
    if (!dir)
        return "";
    std::string path = dir;
    SDL_free(dir);
    return path;
}

Settings load_settings()
{
    Settings settings;
    bindings::g_bindings = bindings::Bindings();
    std::ifstream file(settings_path());
    std::string line;
    bool audio_look_saved = false;                  // (a file from before Extra Sound Channels and Surround hasn't them)
    bool twin_stick_saved = false;                  // (nor one from before Twin-Stick)
    bool filters_saved = false;                     // (nor Clear FM, Clean PSG, Model 1 Low-Pass)
    bool lighting_saved = false;                    // (nor Lighting Effects and Dark Cave)
    while (std::getline(file, line)) {
        size_t equals = line.find('=');
        if (line.empty() || line[0] == '#' || equals == std::string::npos)
            continue;
        const std::string key = trim(line.substr(0, equals)), value = trim(line.substr(equals + 1));
        audio_look_saved |= key == "extra_sound_channels";
        twin_stick_saved |= key == "twin_stick";
        filters_saved |= key == "clear_fm";
        lighting_saved |= key == "lighting_effects";
        for (const Entry& e : kEntries)
            if (key == e.key)
                e.set(settings, value);
        bindings::load_line(bindings::g_bindings, key, value);
    }
    if (settings.mode < 0 || settings.mode > (int)Mode::Custom)
        settings.mode = (int)Mode::Modern;
    if (!audio_look_saved && (Mode)settings.mode != Mode::Custom) {
        const Look look = mode_look((Mode)settings.mode);
        settings.extra_channels = look.extra_channels;
        settings.surround = look.surround;
    }
    if (!twin_stick_saved && (Mode)settings.mode != Mode::Custom)
        settings.twin_stick = mode_look((Mode)settings.mode).twin_stick;
    if (!filters_saved && (Mode)settings.mode != Mode::Custom) {
        const Look look = mode_look((Mode)settings.mode);
        settings.clear_fm = look.clear_fm;
        settings.clean_psg = look.clean_psg;
        settings.low_pass = look.low_pass;
    }
    if (!lighting_saved && (Mode)settings.mode != Mode::Custom) {
        const Look look = mode_look((Mode)settings.mode);
        settings.lighting = look.lighting;
        settings.dark_cave = look.dark_cave;
    }
    settings.surround_lfe = settings.surround_lfe == 120 ? 120 : 80;
    settings.mouse_sensitivity = std::clamp(settings.mouse_sensitivity, 5, 200);
    for (int* volume : {&settings.master_volume, &settings.music_volume, &settings.effects_volume})
        *volume = std::clamp(*volume, 0, 100);
    if ((Mode)settings.mode != Mode::Custom && look_of(settings) != mode_look((Mode)settings.mode))
        settings.mode = (int)Mode::Custom;
    return settings;
}

Look mode_look(Mode mode)
{
    if (mode != Mode::Classic)
        return Look{};
    Look look{false, false, false, false, false, false, false, false, false, false, false, false};
    look.low_pass = true;                           // (the console's sound)
    return look;
}

Look look_of(const Settings& s)
{
    return {s.widescreen, s.no_slowdown, s.smooth_scroll, s.extra_channels, s.surround, s.twin_stick,
            s.clear_fm, s.clean_psg, s.low_pass, s.smooth_enemies, s.lighting, s.dark_cave};
}

void set_look(Settings& s, const Look& look)
{
    s.widescreen = look.widescreen;
    s.no_slowdown = look.no_slowdown;
    s.smooth_scroll = look.smooth_scroll;
    s.extra_channels = look.extra_channels;
    s.surround = look.surround;
    s.twin_stick = look.twin_stick;
    s.clear_fm = look.clear_fm;
    s.clean_psg = look.clean_psg;
    s.low_pass = look.low_pass;
    s.smooth_enemies = look.smooth_enemies;
    s.lighting = look.lighting;
    s.dark_cave = look.dark_cave;
}

void save_settings(const Settings& settings)
{
    const std::string path = settings_path();
    std::ofstream file(path);
    if (!file) {
        std::fprintf(stderr, "Could not save the settings to %s\n", path.c_str());
        return;
    }
    file << "# Bio-Hazard Battle port settings, written when they change in the F1 menu\n";
    file << settings_text(settings);
}

std::string settings_text(const Settings& settings)
{
    std::string text;
    for (const Entry& e : kEntries)
        text += e.key + (" = " + std::string(e.get(settings))) + "\n";
    bindings::save_lines(bindings::g_bindings, [&](const std::string& key, const std::string& value) {
        text += key + " = " + value + "\n";
    });
    return text;
}
