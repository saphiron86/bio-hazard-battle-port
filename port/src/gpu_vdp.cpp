// The VDP's picture drawn on the GPU: see gpu_vdp.h.
//
// Each line's record (GpuVdp::lines, a row of a 32-bit integer texture) holds:
//   [0]       registers 1, 2, 3 and 4 (a byte each, low first)
//   [1]       registers 7, 11, 12 and 16
//   [2]       registers 17 and 18, then the HUD row's repeat period (as Vdp::render_line works
//             it out)
//   [3]       planes A and B's horizontal scroll (Vdp::line_scroll)
//   [4-23]    VSRAM, two words each
//   [24-87]   the 64 colours as shown (Vdp::color: Color Vision Deficiency's too), 0xAARRGGBB
//   [88-90]   Smooth Scrolling's shifts, in output texels: plane A's, plane B's, and the level
//             sprites' (Vdp::sub_sprites_b)
//   [91]      the sprites drawn on the line, front first; the page map the line shows << 8
//   [92-]     each sprite: attribute word | row within it (flipped) << 16 | width - 1 << 24 |
//             height - 1 << 26 (in cells) | its shift << 28 (0: plane A's, 1: the level
//             sprites', 2: none); then its X in the view (the port's moves applied)
// VRAM goes up as a pool of 256-byte pages (a row each of an 8-bit texture): all 256 at the
// frame's first line, then those that changed since, after any line that wrote VRAM. Each page
// map (a row of `maps`) gives the pool row of each page for the lines from where it was made.
//
// Widescreen: main.cpp's strip rules (Vdp::extend_plane_a/b, strip_cache) may remap plane pixels
// in the strips (and, for some scenes, inside the original 320). Those rules are C++, so
// capture_line asks them about each pixel they may move, as render_line does at that line, and
// stores the remapped pixels in `strip`, a word per plane position (the shader looks plane A's
// up at its position, plane B's at its own):
//   bit 31    plane A remapped: bits 0-6 its pixel, bit 7 its priority, bit 8 drawn in front of
//             everything (Vdp::strip_fill_in_front)
//   bit 30    plane B remapped: bits 16-22 its pixel, bit 23 its priority
// The shader follows Vdp::render_line (render_pixels_plain at `scale` texels a game pixel), so
// the picture is the same byte for byte.

#include "gpu_vdp.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

#include "vdp.h"

