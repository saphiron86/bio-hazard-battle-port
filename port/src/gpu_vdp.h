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

class Vdp;

class GpuVdp {
public:
    static constexpr int kSprites = 80;         // sprites a line can show (the game's and the port's)
    static constexpr int kLineWords = 92 + 2 * kSprites;   // per line: see gpu_vdp.cpp
    static constexpr int kLines = 224;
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
    unsigned texture() const { return target; }

    // Reads the last render back as 0xAARRGGBB rows, top first (for --gpu-vdp-check).
    void read(std::vector<uint32_t>& argb);

    long long copies = 0;                       // page maps made (VRAM states), over all frames
    long long pages = 0;                        // 256-byte pages taken, over all frames
    int most_copies = 0;                        // the most page maps in one frame
    int most_pages = 0;                         // the most pages in one frame
    long long pool_overflow = 0;                // frames past kPoolRows pages (later writes not shown)
    long long strip_frames = 0;                 // renders with remapped strip pixels
    long long sprite_overflow = 0;              // lines with more than kSprites sprites (drawn wrong)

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
    int strip_width = 0;
    unsigned program = 0, vao = 0, vram_tex = 0, maps_tex = 0, lines_tex = 0, strip_tex = 0, target = 0, fbo = 0;
    int target_width = 0;
};
