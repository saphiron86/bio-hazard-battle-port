// The VDP's picture drawn on the GPU (Debug > GPU Renderer, --gpu-vdp), after the Castle of
// Illusion port's (its first version, before the enhancements): the frame's state is captured
// line by line as Vdp::render_line reads it (the registers, scroll values, VSRAM, the colours as
// shown and each line's sprites, with the sprite limit, masking and the port's sprite moves
// worked out here), and one fragment shader then draws every pixel from VRAM. The widescreen
// strips' remapped pixels (main.cpp's rules, C++) are resolved on the CPU for each pixel they
// may move. The picture is the CPU renderer's byte for byte (--gpu-vdp-check compares them).
#pragma once

#include <cstdint>
#include <vector>

#include "lights.h"

class Vdp;

class GpuVdp {
public:
    static constexpr int kSprites = 80;         // sprites a line can show (the game's and the port's)
    static constexpr int kOverlayRows = 32;     // overlay rows a line can show (Vdp::overlays)
    static constexpr int kLineWords = 92 + 2 * kSprites + 1 + 3 * kOverlayRows;   // per line: see gpu_vdp.cpp
    static constexpr int kLines = 224;
    static constexpr int kLightRes = 2;     // light buffer pixels to a game pixel, each way
    static constexpr int kMaxWidth = 512;       // game pixels across, at most
    static constexpr int kMaxTexels = 4096;     // output texels across, at most

    // Call with an OpenGL 3.3 context current. Returns false (with a message) if the shader or
    // textures could not be set up.
    bool init();
    void shutdown();

    // Records what line `line` will show, as the CPU renderer reads it just before the 68000
    // runs that line: `width` output pixels, the original picture's first `left` pixels in
    // (render_line's width and left). VRAM is taken whole on the first line with the display
    // on; after a line whose 68000 code wrote to it (the game writes VRAM while the picture is
    // drawn: up to every line), only its 256-byte pages that changed are taken again, and the
    // line gets a new page map (which copy of each page it shows).
    void capture_line(const Vdp& vdp, int line, int width, int left);

    // Output texels per game pixel (Smooth Scrolling: 4). Above 1, capture_line asks the VDP's
    // smooth_scroll for each line's shifts (once: it keeps a history) and records them.
    int scale = 1;

    // Draws the captured frame into texture(): `width` x 224 texels (the captured width times
    // `scale`), the original picture's first game pixel `left` game pixels in (as captured).
    void render(int width, int left);
    unsigned texture() const { return lit_drawn ? lit_target : target; }

    // Reads the last render back as 0xAARRGGBB rows, top first: as shown (lit, if it was), or
    // with `unlit` the VDP's picture alone (--gpu-vdp-check compares that with the CPU's).
    void read(std::vector<uint32_t>& argb, bool unlit = false);

    // Lighting (lights.h; docs/investigation.md, "Lighting"). When `light_list` has lights,
    // render() then draws them, added together, into a light buffer of game pixels (round lights
    // and lines of light with a soft halo and a hot core), and composites the picture with it
    // into a texture of its own, which texture() then gives: the light added to the picture
    // above the HUD (a screen blend, so nothing goes past white). `darkness` (0-1, for the Dark
    // Cave to come) darkens the picture where no light falls, `ambient` the light left there.
    // Not drawn for the layers (render_layers).
    std::vector<lights::Light> light_list;
    lights::PlaneGlow plane_glow;           // added to the light buffer when on
    float glow_gain = 1.0f;
    lights::Sky sky;                        // the sky's dithering blended out, when on (and the aurora)
    std::vector<lights::SmoothColor> smooth_colors;     // palette colours shown otherwise
    const scenery::Picture* far_things = nullptr;       // stage 2's far creatures (scenery.h), when there are any
    backdrop::Shown backdrop;               // a still background, its dithering blended out, when it has a picture
    float darkness = 0.0f, ambient = 1.0f;
    bool lights_ready() const { return light_program != 0; }
    // With `bake_lights` off, render() draws the light buffer but leaves the picture unlit: the
    // display lays the light over it after upscaling (hqx, cleanEdge), from light_texture().
    // draw_light_buffer: the light buffer alone (the layered frame of the upscalers with Smooth
    // Scrolling), `pixels` game pixels across, the console's picture `left` pixels in.
    bool bake_lights = true;
    void draw_light_buffer(int pixels, int left);
    // The light buffer drawn this frame (kLightRes pixels to a game pixel across the picture and
    // down its lines; linear; alpha: the light it gives the dark), or 0: none.
    unsigned light_texture() const { return light_drawn ? light_tex : 0; }
    int light_texture_width() const { return light_width; }
    int hud_top() const;                    // the first line of the HUD (left unlit), or 224

    // Layers (Smooth Scrolling with an upscaler: main.cpp's render_layer_line, drawn here instead
    // of on the CPU). While `layered`, capture_line records whole pixels (scale 1) with no
    // sub-pixel shifts drawn, asks the smoother for each line's shifts at layer_sub per pixel, and
    // sorts each sprite into the level's sprite layers or the screen's (SpritesB); render_layers
    // then draws Vdp::LineLayers' eight layers into layer_textures(), with render_layer_line's
    // fill of hidden pixels. Needs 8 draw buffers (layers_ready() false otherwise: the CPU draws).
    bool layered = false;
    int layer_sub = 8;
    bool layers_ready() const { return layer_program != 0; }
    // A captured line's shifts (in 1/layer_sub pixels), whether plane A holds the window, and its
    // backdrop colour, as render_line gives them in LineLayers.
    void layer_line(int line, int& sub_a, int& sub_b, bool& window_line, uint32_t& backdrop) const;
    // `width` x 224 texels from game pixel `left` (as captured); `sprite_shift`: the level
    // sprites' layer shift (render_layer_line's shift[1]) in 1/layer_sub pixels.
    void render_layers(int width, int left, int sprite_shift);
    const unsigned* layer_textures() const { return layer_tex; }
    // Reads layer `i` of the last render_layers back as 0xAARRGGBB rows, top first.
    void read_layer(int i, std::vector<uint32_t>& argb);