namespace {

using GLenum = unsigned;
using GLuint = unsigned;
using GLint = int;
using GLsizei = int;
using GLchar = char;

constexpr GLenum GL_TEXTURE_2D = 0x0DE1, GL_RGBA8 = 0x8058, GL_RGBA = 0x1908, GL_BGRA = 0x80E1;
constexpr GLenum GL_UNSIGNED_BYTE = 0x1401, GL_UNSIGNED_INT = 0x1405;
constexpr GLenum GL_TEXTURE_2D_ARRAY = 0x8C1A;
constexpr GLenum GL_R8UI = 0x8232, GL_R32UI = 0x8236, GL_RED_INTEGER = 0x8D94;
constexpr GLenum GL_TEXTURE_MIN_FILTER = 0x2801, GL_TEXTURE_MAG_FILTER = 0x2800, GL_NEAREST = 0x2600;
constexpr GLenum GL_TEXTURE_WRAP_S = 0x2802, GL_TEXTURE_WRAP_T = 0x2803, GL_CLAMP_TO_EDGE = 0x812F;
constexpr GLenum GL_TRIANGLES = 0x0004, GL_TEXTURE0 = 0x84C0, GL_BLEND = 0x0BE2, GL_SCISSOR_TEST = 0x0C11;
constexpr GLenum GL_VERTEX_SHADER = 0x8B31, GL_FRAGMENT_SHADER = 0x8B30;
constexpr GLenum GL_COMPILE_STATUS = 0x8B81, GL_LINK_STATUS = 0x8B82;
constexpr GLenum GL_UNPACK_ROW_LENGTH = 0x0CF2, GL_UNPACK_ALIGNMENT = 0x0CF5, GL_PACK_ALIGNMENT = 0x0D05;
constexpr GLenum GL_FRAMEBUFFER = 0x8D40, GL_COLOR_ATTACHMENT0 = 0x8CE0, GL_FRAMEBUFFER_COMPLETE = 0x8CD5;
constexpr GLenum GL_FRAMEBUFFER_BINDING = 0x8CA6, GL_VIEWPORT = 0x0BA2, GL_CURRENT_PROGRAM = 0x8B8D;
constexpr GLenum GL_ACTIVE_TEXTURE = 0x84E0, GL_VERTEX_ARRAY_BINDING = 0x85B5;

#ifndef APIENTRY
#ifdef _WIN32
#define APIENTRY __stdcall
#else
#define APIENTRY
#endif
#endif

#define GPU_VDP_GL(X) \
    X(void, glGenTextures, (GLsizei, GLuint*)) \
    X(void, glDeleteTextures, (GLsizei, const GLuint*)) \
    X(void, glBindTexture, (GLenum, GLuint)) \
    X(void, glActiveTexture, (GLenum)) \
    X(void, glTexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*)) \
    X(void, glTexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*)) \
    X(void, glTexParameteri, (GLenum, GLenum, GLint)) \
    X(void, glTexImage3D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*)) \
    X(void, glTexSubImage3D, (GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLenum, const void*)) \
    X(void, glPixelStorei, (GLenum, GLint)) \
    X(void, glViewport, (GLint, GLint, GLsizei, GLsizei)) \
    X(void, glDisable, (GLenum)) \
    X(void, glGetIntegerv, (GLenum, GLint*)) \
    X(GLuint, glCreateShader, (GLenum)) \
    X(void, glShaderSource, (GLuint, GLsizei, const GLchar* const*, const GLint*)) \
    X(void, glCompileShader, (GLuint)) \
    X(void, glGetShaderiv, (GLuint, GLenum, GLint*)) \
    X(void, glGetShaderInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*)) \
    X(void, glDeleteShader, (GLuint)) \
    X(GLuint, glCreateProgram, ()) \
    X(void, glAttachShader, (GLuint, GLuint)) \
    X(void, glLinkProgram, (GLuint)) \
    X(void, glGetProgramiv, (GLuint, GLenum, GLint*)) \
    X(void, glGetProgramInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*)) \
    X(void, glDeleteProgram, (GLuint)) \
    X(void, glUseProgram, (GLuint)) \
    X(GLint, glGetUniformLocation, (GLuint, const GLchar*)) \
    X(void, glUniform1i, (GLint, GLint)) \
    X(void, glGenVertexArrays, (GLsizei, GLuint*)) \
    X(void, glDeleteVertexArrays, (GLsizei, const GLuint*)) \
    X(void, glBindVertexArray, (GLuint)) \
    X(void, glDrawArrays, (GLenum, GLint, GLsizei)) \
    X(void, glReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*)) \
    X(void, glGenFramebuffers, (GLsizei, GLuint*)) \
    X(void, glDeleteFramebuffers, (GLsizei, const GLuint*)) \
    X(void, glBindFramebuffer, (GLenum, GLuint)) \
    X(void, glFramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) \
    X(GLenum, glCheckFramebufferStatus, (GLenum))

#define DECLARE(ret, name, args) using name##_t = ret (APIENTRY*) args; name##_t name = nullptr;
GPU_VDP_GL(DECLARE)
#undef DECLARE

bool load()
{
    bool ok = true;
#define LOAD(ret, name, args) \
    name = reinterpret_cast<name##_t>(SDL_GL_GetProcAddress(#name)); \
    if (!name) { std::fprintf(stderr, "gpu-vdp: OpenGL function missing: %s\n", #name); ok = false; }
    GPU_VDP_GL(LOAD)
#undef LOAD
    return ok;
}

const char* kVertex = R"(
void main()
{
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);  // (0,0), (2,0), (0,2)
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

// Vdp::render_line for one pixel at scale 1. Row 0 of the output is line 0.
const char* kFragment = R"(
uniform highp usampler2D vram;
uniform highp usampler2D maps;
uniform highp usampler2D lines;
uniform highp usampler2D strips;
uniform int view_left;        // game pixels left of the original picture's first
uniform int scale;            // output texels per game pixel
uniform int strip_on;         // 1: `strips` holds this frame's remapped pixels
out vec4 frag;
int line, copy;

int vb(int a)
{
    a &= 0xFFFF;
    int row = int(texelFetch(maps, ivec2(a >> 8, copy), 0).r);
    return int(texelFetch(vram, ivec2(a & 255, row), 0).r);
}
uint L(int i) { return texelFetch(lines, ivec2(i, line), 0).r; }
int half_word(int first, int i) { uint w = L(first + (i >> 1)); return int((i & 1) != 0 ? w >> 16 : w & 0xFFFFu); }

vec4 color(int index)
{
    uint c = L(24 + (index & 63));
    return vec4(float((c >> 16) & 255u), float((c >> 8) & 255u), float(c & 255u), float(c >> 24)) / 255.0;
}

int entry_pixel(int entry, int x, int y, out bool priority)
{
    priority = (entry & 0x8000) != 0;
    int fx = x & 7, fy = y & 7;
    if ((entry & 0x0800) != 0) fx = 7 - fx;
    if ((entry & 0x1000) != 0) fy = 7 - fy;
    int pair = vb((entry & 0x7FF) * 32 + fy * 4 + (fx >> 1));
    int pixel = (fx & 1) != 0 ? pair & 15 : pair >> 4;
    return pixel != 0 ? ((entry >> 9) & 0x30) | pixel : 0;
}

int plane_pixel(int base, int x, int y, int width_cells, int height_cells, out bool priority)
{
    x &= width_cells * 8 - 1;
    y &= height_cells * 8 - 1;
    int at = (base + ((y >> 3) * width_cells + (x >> 3)) * 2) & 0xFFFF;
    return entry_pixel(vb(at) << 8 | vb(at | 1), x, y, priority);
}

int plane_size(int s) { return s == 1 ? 64 : s == 3 ? 128 : 32; }

int floor_mod(int a, int b) { int r = a - b * (a / b); return r < 0 ? r + b : r; }   // (GLSL's % is undefined below 0)
int floor_div(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
uint strip_at(int x) { return strip_on != 0 ? texelFetch(strips, ivec2(x + view_left + 2, line), 0).r : 0u; }

void main()
{
    int ox = int(gl_FragCoord.x);
    line = int(gl_FragCoord.y);
    uint w0 = L(0), w1 = L(1), w2 = L(2), w3 = L(3);
    copy = int(L(91) >> 8);
    int r1 = int(w0 & 255u), r2 = int((w0 >> 8) & 255u), r3 = int((w0 >> 16) & 255u), r4 = int(w0 >> 24);
    int r7 = int(w1 & 255u), r11 = int((w1 >> 8) & 255u), r12 = int((w1 >> 16) & 255u), r16 = int(w1 >> 24);
    int r17 = int(w2 & 255u), r18 = int((w2 >> 8) & 255u), window_period = int(w2 >> 16);
    if ((r1 & 0x40) == 0) {                         // display disabled
        frag = color(r7);
        return;
    }
    bool h40 = (r12 & 1) != 0;
    int native_width = h40 ? 320 : 256;
    int plane_w = plane_size(r16 & 3), plane_h = plane_size((r16 >> 4) & 3);
    int base_a = (r2 & 0x38) << 10, base_b = (r4 & 7) << 13;
    int base_window = h40 ? (r3 & 0x3C) << 10 : (r3 & 0x3E) << 10;
    int hs_a = int(w3 & 0xFFFFu), hs_b = int(w3 >> 16);
    hs_a -= (hs_a & 0x8000) << 1;                   // (signed, as line_scroll gives them)
    hs_b -= (hs_b & 0x8000) << 1;
    bool column_vscroll = (r11 & 4) != 0;
    int window_vp = (r18 & 0x1F) * 8;
    bool window_line = (r18 & 0x80) != 0 ? line >= window_vp : line < window_vp;
    int window_hp = (r17 & 0x1F) * 16;
    bool window_right = (r17 & 0x80) != 0;
    int window_w = h40 ? 64 : 32;

    // x: the unshifted position (the window), xa and xb plane A's and B's (render_line).
    int sub_a = int(L(88)), sub_b = int(L(89)), sub_level = int(L(90));
    int x = floor_div(ox, scale) - view_left;
    int xa = floor_div(ox - sub_a, scale) - view_left;
    int xb = floor_div(ox - sub_b, scale) - view_left;
    int column = clamp(xa >> 4, 0, 19);
    int vs_a = half_word(4, column_vscroll ? column * 2 : 0);
    int vs_b = half_word(4, column_vscroll ? column * 2 + 1 : 1);

    bool pri_a, pri_b;
    int b;
    uint sw_b = strip_at(xb);
    if ((sw_b & 0x40000000u) != 0u) {               // remapped by a strip rule
        b = int((sw_b >> 16) & 127u);
        pri_b = (sw_b & 0x800000u) != 0u;
    } else {
        b = plane_pixel(base_b, xb - hs_b, line + vs_b, plane_w, plane_h, pri_b);
    }
    uint sw = strip_at(xa);
    int a;
    bool in_native = x >= 0 && x < native_width;
    bool in_window = in_native && (window_line || (window_right ? x >= window_hp : x < window_hp));
    if (in_window)
        a = plane_pixel(base_window, x, line, window_w, 32, pri_a);
    else if (window_line)                           // past the picture's edges: the HUD extended
        a = plane_pixel(base_window, window_period != 0 ? floor_mod(x, window_period)
                                                        : (x < 0 ? 0 : native_width - 8) + (x & 7),
                        line, window_w, 32, pri_a);
    else if ((sw & 0x80000000u) != 0u) {            // remapped by a strip rule
        a = int(sw & 127u);
        pri_a = (sw & 0x80u) != 0u;
        if ((sw & 0x100u) != 0u && a != 0) {        // in front of everything
            frag = color(a);
            return;
        }
    } else
        a = plane_pixel(base_a, xa - hs_a, line + vs_a, plane_w, plane_h, pri_a);

    int s = 0;
    bool pri_s = false;
    int count = int(L(91) & 255u);
    for (int i = 0; i < count; i++) {
        uint e = L(92 + 2 * i);
        int cells_w = int((e >> 24) & 3u) + 1, cells_h = int((e >> 26) & 3u) + 1;
        int kind = int((e >> 28) & 3u);
        int first = (int(L(93 + 2 * i)) + view_left) * scale + (kind == 0 ? sub_a : kind == 1 ? sub_level : 0);
        if (ox < first)
            continue;
        int cx = (ox - first) / scale;
        if (cx >= cells_w * 8)
            continue;
        int attr = int(e & 0xFFFFu), row = int((e >> 16) & 31u);
        int col = (attr & 0x0800) != 0 ? cells_w * 8 - 1 - cx : cx;
        int tile = (attr & 0x7FF) + (col >> 3) * cells_h + (row >> 3);
        int pair = vb(tile * 32 + (row & 7) * 4 + ((col & 7) >> 1));
        int pixel = (col & 1) != 0 ? pair & 15 : pair >> 4;
        if (pixel == 0)
            continue;
        s = ((attr >> 9) & 0x30) | pixel;
        pri_s = (attr & 0x8000) != 0;
        break;
    }

    int pixel;
    if (s != 0 && pri_s) pixel = s;
    else if (a != 0 && pri_a) pixel = a;
    else if (b != 0 && pri_b) pixel = b;
    else if (s != 0) pixel = s;
    else if (a != 0) pixel = a;
    else if (b != 0) pixel = b;
    else pixel = r7;
    frag = color(pixel);
}
)";

GLuint compile(GLenum type, const char* body)
{
    std::string code = "#version 330 core\n";
    code += body;
    const char* source = code.c_str();
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        std::fprintf(stderr, "gpu-vdp: shader compile error:\n%s\n", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

GLuint integer_texture(GLenum format, int width, int height)
{
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, format, width, height, 0, GL_RED_INTEGER,
                 format == GL_R8UI ? GL_UNSIGNED_BYTE : GL_UNSIGNED_INT, nullptr);
    return t;
}

}  // namespace

bool GpuVdp::init()
{
    if (!load())
        return false;
    GLuint vs = compile(GL_VERTEX_SHADER, kVertex), fs = compile(GL_FRAGMENT_SHADER, kFragment);
    if (!vs || !fs)
        return false;
    program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(program, sizeof(log), nullptr, log);
        std::fprintf(stderr, "gpu-vdp: shader link error:\n%s\n", log);
        glDeleteProgram(program);
        program = 0;
        return false;
    }
    glGenVertexArrays(1, &vao);
    glGenTextures(1, &vram_tex);
    glGenTextures(1, &maps_tex);
    lines_tex = integer_texture(GL_R32UI, kLineWords, kLines);
    strip_tex = integer_texture(GL_R32UI, kMaxWidth + 2 * kStripMargin, kLines);
    glGenTextures(1, &target);
    glGenFramebuffers(1, &fbo);
    return true;
}

void GpuVdp::shutdown()
{
    if (!program)
        return;
    glDeleteProgram(program);
    glDeleteVertexArrays(1, &vao);
    GLuint textures[5] = {vram_tex, maps_tex, lines_tex, strip_tex, target};
    glDeleteTextures(5, textures);
    glDeleteFramebuffers(1, &fbo);
    program = 0;
}

void GpuVdp::capture_line(const Vdp& vdp, int line, int width, int left)
{
    if (line < 0 || line >= kLines)
        return;
    width = std::min(width, kMaxWidth);
    if (line == 0) {
        versions = 0;
        pool_rows = 0;
        overflowed = false;
        strip_used = false;
        strip_width = width + 2 * kStripMargin;
    }
    // (Lines with the display off show only the backdrop, so they need no copy.)
    if ((vdp.reg[1] & 0x40) && (versions == 0 || vdp.vram_writes != vram_writes)) {
        if (pool.size() < (size_t)kPoolRows * 256)
            pool.resize((size_t)kPoolRows * 256);
        bool changed = versions == 0;
        for (int page = 0; page < 256; page++) {
            const uint8_t* now = vdp.vram + page * 256;
            if (versions > 0 && std::memcmp(&pool[(size_t)map_now[page] * 256], now, 256) == 0)
                continue;
            if (pool_rows == kPoolRows) {           // (later changes not shown this frame)
                overflowed = true;
                break;
            }
            std::memcpy(&pool[(size_t)pool_rows * 256], now, 256);
            map_now[page] = pool_rows++;
            changed = true;
        }
        if (changed) {
            versions++;
            if (maps.size() < (size_t)versions * 256)
                maps.resize((size_t)versions * 256);
            std::memcpy(&maps[(size_t)(versions - 1) * 256], map_now, sizeof map_now);
        }
        vram_writes = vdp.vram_writes;
    }
    const uint8_t* reg = vdp.reg;
    uint32_t* w = lines[line];
    w[0] = reg[1] | reg[2] << 8 | reg[3] << 16 | (uint32_t)reg[4] << 24;
    w[1] = reg[7] | reg[11] << 8 | reg[12] << 16 | (uint32_t)reg[16] << 24;

    const bool h40 = reg[12] & 0x01;
    const int native_width = h40 ? 320 : 256;
    const int window_vp = (reg[18] & 0x1F) * 8;
    const bool window_line = (reg[18] & 0x80) ? line >= window_vp : line < window_vp;
    const int window_w = h40 ? 64 : 32;
    int window_period = 0;                          // as Vdp::render_line works it out
    if (window_line) {
        const int base_window = h40 ? (reg[3] & 0x3C) << 10 : (reg[3] & 0x3E) << 10;
        const int native_cells = native_width / 8;
        const int row_at = base_window + (line >> 3) * window_w * 2;
        auto entry = [&](int c) { return vdp.vram[(row_at + c * 2) & 0xFFFF] << 8 | vdp.vram[(row_at + c * 2 + 1) & 0xFFFF]; };
        for (int p = 1; p <= 8 && !window_period; p++) {
            bool repeats = true;
            for (int c = 2; c + p < native_cells - 2 && repeats; c++)
                repeats = entry(c) == entry(c + p);
            if (repeats)
                window_period = p * 8;
        }
    }
    w[2] = reg[17] | reg[18] << 8 | (uint32_t)window_period << 16;
    int hs_a, hs_b;
    vdp.line_scroll(line, hs_a, hs_b);
    w[3] = (uint32_t)(hs_a & 0xFFFF) | (uint32_t)(hs_b & 0xFFFF) << 16;
    for (int i = 0; i < 20; i++)
        w[4 + i] = vdp.vsram[i * 2] | (uint32_t)vdp.vsram[i * 2 + 1] << 16;
    for (int i = 0; i < 64; i++)
        w[24 + i] = vdp.color(i);

    // The line's sprites, as render_line picks them: in link order, at most 20 counted, stopping
    // at a masking sprite, each moved by sprite_offset; then the port's extra sprites.
    int count = 0;
    bool overflow = false;
    auto add = [&](uint16_t attr, int row, int cells_w, int cells_h, int x, int kind) {
        if (count == kSprites) {
            overflow = true;
            return;
        }
        w[92 + count * 2] = attr | (uint32_t)row << 16 | (uint32_t)(cells_w - 1) << 24 | (uint32_t)(cells_h - 1) << 26
                            | (uint32_t)kind << 28;
        w[93 + count * 2] = (uint32_t)x;
        count++;
    };
    // (A sprite's shift, as render_line picks it: kind 0 plane A's, 1 the level sprites', 2 none.)
    auto kind_of = [&](const std::vector<uint8_t>& level, size_t i) {
        if (level.empty())
            return 0;
        return i < level.size() && level[i] && scale > 1 ? 1 : 2;
    };
    if (reg[1] & 0x40) {
        const int base_sprites = h40 ? (reg[5] & 0x7E) << 9 : (reg[5] & 0x7F) << 9;
        const int max_sprites = h40 ? 80 : 64;
        const int max_per_line = vdp.sprite_limit ? (h40 ? 20 : 16) : max_sprites;
        int link = 0, on_line = 0;
        bool nonzero_x_seen = false, masked = false;
        for (int n = 0; n < max_sprites; n++) {
            const uint8_t* s = &vdp.vram[(base_sprites + link * 8) & 0xFFFF];
            const int y = ((s[0] << 8 | s[1]) & 0x3FF) - 128 + vdp.sprite_y_shift;
            const int cells_w = ((s[2] >> 2) & 3) + 1, cells_h = (s[2] & 3) + 1;
            const uint16_t attr = s[4] << 8 | s[5];
            const int raw_x = (s[6] << 8 | s[7]) & 0x1FF;
            int line_y = y;
            if (vdp.sprite_offset) {
                int dx = 0, dy = 0;
                vdp.sprite_offset(link, line, attr, 1, dx, dy);
                line_y += dy;
            }
            if (line >= line_y && line < line_y + cells_h * 8 && on_line++ < max_per_line) {
                const bool nonzero_x_seen_before = nonzero_x_seen;
                if (raw_x == 0) {
                    if (nonzero_x_seen && vdp.sprite_masking) {
                        masked = true;
                        break;
                    }
                } else {
                    nonzero_x_seen = true;
                }
                int shift = 0, dy = 0;
                if (vdp.sprite_offset) {
                    int dx = 0;
                    vdp.sprite_offset(link, line, attr, 1, dx, dy);
                    shift += dx;
                }
                int row = line - (y + dy);
                if (!nonzero_x_seen_before && vdp.masking_lead(base_sprites, link, line))
                    row = -1;
                if (row >= 0 && row < cells_h * 8) {
                    if (attr & 0x1000)
                        row = cells_h * 8 - 1 - row;
                    add(attr, row, cells_w, cells_h, raw_x - 128 + shift, kind_of(vdp.sprite_level, link));
                }
            }
            link = s[3] & 0x7F;
            if (link == 0)
                break;
        }
        for (size_t i = 0; !masked && i + 8 <= vdp.extra_sprites.size(); i += 8) {
            const uint8_t* s = &vdp.extra_sprites[i];
            const int y = ((s[0] << 8 | s[1]) & 0x3FF) - 128 + vdp.sprite_y_shift;
            const int cells_w = ((s[2] >> 2) & 3) + 1, cells_h = (s[2] & 3) + 1;
            const uint16_t attr = s[4] << 8 | s[5];
            int row = line - y;
            if (row < 0 || row >= cells_h * 8)
                continue;
            if (attr & 0x1000)
                row = cells_h * 8 - 1 - row;
            add(attr, row, cells_w, cells_h, ((s[6] << 8 | s[7]) & 0x1FF) - 128, kind_of(vdp.extra_sprite_level, i / 8));
        }
    }
    sprite_overflow += overflow;
    w[91] = count | (versions > 0 ? versions - 1 : 0) << 8;

    int sub_a = 0, sub_b = 0;
    if (scale > 1 && vdp.smooth_scroll && (reg[1] & 0x40))
        vdp.smooth_scroll(line, hs_a, hs_b, scale, sub_a, sub_b);
    w[88] = (uint32_t)sub_a;
    w[89] = (uint32_t)sub_b;
    w[90] = (uint32_t)(scale > 1 ? vdp.sub_sprites_b : 0);

    // The strip rules' remapped pixels (render_line's), by plane position.
    uint32_t* row = strip[line];
    std::memset(row, 0, sizeof(strip[0]));
    if (!(reg[1] & 0x40) || (!vdp.extend_plane_a && !vdp.extend_plane_b))
        return;
    static const int kSizes[4] = {32, 64, 32, 128};
    const int plane_w = kSizes[reg[16] & 3], plane_h = kSizes[(reg[16] >> 4) & 3];
    const int base_a = (reg[2] & 0x38) << 10, base_b = (reg[4] & 0x07) << 13;
    const bool column_vscroll = reg[11] & 0x04;
    for (int i = 0; i < strip_width; i++) {
        const int x = i - left - kStripMargin;
        const bool in_native = x >= 0 && x < native_width;
        int column = x >> 4;
        column = column < 0 ? 0 : column > 19 ? 19 : column;
        const int vs_a = column_vscroll ? vdp.vsram[column * 2] : vdp.vsram[0];
        const int vs_b = column_vscroll ? vdp.vsram[column * 2 + 1] : vdp.vsram[1];
        bool pri = false;
        if ((vdp.extend_plane_b_inside || !in_native) && vdp.extend_plane_b) {
            int bx = x - hs_b, by = line + vs_b;
            if (vdp.extend_plane_b(x, line, bx, by)) {
                const int b = vdp.strip_pixel_b(base_b, bx, by, plane_w, plane_h, pri);
                if (vdp.strip_b_priority_right && x >= native_width)
                    pri = true;
                row[i] |= 0x40000000u | (uint32_t)b << 16 | (pri ? 0x800000u : 0);
                strip_used = true;
            }
        }
        // (Whether the window covers it is the shader's to say: it goes by the unshifted position.)
        if ((vdp.extend_plane_a_inside || !in_native) && vdp.extend_plane_a) {
            int px = x - hs_a, py = line + vs_a;
            pri = false;
            if (vdp.extend_plane_a(x, line, px, py)) {
                const int a = vdp.strip_pixel(base_a, px, py, plane_w, plane_h, pri);
                const bool front = (vdp.strip_fill_in_front || (vdp.strip_fill_in_front_left && x < 0)) && a;
                row[i] |= 0x80000000u | (uint32_t)a | (pri ? 0x80u : 0) | (front ? 0x100u : 0);
                strip_used = true;
            }
        }
    }
}

void GpuVdp::render(int width, int left)
{
    width = std::min(width, kMaxTexels);
    // (The window's frame draws after this: what it has bound is put back.)
    GLint was_fbo = 0, was_viewport[4] = {}, was_program = 0, was_active = 0, was_vao = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &was_fbo);
    glGetIntegerv(GL_VIEWPORT, was_viewport);
    glGetIntegerv(GL_CURRENT_PROGRAM, &was_program);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &was_active);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &was_vao);

    copies += versions;
    pages += pool_rows;
    most_copies = std::max(most_copies, versions);
    most_pages = std::max(most_pages, pool_rows);
    pool_overflow += overflowed;
    const int rows_now = std::max(pool_rows, 1), maps_now = std::max(versions, 1);
    if (pool.size() < 256)
        pool.resize(256);
    if (maps.size() < 256)
        maps.resize(256);
    auto fit = [](unsigned tex, int unit, GLenum format, int width, int& rows, int need) {
        glActiveTexture(GL_TEXTURE0 + unit);
        glBindTexture(GL_TEXTURE_2D, tex);
        if (need <= rows)
            return;
        rows = std::max(need, std::max(rows * 2, 256));
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, format, width, rows, 0, GL_RED_INTEGER,
                     format == GL_R8UI ? GL_UNSIGNED_BYTE : GL_UNSIGNED_INT, nullptr);
    };
    fit(vram_tex, 1, GL_R8UI, 256, pool_tex_rows, rows_now);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, rows_now, GL_RED_INTEGER, GL_UNSIGNED_BYTE, pool.data());
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    fit(maps_tex, 4, GL_R32UI, 256, maps_tex_rows, maps_now);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, maps_now, GL_RED_INTEGER, GL_UNSIGNED_INT, maps.data());
    // Only the words in use: the most sprites any line has.
    int used = 92;
    for (const auto& l : lines)
        used = std::max(used, 92 + 2 * (int)(l[91] & 255));
    glActiveTexture(GL_TEXTURE0 + 2);
    glBindTexture(GL_TEXTURE_2D, lines_tex);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, kLineWords);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, used, kLines, GL_RED_INTEGER, GL_UNSIGNED_INT, lines);
    if (strip_used) {
        strip_frames++;
        glActiveTexture(GL_TEXTURE0 + 3);
        glBindTexture(GL_TEXTURE_2D, strip_tex);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, kMaxWidth + 2 * kStripMargin);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, strip_width, kLines, GL_RED_INTEGER, GL_UNSIGNED_INT, strip);
    }
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glActiveTexture(GL_TEXTURE0);

    if (width != target_width) {
        glBindTexture(GL_TEXTURE_2D, target);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, kLines, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            std::fprintf(stderr, "gpu-vdp: the frame's framebuffer is incomplete\n");
        target_width = width;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, width, kLines);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "vram"), 1);
    glUniform1i(glGetUniformLocation(program, "lines"), 2);
    glUniform1i(glGetUniformLocation(program, "strips"), 3);
    glUniform1i(glGetUniformLocation(program, "maps"), 4);
    glUniform1i(glGetUniformLocation(program, "view_left"), left);
    glUniform1i(glGetUniformLocation(program, "scale"), scale);
    glUniform1i(glGetUniformLocation(program, "strip_on"), strip_used ? 1 : 0);
    glBindVertexArray(vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)was_fbo);
    glViewport(was_viewport[0], was_viewport[1], was_viewport[2], was_viewport[3]);
    glUseProgram((GLuint)was_program);
    glBindVertexArray((GLuint)was_vao);
    glActiveTexture((GLenum)was_active);
}

void GpuVdp::read(std::vector<uint32_t>& argb)
{
    argb.resize((size_t)target_width * kLines);
    GLint was_fbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &was_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, target_width, kLines, GL_BGRA, GL_UNSIGNED_BYTE, argb.data());
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)was_fbo);
}