    long long copies = 0;                       // page maps made (VRAM states), over all frames
    long long pages = 0;                        // 256-byte pages taken, over all frames
    int most_copies = 0;                        // the most page maps in one frame
    int most_pages = 0;                         // the most pages in one frame
    long long pool_overflow = 0;                // frames past kPoolRows pages (later writes not shown)
    long long strip_frames = 0;                 // renders with remapped strip pixels
    long long sprite_overflow = 0;              // lines with more than kSprites sprites (drawn wrong)
    long long overlay_overflow = 0;             // overlay rows past kOverlayRows on a line (not drawn)

private:
    static constexpr int kPoolRows = 8192;      // pages a frame can take
    std::vector<uint8_t> pool;                  // this frame's pages, 256 bytes each
    int pool_rows = 0;
    std::vector<uint32_t> maps;                 // per page map: 256 pool rows
    uint32_t map_now[256] = {};
    int versions = 0;
    bool overflowed = false;
    uint32_t vram_writes = 0;                   // Vdp::vram_writes at the last look
    int pool_tex_rows = 0, maps_tex_rows = 0;   // the textures' sizes
    uint32_t lines[kLines][kLineWords] = {};
    // Per plane position of each line, from kStripMargin left of the view: the strip rules'
    // remapped pixels. Shifted planes show a pixel more on either side.
    static constexpr int kStripMargin = 2;
    uint32_t strip[kLines][kMaxWidth + 2 * kStripMargin] = {};
    bool strip_used = false;
    bool strip_row_written[kLines] = {};
    int strip_row_width[kLines] = {};
    int strip_width = 0;
    // The overlays' pictures (Vdp::overlays), one after another, kOverlayWidth texels a row, and
    // where each starts; taken at the frame's first line.
    static constexpr int kOverlayWidth = 1024;
    std::vector<uint32_t> overlay_px;
    std::vector<uint32_t> overlay_start;
    int overlay_tex_rows = 0;
    unsigned program = 0, vao = 0, vram_tex = 0, maps_tex = 0, lines_tex = 0, strip_tex = 0, target = 0, fbo = 0;
    unsigned overlay_tex = 0;
    int target_width = 0;
    static constexpr int kLayerCount = 8;
    unsigned layer_program = 0, layer_fbo = 0, layer_tex[kLayerCount] = {};
    int layer_width = 0;
    bool window_lines[kLines] = {};
    // Lighting: the light buffer (game pixels across, 224 lines) and the lit picture.
    unsigned light_program = 0, composite_program = 0, light_vao = 0, light_vbo = 0;
    unsigned light_tex = 0, light_fbo = 0, lit_target = 0, lit_fbo = 0;
    int light_width = 0, lit_width = 0;
    bool lit_drawn = false, light_drawn = false;
    void draw_lights(int width, int left);
    // The plane glow: plane A's glowing pixels (game pixels) and their blur across.
    unsigned emis_program = 0, bloom_program = 0, emis_tex = 0, emis_fbo = 0, bloom_tex = 0, bloom_fbo = 0;
    int glow_width = 0;
    void draw_plane_glow(int pixels, int left);
    // The sky (lights::Sky): drawn at game pixels (the sky's colours; the clouds' and dust's cover),
    // blurred across, then down with the aurora added; the picture's shader takes it from there.
    unsigned skymap_program = 0, skyblur_program = 0, sky_tex[4] = {}, sky_fbo[2] = {};
    int sky_width = 0;
    bool sky_drawn = false;
    int last_width = 0, last_left = 0;          // (the last render's, for read's unlit picture)
    void draw_sky(int pixels, int left);
    // The still background's two maps (backdrop.h), kept while the picture is the same.
    unsigned shade_tex[2] = {};
    int shade_serial = 0;
    bool shade_drawn = false;
    void take_backdrop();
    unsigned far_tex = 0;                       // far_things' picture; its rows not clear
    uint32_t far_serial = 0;
    int far_from[2] = {}, far_to[2] = {};
    bool far_drawn = false;
    void take_far();
    // The sprites blended soft (Vdp::soft_sprites): drawn alone at game pixels, colour times cover,
    // and blurred; the picture's shader lays them over what lies behind them.
    unsigned softmap_program = 0, softblur_program = 0, soft_tex[2] = {}, soft_fbo[2] = {};
    int soft_width = 0;
    bool soft_captured[2] = {}, soft_priority[2] = {}, soft_drawn = false;    // (the clouds the second)
    int soft_kind[2] = {};
    void draw_soft(int pixels, int left);
    // The Spin Laser's double helix (Vdp::soft_sprites 2-4): its pictures (helix_art.inc), and the
    // frame's turn, -1 for the game's own drawing.
    unsigned helix_tex = 0;
    // The Power Star's and its flash's pictures (Vdp::own_pictures), coloured as they are captured.
    unsigned own_tex = 0;
    std::vector<uint8_t> own_px;
    bool own_used[4] = {};
    std::vector<uint8_t> ship_px[2];        // (and the Bioships', Vdp::own_ships, below them)
    bool ship_used[2] = {};
    int helix_phase = -1;
    std::vector<uint32_t> game_colors;          // (each line's colours before smooth_colors, when any changed)
    void put_smooth_colors();
    void upload();                              // the captured frame into the textures
    void draw(unsigned prog, int left, int sprite_shift, bool unit_scale = false);
};
