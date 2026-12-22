// The VDP's picture drawn on the GPU: see gpu_vdp.h.
//
// Each line's record (GpuVdp::lines, a row of a 32-bit integer texture) holds:
//   [0]       registers 1, 2, 3 and 4 (a byte each, low first)
//   [1]       registers 7, 11, 12 and 16
//   [2]       registers 17 and 18, then the HUD row's repeat period (as Vdp::render_line works
//             it out), and the line's overlay rows << 24 (see [252])
//   [3]       planes A and B's horizontal scroll (Vdp::line_scroll)
//   [4-23]    VSRAM, two words each
//   [24-87]   the 64 colours as shown (Vdp::color: Color Vision Deficiency's too), 0xAARRGGBB
//   [88-90]   Smooth Scrolling's shifts, in output texels: plane A's, plane B's, and the level
//             sprites' (Vdp::sub_sprites_b)
//   [91]      the sprites drawn on the line, front first; the page map the line shows << 8
//   [92-]     each sprite: attribute word | row within it (flipped) << 16 | width - 1 << 24 |
//             height - 1 << 26 (in cells) | its shift << 28 (0: plane A's, 1: the level
//             sprites', 2: none) | blended soft << 30 (Vdp::soft_sprites; with bit 31
//             too, within kSoftEdge lines of one: no pixels, only its blurred edge); bit 31 alone: the
//             Spin Laser's helix); then its X in the view (the port's moves applied; the
//             helix's in 16 bits, its power << 16; there 3-6 is one of own_tex's pictures,
//             laid over what is behind it, and 7 a sprite that such a picture stands for; 8-9,
//             a Bioship's picture, with its row << 20; a blended one's in 16 bits too, a cloud 1 << 16)
//   [253-]    the overlay rows on the line (Vdp::overlays, at most kOverlayRows), each in
//             three words (only uploaded when a line has any): where its row's pixels start in `overlay_px`, its first output texel
//             less the view's and plane A's shifts (signed), and its width | priority << 16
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

#include "ships.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstddef>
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
constexpr GLenum GL_MAX_DRAW_BUFFERS = 0x8824, GL_MAX_COLOR_ATTACHMENTS = 0x8CDF;
constexpr GLenum GL_RGBA8UI = 0x8D7C, GL_RGBA_INTEGER = 0x8D99;
constexpr GLenum GL_LINEAR = 0x2601, GL_ONE = 1, GL_COLOR_BUFFER_BIT = 0x4000, GL_FLOAT = 0x1406;
constexpr GLenum GL_ARRAY_BUFFER = 0x8892, GL_STREAM_DRAW = 0x88E0;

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
    X(GLenum, glCheckFramebufferStatus, (GLenum)) \
    X(void, glDrawBuffers, (GLsizei, const GLenum*)) \
    X(void, glReadBuffer, (GLenum)) \
    X(void, glEnable, (GLenum)) \
    X(void, glBlendFunc, (GLenum, GLenum)) \
    X(void, glClearColor, (float, float, float, float)) \
    X(void, glClear, (unsigned)) \
    X(void, glUniform1f, (GLint, float)) \
    X(void, glUniform2f, (GLint, float, float)) \
    X(void, glUniform2i, (GLint, GLint, GLint)) \
    X(void, glUniform4fv, (GLint, GLsizei, const float*)) \
    X(void, glUniform3f, (GLint, float, float, float)) \
    X(void, glUniform4i, (GLint, GLint, GLint, GLint, GLint)) \
    X(void, glGenBuffers, (GLsizei, GLuint*)) \
    X(void, glDeleteBuffers, (GLsizei, const GLuint*)) \
    X(void, glBindBuffer, (GLenum, GLuint)) \
    X(void, glBufferData, (GLenum, std::ptrdiff_t, const void*, GLenum)) \
    X(void, glEnableVertexAttribArray, (GLuint)) \
    X(void, glVertexAttribPointer, (GLuint, GLint, GLenum, unsigned char, GLsizei, const void*)) \
    X(void, glVertexAttribDivisor, (GLuint, GLuint)) \
    X(void, glDrawArraysInstanced, (GLenum, GLint, GLsizei, GLsizei))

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
uniform highp usampler2D overlay_px;  // the overlays' pictures, one after another, 1024 across
uniform int view_left;        // game pixels left of the original picture's first
uniform int scale;            // output texels per game pixel
uniform int strip_on;         // 1: `strips` holds this frame's remapped pixels
#ifdef EMISSIVE
// The plane glow (lights::PlaneGlow), at scale 1: plane A's glowing pixels in their colour times
// `emis_gain`, and in alpha a glint on the points of colour `emis_spark`.
uniform int emis_mask0, emis_mask1;   // (bits as int: the loader has no glUniform1ui)
uniform int emis_lo, emis_hi, emis_spark, emis_cam;
uniform float emis_time, emis_gain;
#endif
#ifdef SKYMAP
// The sky's parts (lights::Sky), at scale 1: plane B's colour; and the cover of the clouds that
// are sprites (r), plane A's clouds (g) and the starfield's dust (b).
layout(location = 0) out vec4 sky_color;
layout(location = 1) out vec4 sky_cover;
#else
uniform sampler2D sky_tex, sky_cov;     // as blurred (draw_sky)
uniform float sky_size;                 // their game pixels across
#endif
uniform int sky_on, sky_stars, sky_cloud_a;
uniform float sky_time;
#if !defined(SKYMAP) && !defined(SOFTMAP) && !defined(EMISSIVE)
#define SOFT_SPRITES
uniform sampler2D soft_tex;             // the soft sprites, as blurred (draw_soft)
uniform float soft_size;
uniform highp usampler2D shade_tex0, shade_tex1;    // a still background's maps (backdrop.h)
uniform int shade_on, shade_steps, shade_repeat, shade_veil;    // (its path's steps; Picture::repeat, veil)
uniform int far_on;                     // stage 2's far creatures (scenery.h): the sky's, below them the towers'
uniform sampler2D far_tex;
uniform int shade_lava, lava_cam;       // stage 4's lava lake (Picture::lava): its maps' own meaning, and its light
uniform float lava_light, lava_time;
uniform vec3 lava_rows[16];
uniform ivec2 shade_second;             // (Layer::second of each map)
uniform ivec4 shade_box0, shade_box1;   // where each lies in the level: x, y, width, height
uniform ivec2 shade_from;               // the level X from which each map's chunks are held
uniform ivec2 shade_path;               // the path's colours, a byte each
#endif
uniform int soft_on;                    // (2: clouds as well, below the others in soft_tex)
uniform ivec2 soft_pri, soft_kind;      // the others', the clouds'
uniform highp usampler2D helix_tex;     // the Spin Laser's double helix, a picture under another
uniform int helix_phase;                // (-1: as the game draws it)
#define SHIP_W 76
#define SHIP_H 52
uniform sampler2D own_tex;              // the Power Star's and its flash's pictures, then the Bioships'
#ifdef LAYERED
// Vdp::LineLayers: BLow, ALow, SpritesLow, BHigh, AHigh, SpritesB, SpritesHigh, SpritesBLow.
layout(location = 0) out vec4 o0;
layout(location = 1) out vec4 o1;
layout(location = 2) out vec4 o2;
layout(location = 3) out vec4 o3;
layout(location = 4) out vec4 o4;
layout(location = 5) out vec4 o5;
layout(location = 6) out vec4 o6;
layout(location = 7) out vec4 o7;
uniform int sprite_shift;     // the level sprites' layer shift (render_layer_line's shift[1])
#elif !defined(SKYMAP)
out vec4 frag;
#endif
int line, copy;

int vb(int a)
{
    a &= 0xFFFF;
    int row = int(texelFetch(maps, ivec2(a >> 8, copy), 0).r);
    return int(texelFetch(vram, ivec2(a & 255, row), 0).r);
}
uint L(int i) { return texelFetch(lines, ivec2(i, line), 0).r; }
int half_word(int first, int i) { uint w = L(first + (i >> 1)); return int((i & 1) != 0 ? w >> 16 : w & 0xFFFFu); }

// (A colour with 64 added: darker, the helix's strand behind.)
uint sprite_color(int index)
{
    uint c = L(24 + (index & 63));
    if ((index & 64) != 0)
        c = 0xFF000000u | (((c >> 16) & 255u) * 141u >> 8) << 16 | (((c >> 8) & 255u) * 141u >> 8) << 8 | ((c & 255u) * 141u >> 8);
    return c;
}

vec4 color(int index)
{
    uint c = sprite_color(index);
    return vec4(float((c >> 16) & 255u), float((c >> 8) & 255u), float(c & 255u), float(c >> 24)) / 255.0;
}

vec4 unpack(uint c)
{
    return vec4(float((c >> 16) & 255u), float((c >> 8) & 255u), float(c & 255u), float(c >> 24)) / 255.0;
}

#ifdef LAYERED
// main.cpp's render_layer_line after render_line: where a layer moves with the front layer here,
// its pixel takes the front pixel's colour (hqx would bleed hidden pixels into visible ones).
void layered_out(uint lay[8], bool window_line, int r1)
{
    if ((r1 & 0x40) != 0) {
        int sh[4] = int[4](window_line ? 0 : int(L(88)), sprite_shift, int(L(89)), 0);
        int order[8] = int[8](0, 1, 2, 7, 3, 4, 5, 6);
        int moves[8] = int[8](2, 0, 1, 2, 0, 3, 1, 3);
        int top = 7;
        while (top > 0 && lay[order[top]] == 0u)
            top--;
        int front = order[top];
        for (int i = 0; i < top; i++)
            if (sh[moves[order[i]]] == sh[moves[front]])
                lay[order[i]] = lay[front];
    }
    o0 = unpack(lay[0]); o1 = unpack(lay[1]); o2 = unpack(lay[2]); o3 = unpack(lay[3]);
    o4 = unpack(lay[4]); o5 = unpack(lay[5]); o6 = unpack(lay[6]); o7 = unpack(lay[7]);
}
#endif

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

#ifdef SOFT_SPRITES
// What a still background has for a plane's pixel `index`, at `px`, `py` of the plane whose name
// table is at `base` (the level's second map is drawn at $E000), or 0: it is as the game draws it.
uvec4 shade_at(int base, int px, int py, int x, int index)
{
    bool second = base == 0xE000;
    if (!second && base != 0xC000)
        return uvec4(0u);
    int from = second ? shade_from.y : shade_from.x;
    int rel = (px - from) & 511;
    if (rel >= 416 && x < 160)                      // (past the chunks held: the left strip's)
        rel -= 512;
    if (from + rel < 0)                             // (left of the level's start: repeated from further in)
        rel += shade_repeat;
    ivec4 b = second ? shade_box1 : shade_box0;
    ivec2 p = ivec2(from + rel, py & 511) - b.xy;
    if (p.x < 0 || p.y < 0 || p.x >= b.z || p.y >= b.w)
        return uvec4(0u);
    uvec4 t = second ? texelFetch(shade_tex1, p, 0) : texelFetch(shade_tex0, p, 0);
    return int(t.r) == index + 1 ? t : uvec4(0u);
}

// The lava lake (backdrop.cpp, stage4), at the game's own pixels: slow plates of crust with the
// melt glowing in the cracks between them; now and then a bubble bursts through and leaves a
// molten spot, which crusts over again. In seven flat colours. All that is far lies flatter.
float lava_hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float lava_noise(vec2 p)
{
    vec2 i = floor(p), f = p - i;
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(lava_hash(i), lava_hash(i + vec2(1.0, 0.0)), f.x),
               mix(lava_hash(i + vec2(0.0, 1.0)), lava_hash(i + vec2(1.0, 1.0)), f.x), f.y);
}
float lava_heat(float mx, float down)
{
    float t = lava_time;
    float flat_y = 3.2 * log(1.0 + down / 5.0);
    vec2 p = vec2(mx / 25.0 + t * 0.0012, flat_y + t * 0.0004);
    p += (vec2(lava_noise(p * 1.4 + vec2(t * 0.004, 7.0)), lava_noise(p * 1.4 + vec2(31.0, t * 0.0035))) - 0.5) * 0.7;
    // The plates: each round a point that drifts about; how near the edge to the next is.
    vec2 cell = floor(p);
    float d1 = 9.0, d2 = 9.0, own = 0.0;
    for (int j = -1; j <= 1; j++)
        for (int i = -1; i <= 1; i++) {
            vec2 q = cell + vec2(float(i), float(j));
            float h = lava_hash(q), k = lava_hash(q + 57.0);
            vec2 at = q + 0.5 + 0.36 * vec2(sin(t * (0.005 + 0.006 * h) + 6.28 * k), cos(t * (0.006 + 0.005 * k) + 6.28 * h));
            float d = length(p - at);
            if (d < d1)
                d2 = d1, d1 = d, own = h;
            else if (d < d2)
                d2 = d;
        }
    float crack = smoothstep(0.02, 0.34, d2 - d1);
    float grain = lava_noise(p * vec2(5.0, 3.0));
    float crust = mix(0.93, 0.10 + 0.20 * own + 0.18 * grain, crack);
    float swirl = lava_noise(vec2(p.x * 1.6 + 2.0 * lava_noise(p * 1.1 + t * 0.003), p.y * 2.6 - t * 0.004));
    float streak = lava_noise(vec2(p.x * 3.4 + 3.0 * swirl, p.y * 6.0 + t * 0.006));
    float melt = 0.42 + 0.26 * swirl + 0.24 * streak;
    // The bubbles, one at a time in each stretch of 84 pixels: a dome swelling, bright, a ring as it
    // bursts, and the spot it opens, widest soon after, then closing from its edge.
    float open = 0.0, dome = 0.0, ring = 0.0, fresh = 0.0;
    float wobble = lava_noise(p * vec2(2.6, 2.0) + 19.0) - 0.5;
    float stretch = floor(mx / 84.0);
    for (int i = -1; i <= 1; i++) {
        float n = stretch + float(i), h = lava_hash(vec2(n, 11.0)), at = t / (560.0 + 340.0 * h) + h * 5.0;
        float turn = floor(at), life = (at - turn) * (560.0 + 340.0 * h);      // (frames)
        float y = 5.0 + 23.0 * lava_hash(vec2(n, turn + 3.0)), big = 0.55 + 0.45 * y / 28.0;
        vec2 off = vec2(mx - (n + 0.15 + 0.7 * lava_hash(vec2(n + 40.0, turn))) * 84.0, down - y) / big;
        float r = length(off / vec2(4.6, 2.6));
        if (life < 40.0 && r < life / 40.0)
            dome = off.y < -0.5 ? 1.0 : 0.85;
        if (life >= 40.0 && life < 62.0)
            ring = max(ring, (1.0 - (life - 40.0) / 22.0) * (1.0 - smoothstep(0.15, 0.4, abs(r - 0.9 - (life - 40.0) * 0.07))));
        float wide = smoothstep(20.0, 75.0, life) * (1.0 - smoothstep(130.0, 420.0, life));
        float spot = length(off / vec2(25.0, 9.0)) + wobble * 0.7;
        fresh = max(fresh, (1.0 - smoothstep(60.0, 300.0, life)) * (1.0 - smoothstep(0.0, 0.8, spot)));
        open = max(open, (1.0 - smoothstep(wide - 0.22, wide + 0.10, spot)) * smoothstep(0.0, 0.2, wide));
    }
    float heat = mix(crust, melt + 0.28 * fresh, open);
    heat = max(heat, dome) + 0.45 * ring;
    return heat;
}
vec3 lava_color(uvec4 t, int base, int px, int py, int x, float at)
{
    int row = py & 511;
    vec3 surface = lava_rows[clamp(row - 168, 0, 15)];
    float deep = smoothstep(178.5, 183.0, float(row));
    if (deep <= 0.0)
        return surface;
    int from = base == 0xE000 ? shade_from.y : shade_from.x;
    int rel = (px - from) & 511;
    if (rel >= 416 && x < 160)
        rel -= 512;
    vec3 now = color(61).rgb;                       // (pulsing with the game's own colour)
    float heat = lava_heat(float(from + rel), float(row - 179));
    heat += 0.10 * (clamp((now.r + now.g + now.b) / 3.0, 0.45, 1.0) - 0.7) * smoothstep(0.3, 0.7, heat);
    vec3 ramp[7] = vec3[7](vec3(0.34, 0.06, 0.05), vec3(0.50, 0.10, 0.06), vec3(0.68, 0.18, 0.07), vec3(0.84, 0.30, 0.09),
                           vec3(0.95, 0.46, 0.13), vec3(1.0, 0.66, 0.22), vec3(1.0, 0.88, 0.50));
    vec3 c = ramp[clamp(int(heat * 7.0), 0, 6)];
    c *= clamp(color(58).rgb / vec3(0.714, 0.427, 0.286), 0.0, 1.5);    // (the palette's fades)
    return min(mix(surface, c, deep), vec3(1.0));
}
// Its light on `c`: a haze over it and a warm tint up to the roof, and on the rocks before it.
vec3 lava_lit(vec3 c, float y, int x, bool lake, bool front, bool thing)
{
    float at = float(x + lava_cam);
    float ext = smoothstep(1893.0 - 66.0, 1893.0 + 66.0, at) * (1.0 - smoothstep(2502.0 - 66.0, 2502.0 + 66.0, at)) * lava_light;
    if (ext <= 0.0)
        return c;
    float up = max(179.0 - y, 0.0), down = max(y - 179.0, 0.0);
    vec3 warm = vec3(1.0, 0.439, 0.157);
    float haze = y < 179.0 ? exp(-up / 30.0) * 0.44 : 0.44 * exp(-down / (lake ? 3.5 : 9.0));
    float tint = lake ? 0.0 : exp(-up * up / 7225.0 - down / 9.0);
    float rim = front && !lake && y >= 167.0 ? exp(-max(y - 204.0, 0.0) / 9.0) * 0.28 * (c.r + c.g + c.b) / 1.882 : 0.0;
    if (thing)                                      // (enemies and ships keep more of their own colours)
        haze *= 0.35, tint *= 0.5;
    c = c * (1.0 + tint * ext * vec3(1.0, 0.25, -0.25)) + warm * (haze + rim) * ext;
    return clamp(c, 0.0, 1.0);
}

vec3 path_color(int i) { return color(((i < 4 ? shade_path.x : shade_path.y) >> ((i & 3) * 8)) & 63).rgb; }

// `index`'s pixel as `t` has it, over `under`.
vec3 shaded(uvec4 t, int index, vec3 under, int second)
{
    if (t.a != 0u)
        return color(index).rgb * (1.0 - float(t.a) / 255.0);
    float at = float(t.g) / 255.0 * float(shade_steps);
    int i = min(int(at), shade_steps - 1);
    if (second >= 0 && index != 0)
        under = color(second).rgb;
    return mix(under, mix(path_color(i), path_color(i + 1), at - float(i)), float(t.b) / 255.0);
}
#endif

// The overlay colour (straight 0xAARRGGBB) at output texel ox, 0 if none (Vdp::overlay_at).
uint overlay_at(int ox, int rows, int shift, out bool priority)
{
    priority = false;
    int at_o = 250;                                 // (stepped along, as the sprites' at_s)
    for (int k = 0; k < rows; k++) {
        at_o += 3;
        int rel = ox - (int(L(at_o + 1)) + shift);
        if (rel < 0)
            continue;
        uint wp = L(at_o + 2);
        int x = rel / scale;
        if (x < int(wp & 0xFFFFu)) {
            uint at = L(at_o) + uint(x);
            uint c = texelFetch(overlay_px, ivec2(int(at & 1023u), int(at >> 10)), 0).r;
            if (c != 0u) {
                priority = (wp >> 16) != 0u;
                return c;
            }
        }
    }
    return 0u;
}

)"
// (Two strings: one is too long for the compiler.)
R"(void main()
{
    int ox = int(gl_FragCoord.x);
    line = int(gl_FragCoord.y);
#ifdef SOFTMAP
    int cloud = line / 224;                         // (the clouds' map is below the others')
    line -= cloud * 224;
#endif
    uint w0 = L(0), w1 = L(1), w2 = L(2), w3 = L(3);
    copy = int(L(91) >> 8);
    int r1 = int(w0 & 255u), r2 = int((w0 >> 8) & 255u), r3 = int((w0 >> 16) & 255u), r4 = int(w0 >> 24);
    int r7 = int(w1 & 255u), r11 = int((w1 >> 8) & 255u), r12 = int((w1 >> 16) & 255u), r16 = int(w1 >> 24);
    int r17 = int(w2 & 255u), r18 = int((w2 >> 8) & 255u), window_period = int((w2 >> 16) & 255u);
#ifdef LAYERED
    uint lay[8] = uint[8](0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u);
#endif
    if ((r1 & 0x40) == 0) {                         // display disabled
#ifdef LAYERED
        layered_out(lay, false, r1);
#elif defined(SKYMAP)
        sky_color = vec4(color(r7).rgb, 1.0);
        sky_cover = vec4(0.0);
#elif defined(SOFTMAP)
        frag = vec4(0.0);
#else
        frag = color(r7);
#endif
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
#ifdef LAYERED
    int sub_a = 0, sub_b = 0, sub_level = 0;        // (the layers are moved when they are shown)
#elif defined(EMISSIVE) || defined(SKYMAP) || defined(SOFTMAP)
    int sub_a = 0, sub_b = 0, sub_level = 0;
#else
    int sub_a = int(L(88)), sub_b = int(L(89)), sub_level = int(L(90));
#endif
    int x = floor_div(ox, scale) - view_left;
    int xa = floor_div(ox - sub_a, scale) - view_left;
    int xb = floor_div(ox - sub_b, scale) - view_left;
    int count = int(L(91) & 255u);
    // (Stepped along the sprite list, two words each: Mali's compiler merges a sprite's two reads
    // into one when they are written as 92 + 2 * i and 93 + 2 * i.)
    int at_s = 90;
#ifdef SOFTMAP
    // The soft sprites alone, the front one first.
    frag = vec4(0.0);
    for (int i = 0; i < count; i++) {
        at_s += 2;
        uint e = L(at_s);
        int cells_w = int((e >> 24) & 3u) + 1, cells_h = int((e >> 26) & 3u) + 1;
        int sx = int(L(at_s + 1)), cx = ox - ((sx << 16) >> 16) - view_left;
        if ((e >> 30) != 1u || ((sx >> 16) & 1) != cloud || cx < 0 || cx >= cells_w * 8)
            continue;
        int attr = int(e & 0xFFFFu), row = int((e >> 16) & 31u);
        int col = (attr & 0x0800) != 0 ? cells_w * 8 - 1 - cx : cx;
        int tile = (attr & 0x7FF) + (col >> 3) * cells_h + (row >> 3);
        int pair = vb(tile * 32 + (row & 7) * 4 + ((col & 7) >> 1));
        int pixel = (col & 1) != 0 ? pair & 15 : pair >> 4;
        if (pixel == 0)
            continue;
        frag = vec4(color(((attr >> 9) & 0x30) | pixel).rgb, 1.0);
        break;
    }
    return;
#endif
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
#ifdef LAYERED
            lay[6] = L(24 + (a & 63));
            layered_out(lay, window_line, r1);
#elif !defined(SKYMAP)
            frag = color(a);
#endif
            return;
        }
    } else
        a = plane_pixel(base_a, xa - hs_a, line + vs_a, plane_w, plane_h, pri_a);

    // (The sky is blended out above the HUD only; there the clouds' sprites are part of it.)
    bool sky_here = sky_on != 0 && !window_line && !in_window;
    float cloud_sprite = 0.0;
    int s = 0, s_kind = 0;
    bool pri_s = false;
    // (The soft sprites are left out here, above the HUD, and laid over below: a sprite in front
    // of them stays so, one behind them shows through.)
    bool soft_here = soft_on != 0 && !window_line && !in_window, soft_met = false, cloud_met = false;
    int lit_pri = soft_pri.x, lit_kind = soft_kind.x;   // (the priority and kind of the front one here)
    vec4 own = vec4(0.0);                           // (own_tex's pictures here, their colour times cover)
    for (int i = 0; i < count; i++) {
        at_s += 2;
        uint e = L(at_s);
        int cells_w = int((e >> 24) & 3u) + 1, cells_h = int((e >> 26) & 3u) + 1;
        int kind = int((e >> 28) & 3u);
        bool helix = (e >> 30) == 2u;
        int sx = int(L(at_s + 1)), power = (sx >> 16) & 15, ship_row = (sx >> 20) & 63;
        bool ship = helix && power >= 8, blended = (e & 0x40000000u) != 0u;
        if (helix || blended)
            sx = (sx << 16) >> 16;
        if (helix) {
            if (power >= 3 && (power == 7) == (helix_phase >= 0))
                continue;
        }
        int first = (sx + view_left) * scale + (kind == 0 ? sub_a : kind == 1 ? sub_level : 0);
        if (soft_here && blended) {
            bool met = ox >= first - 5 * scale && ox < first + (cells_w * 8 + 5) * scale;
            if ((power & 1) != 0)
                cloud_met = cloud_met || met;
            else
                soft_met = soft_met || met;
            continue;
        }
        if (ox < first || (e >> 30) == 3u)
            continue;
        int cx = (ox - first) / scale;
        if (cx >= (ship ? SHIP_W : cells_w * 8))
            continue;
        int attr = int(e & 0xFFFFu), row = int((e >> 16) & 31u);
        int col = (attr & 0x0800) != 0 ? cells_w * 8 - 1 - cx : cx;
        if (helix && power != 7 && power >= 3) {
            vec4 p = texelFetch(own_tex, ship ? ivec2(cx, 64 + (power - 8) * SHIP_H + ship_row) : ivec2(col, (power - 3) * 16 + row), 0);
#ifdef SOFT_SPRITES
            if (p != vec4(0.0) && own == vec4(0.0))
                lit_pri = (attr & 0x8000) != 0 ? 1 : 0, lit_kind = kind;
            own += p * (1.0 - own.a);
            continue;
#else
            if (p.a < 0.5)
                continue;
            s = ((attr >> 9) & 0x30) | 1;
            pri_s = (attr & 0x8000) != 0;
            s_kind = kind;
            break;
#endif
        }
        int tile = (attr & 0x7FF) + (col >> 3) * cells_h + (row >> 3);
        int pair = vb(tile * 32 + (row & 7) * 4 + ((col & 7) >> 1));
        int pixel = (col & 1) != 0 ? pair & 15 : pair >> 4;
        if (helix && power < 3 && helix_phase >= 0)              // (colours 1, 4 and 4 + 64)
            pixel = int(texelFetch(helix_tex, ivec2(col, (power * 8 + helix_phase) * 16 + row), 0).r);
        if (pixel == 0)
            continue;
        if (sky_here && (((attr >> 9) & 0x30) | pixel) == 55) {
            cloud_sprite = 1.0;
            continue;
        }
#ifdef SKYMAP
        continue;
#endif
        s = ((attr >> 9) & 0x30) | pixel;
        pri_s = (attr & 0x8000) != 0;
        s_kind = kind;
        break;
    }
)"
// (in two: MSVC limits a string's length)
R"(#ifdef SKYMAP
    if (sky_stars != 0) {
        // The stars, for their glow: bright pixels with nothing round them. Each twinkles slowly, in
        // its own time.
        int st = a != 0 && a != 60 ? a : b != 0 && b != 60 ? b : 0;
        bool on_a = st != 0 && st == a;
        vec3 light = color(st != 0 ? st : r7).rgb;
        float lum = (light.r + light.g + light.b) / 3.0;
        if (st == 0 || lum < 0.08 || window_line || in_window)
            lum = 0.0;
        for (int i = 0; i < 8 && lum > 0.0; i++) {
            ivec2 d = i < 4 ? ivec2((i & 1) * 8 - 4, (i >> 1) * 8 - 4) : i < 6 ? ivec2((i & 1) * 10 - 5, 0) : ivec2(0, (i & 1) * 10 - 5);
            bool pr;
            uint sa = strip_at(xa + d.x), sb = strip_at(xb + d.x);
            int na = d.y == 0 && (sa & 0x80000000u) != 0u ? int(sa & 127u) : plane_pixel(base_a, xa + d.x - hs_a, line + d.y + vs_a, plane_w, plane_h, pr);
            int nb = d.y == 0 && (sb & 0x40000000u) != 0u ? int((sb >> 16) & 127u) : plane_pixel(base_b, xb + d.x - hs_b, line + d.y + vs_b, plane_w, plane_h, pr);
            int n = na != 0 && na != 60 ? na : !on_a && nb != 60 ? nb : 0;
            if (n != 0 && dot(color(n).rgb, vec3(1.0)) > 0.24)
                lum = 0.0;
        }
        // (They rise behind the mother ship: gone by its edge, not all at once.)
        for (int d = 6; d < 16 && lum > 0.0; d++) {
            bool pr;
            int n = plane_pixel(base_a, xa - hs_a, line - d + vs_a, plane_w, plane_h, pr);
            if (n != 0 && n != 60 && line >= d && dot(color(n).rgb, vec3(1.0)) > 0.24) {
                lum *= float(d - 5) / 11.0;
                break;
            }
        }
        ivec2 at = on_a ? ivec2(xa - hs_a, line + vs_a) : ivec2(xb - hs_b, line + vs_b);
        float ph = float((at.x >> 3) * 7 + (at.y >> 3) * 13 & 3) / 4.0;
        lum *= 0.65 + 0.35 * sin(6.2832 * (sky_time / 80.0 + ph));
        sky_color = vec4(lum > 0.0 ? light * lum : vec3(0.0), 1.0);
        sky_cover = vec4(cloud_sprite, on_a ? lum * lum : 0.0, a == 60 || b == 60 ? 1.0 : 0.0, on_a ? 0.0 : lum * lum);
        return;
    }
    sky_color = vec4(color(sky_stars != 0 || b == 0 ? r7 : b).rgb, 1.0);
    sky_cover = vec4(cloud_sprite, sky_cloud_a != 0 && a == 55 ? 1.0 : 0.0,
                     sky_stars != 0 && (a == 60 || b == 60) ? 1.0 : 0.0, 1.0);
    return;
#else
#ifdef SOFT_SPRITES
    vec4 soft = vec4(0.0);                          // (its colour times its cover, and the cover)
    if (soft_here && (s == 0 || soft_met)) {
        float at = (float(ox) + 0.5 - float(soft_kind.x == 0 ? sub_a : soft_kind.x == 1 ? sub_level : 0)) / float(scale);
        soft = texture(soft_tex, vec2(at / soft_size, (float(line) + 0.5) / 448.0));
        if (soft.a < 0.004)
            soft = vec4(0.0);
    }
    if (soft_here && soft_on == 2 && (s == 0 || cloud_met)
        && (soft_pri.y != 0 || !((a != 0 && pri_a) || (b != 0 && pri_b)))) {
        // Clouds: behind the others, which hide them where a plane doesn't hide those.
        float at = (float(ox) + 0.5 - float(soft_kind.y == 0 ? sub_a : soft_kind.y == 1 ? sub_level : 0)) / float(scale);
        vec4 c = texture(soft_tex, vec2(at / soft_size, (float(line) + 224.5) / 448.0));
        if (c.a >= 0.004) {
            if (soft_pri.x == 0 && ((a != 0 && pri_a) || (b != 0 && pri_b)))
                soft = vec4(0.0);
            if (soft == vec4(0.0) && own == vec4(0.0))
                lit_pri = soft_pri.y, lit_kind = soft_kind.y;
            soft += c * (1.0 - soft.a);
        }
    }
    soft = own + soft * (1.0 - own.a);
    bool lit = soft != vec4(0.0);                   // (a glow has colour alone, no cover)
#endif
)"
R"(#ifdef SOFT_SPRITES
    // A still background: the planes' colours here with it (plane A's may be see-through).
    uvec4 ta = uvec4(0u), tb = uvec4(0u);
    int second_a = -1, second_b = -1;
    if (shade_on != 0 && !window_line && !in_window) {
        second_a = base_a == 0xE000 ? shade_second.y : shade_second.x;
        second_b = base_b == 0xE000 ? shade_second.y : shade_second.x;
        ta = shade_at(base_a, xa - hs_a, line + vs_a, x, a);
        tb = shade_at(base_b, xb - hs_b, line + vs_b, x, b);
        if (shade_lava != 0 && tb.r != 0u && ((line + vs_a) & 511) < 204)
            ta = uvec4(0u), a = a >= 58 && a <= 62 ? 0 : a;     // (the first map's lone row up there: the second's lava)
    }
    // The far creatures: in the sky where neither plane has a pixel, on the towers over plane B's.
    vec4 far = vec4(0.0);
    if (far_on != 0 && !window_line && !in_window && !(b != 0 && pri_b)) {
        if ((b == 0 || tb.r != 0u) && ((line + vs_a) & 511) < 508 && x >= -96 && x < 416)
            far = texelFetch(far_tex, ivec2(x + 96, line), 0) * (tb.r != 0u ? 1.0 - smoothstep(0.05, 0.45, float(tb.g) / 255.0) : 1.0);
        vec4 t = texelFetch(far_tex, ivec2((xb - hs_b) & 511, 224 + ((line + vs_b) & 511)), 0);
        far = far * (1.0 - t.a) + t;
    }
    bool shade_here = ta.r != 0u || tb.r != 0u || far.a > 0.0;
    vec3 shade_b = vec3(0.0), shade_top = vec3(0.0);    // (plane B's here; the planes' together)
    if (shade_here) {
        shade_b = tb.r == 0u ? color(b != 0 ? b : r7).rgb
                : shade_lava != 0 ? lava_color(tb, base_b, xb - hs_b, line + vs_b, x, (float(ox - sub_b) + 0.5) / float(scale) - float(xb + view_left))
                : shaded(tb, b, color(r7).rgb, second_b);
        shade_b = shade_b * (1.0 - far.a) + far.rgb;
        bool a_top = a != 0 ? pri_a || !(b != 0 && pri_b) : !(b != 0 && pri_b);
        shade_top = !a_top ? shade_b
                  // (the lake's front rows are the near map's, which scrolls faster: drawn by the far
                  // one's place all the same, so the lava is one surface)
                  : ta.r != 0u && shade_lava != 0 ? lava_color(ta, base_b, xb - hs_b, line + vs_b, x, 0.5)
                  : ta.r != 0u ? shaded(ta, a, shade_b, second_a) : a != 0 ? color(a).rgb : shade_b;
    }
    bool lava_here = shade_lava != 0 && lava_light > 0.0 && !window_line && !in_window;
    float lava_y = float((line + vs_b) & 511);
    // A sprite behind plane A's clouds shows through them by their cover, not through their dots.
    bool veils = shade_veil != 0 && ta.r != 0u && ta.a == 0u && pri_a && !(b != 0 && pri_b);
    bool veiled = veils && s != 0 && !pri_s;
    vec3 veil = vec3(0.0);
    if (veiled) {
        uint q = sprite_color(s);
        veil = shaded(ta, a, vec3(uvec3(q >> 16, q >> 8, q) & 255u) / 255.0, -1);
    }
#endif
#ifndef EMISSIVE
    if (sky_here) {
        // The sky, the sprites' clouds over it, then what isn't sky as it is, then plane A's clouds.
        float gx = (float(ox) + 0.5) / float(scale), v = (float(line) + 0.5) / 224.0;
        float per = 1.0 / float(scale);
        vec3 cloud = color(55).rgb;
        vec3 base = texture(sky_tex, vec2((gx - float(sub_b) * per) / sky_size, v)).rgb;
        base = mix(base, cloud, texture(sky_cov, vec2(gx / sky_size, v)).r);
        vec3 star = vec3(0.0);
        if (sky_stars != 0) {                       // (the stars' cores of light: bluer left, warmer right)
            float tx = gx / sky_size;
            vec3 tint = vec3(0.667 + 0.333 * tx, 0.745 + 0.157 * (1.0 - abs(tx - 0.5) * 2.0), 1.0 - 0.353 * tx);
            float core = texture(sky_cov, vec2((gx - float(sub_a) * per) / sky_size, v)).g
                       + texture(sky_cov, vec2((gx - float(sub_b) * per) / sky_size, v)).a;
            star = min(tint * core, vec3(1.0));
            base = 1.0 - (1.0 - base) * (1.0 - star);
        }
        float front = sky_cloud_a != 0 ? texture(sky_cov, vec2((gx - float(sub_a) * per) / sky_size, v)).g : 0.0;
        if ((sky_cloud_a != 0 && a == 55) || (sky_stars != 0 && a == 60))
            a = 0;
        if (a == 50) {                              // (the mother ship's dithered shadow: black dots)
            bool pr;
            uint sl = strip_at(xa - 1), sr = strip_at(xa + 1);
            int al = (sl & 0x80000000u) != 0u ? int(sl & 127u) : plane_pixel(base_a, xa - 1 - hs_a, line + vs_a, plane_w, plane_h, pr);
            int ar = (sr & 0x80000000u) != 0u ? int(sr & 127u) : plane_pixel(base_a, xa + 1 - hs_a, line + vs_a, plane_w, plane_h, pr);
            if (al == 0 && ar == 0)
                a = 0;
        }
        if (sky_stars != 0 ? b == 60 : b == 50 || b >= 57)
            b = 0;
        int top = s != 0 && pri_s ? s : a != 0 && pri_a ? a : b != 0 && pri_b ? b : s != 0 ? s : a != 0 ? a : b;
        vec3 c = top != 0 ? color(top).rgb : base;
        if (top != 0 && top != s)                   // (the stars themselves are in it)
            c = 1.0 - (1.0 - c) * (1.0 - star);
        int rows_sky = int(w2 >> 24);
        bool over_top = false;
        vec4 oc = vec4(0.0);
        if (rows_sky > 0 && s == 0) {               // (Smooth Animations' picture, blended over them)
#ifdef LAYERED
            int moved = view_left * scale;
#else
            int moved = view_left * scale + sub_a;
#endif
            oc = unpack(overlay_at(ox, rows_sky, moved, over_top));
            if (!over_top && ((a != 0 && pri_a) || (b != 0 && pri_b)))
                oc.a = 0.0;
            c = mix(c, oc.rgb, oc.a);
        }
#ifdef SOFT_SPRITES
        if (lit_pri == 0 && ((a != 0 && pri_a) || (b != 0 && pri_b)))
            soft = vec4(0.0), lit = false;
        c = min(c * (1.0 - soft.a) + soft.rgb, vec3(1.0));
#endif
        bool veiled = front > 0.004 && !(s != 0 && pri_s);
        if (veiled)
            c = mix(c, cloud, front);
#ifdef LAYERED
        uvec3 q = uvec3(base * 255.0 + 0.5);
        lay[0] = 0xFF000000u | q.r << 16 | q.g << 8 | q.b;
        if (b != 0) lay[pri_b ? 3 : 0] = L(24 + (b & 63));
        if (a != 0) lay[pri_a ? 4 : 1] = L(24 + (a & 63));
        if (s != 0 && s_kind == 2) lay[pri_s ? 5 : 7] = sprite_color(s);
        else if (s != 0) lay[pri_s ? 6 : 2] = sprite_color(s);
        q = uvec3(c * 255.0 + 0.5);
        uint mixed = 0xFF000000u | q.r << 16 | q.g << 8 | q.b;
        if (veiled) lay[4] = mixed;
        else if (lit) lay[lit_kind == 2 ? (lit_pri != 0 ? 5 : 7) : lit_pri != 0 ? 6 : 2] = mixed;
        else if (oc.a > 0.0) lay[over_top ? 6 : 2] = mixed;
        layered_out(lay, window_line, r1);
#else
        frag = vec4(c, 1.0);
#endif
        return;
    }
#endif
#ifdef SOFT_SPRITES
    if (lit_pri == 0 && ((a != 0 && pri_a) || (b != 0 && pri_b)))
        soft = vec4(0.0), lit = false;
#endif
#ifdef LAYERED
    // render_pixels' layers: the planes by priority, the sprites into the screen's (kind 2) or
    // the level's layers, and a see-through overlay pixel laid over what lies beneath it here.
    if (b != 0) lay[pri_b ? 3 : 0] = L(24 + (b & 63));
    if (a != 0) lay[pri_a ? 4 : 1] = L(24 + (a & 63));
    if (shade_here) {
        uvec3 q = uvec3(shade_b * 255.0 + 0.5);
        if (tb.r != 0u || far.a > 0.0) lay[pri_b && b != 0 ? 3 : 0] = 0xFF000000u | q.r << 16 | q.g << 8 | q.b;
        q = uvec3(shade_top * 255.0 + 0.5);
        if (shade_lava != 0 && ta.r != 0u && a != 0 && !pri_a && !(b != 0 && pri_b)) {   // (the lake: all of it moves with plane B)
            lay[0] = 0xFF000000u | q.r << 16 | q.g << 8 | q.b;
            lay[1] = 0u;
        }
        else if (ta.r != 0u && !(b != 0 && pri_b && (a == 0 || !pri_a))) lay[pri_a && a != 0 ? 4 : 1] = 0xFF000000u | q.r << 16 | q.g << 8 | q.b;
    }
    int rows_here = int(w2 >> 24);
    if (s != 0 && s_kind == 2) lay[pri_s ? 5 : 7] = sprite_color(s);
    else if (s != 0) lay[pri_s ? 6 : 2] = sprite_color(s);
    else if (rows_here > 0) {
        bool op;
        uint over = overlay_at(ox, rows_here, view_left * scale, op);
        int alpha = int(over >> 24);
        if (alpha != 0) {
            int under = op ? (a != 0 && pri_a ? a : b != 0 && pri_b ? b : a != 0 ? a : b)
                           : (a != 0 && !pri_a ? a : b != 0 && !pri_b ? b : 0);
            uint u = L(24 + (under != 0 ? under & 63 : r7 & 63));
            if (shade_here) {
                uvec3 q = uvec3(shade_top * 255.0 + 0.5);
                u = q.r << 16 | q.g << 8 | q.b;
            }
            uvec3 uu = uvec3((u >> 16) & 255u, (u >> 8) & 255u, u & 255u);
            uvec3 o = uvec3((over >> 16) & 255u, (over >> 8) & 255u, over & 255u);
            uvec3 m = (uu * uint(255 - alpha) + o * uint(alpha) + 127u) / 255u;
            lay[op ? 6 : 2] = 0xFF000000u | m.r << 16 | m.g << 8 | m.b;
            if (veils && !op) {
                veiled = true;
                veil = shaded(ta, a, mix(shade_b, vec3(o) / 255.0, float(alpha) / 255.0), -1);
            }
        }
    }
    if (veiled) {                                   // (a sprite behind see-through clouds)
        uvec3 q = uvec3(veil * 255.0 + 0.5);
        lay[4] = 0xFF000000u | q.r << 16 | q.g << 8 | q.b;
    }
    if (lava_here) {
        if (lay[0] == 0u)
            lay[0] = L(24 + (r7 & 63));
        for (int i = 0; i < 8; i++)
            if (lay[i] != 0u) {
                bool plane_a = i == 1 || i == 4;
                uvec3 q = uvec3(lava_lit(unpack(lay[i]).rgb, lava_y, x, plane_a ? ta.r != 0u : i == 0 && (tb.r != 0u || ta.r != 0u), plane_a, i != 0 && !plane_a) * 255.0 + 0.5);
                lay[i] = 0xFF000000u | q.r << 16 | q.g << 8 | q.b;
            }
    }
    if (lit) {                                      // (a soft sprite, over what shows here)
        uint under = lay[0] != 0u ? lay[0] : L(24 + (r7 & 63));
        int order[7] = int[7](1, 2, 7, 3, 4, 5, 6);     // (back to front, as layered_out)
        for (int i = 0; i < 7; i++)
            if (lay[order[i]] != 0u)
                under = lay[order[i]];
        uvec3 m = uvec3(min(unpack(under).rgb * (1.0 - soft.a) + soft.rgb, vec3(1.0)) * 255.0 + 0.5);
        lay[lit_kind == 2 ? (lit_pri != 0 ? 5 : 7) : lit_pri != 0 ? 6 : 2] = 0xFF000000u | m.r << 16 | m.g << 8 | m.b;
    }
    layered_out(lay, window_line, r1);
    return;
#else

#ifdef EMISSIVE
    frag = vec4(0.0);
    bool top_a = !(s != 0 && pri_s) && ((a != 0 && pri_a) || (!(b != 0 && pri_b) && s == 0 && a != 0));
    int lx = xa - hs_a, ly = line + vs_a;           // (in the plane: where its points stay as it scrolls)
    int level = x + emis_cam;                       // (in the level)
    if (!top_a || in_window || window_line || level < emis_lo || level > emis_hi)
        return;
    float fade = smoothstep(float(emis_lo), float(emis_lo + 24), float(level))
               * (1.0 - smoothstep(float(emis_hi - 24), float(emis_hi), float(level)));
    int ci = a & 63;
    uint bits = uint(ci < 32 ? emis_mask0 : emis_mask1);
    if (((bits >> uint(ci & 31)) & 1u) != 0u) {
        frag = vec4(color(a).rgb * emis_gain * fade, 0.0);
        return;
    }
    if (ci != emis_spark)
        return;
    // A point: at most one neighbour of the same colour.
    bool pr;
    int near = 0;
    near += (plane_pixel(base_a, lx - 1, ly, plane_w, plane_h, pr) & 63) == ci ? 1 : 0;
    near += (plane_pixel(base_a, lx + 1, ly, plane_w, plane_h, pr) & 63) == ci ? 1 : 0;
    near += (plane_pixel(base_a, lx, ly - 1, plane_w, plane_h, pr) & 63) == ci ? 1 : 0;
    near += (plane_pixel(base_a, lx, ly + 1, plane_w, plane_h, pr) & 63) == ci ? 1 : 0;
    if (near > 1)
        return;
    float h1 = fract(sin(float(lx) * 12.9898 + float(ly) * 78.233) * 43758.5453);
    float h2 = fract(sin(float(ly) * 39.346 + float(lx) * 11.135) * 24634.6345);
    if (h1 < 0.4)
        return;
    float phase = fract(emis_time / (80.0 + 120.0 * h2) + h1 * 7.0);
    float glint = max(0.0, 1.0 - abs(phase - 0.5) * 9.0);
    frag = vec4(0.0, 0.0, 0.0, glint * glint * fade);
    return;
#endif
    int pixel;
    if (s != 0 && pri_s) pixel = s;
    else if (a != 0 && pri_a) pixel = a;
    else if (b != 0 && pri_b) pixel = b;
    else if (s != 0) pixel = s;
    else if (a != 0) pixel = a;
    else if (b != 0) pixel = b;
    else pixel = r7;
    // An overlay, behind the other sprites, blended in as render_pixels does (in whole numbers).
    int overlay_rows = int(w2 >> 24);
    if (overlay_rows > 0 && s == 0) {
        bool over_priority;
        uint over = overlay_at(ox, overlay_rows, view_left * scale + sub_a, over_priority);
        int alpha = int(over >> 24);
#ifdef SOFT_SPRITES
        if (alpha != 0 && !over_priority && veils) {
            uvec3 o = uvec3(over >> 16, over >> 8, over) & 255u;
            frag = vec4(shaded(ta, a, mix(shade_b, vec3(o) / 255.0, float(alpha) / 255.0), -1), 1.0);
            frag.rgb = frag.rgb * (1.0 - soft.a) + soft.rgb;
            return;
        }
#endif
        if (alpha != 0 && (over_priority || !((a != 0 && pri_a) || (b != 0 && pri_b)))) {
            uint under = L(24 + (pixel & 63));
#ifdef SOFT_SPRITES
            if (shade_here) {
                uvec3 q = uvec3(shade_top * 255.0 + 0.5);
                under = q.r << 16 | q.g << 8 | q.b;
            }
#endif
            uvec3 u = uvec3((under >> 16) & 255u, (under >> 8) & 255u, under & 255u);
            uvec3 o = uvec3((over >> 16) & 255u, (over >> 8) & 255u, over & 255u);
            uvec3 m = (u * uint(255 - alpha) + o * uint(alpha) + 127u) / 255u;
            frag = vec4(vec3(m) / 255.0, 1.0);
#ifdef SOFT_SPRITES
            if (lava_here)
                frag.rgb = lava_lit(frag.rgb, lava_y, x, false, false, true);
            frag.rgb = frag.rgb * (1.0 - soft.a) + soft.rgb;
#endif
            return;
        }
    }
    frag = color(pixel);
#ifdef SOFT_SPRITES
    if (shade_here && (s == 0 || (!pri_s && ((a != 0 && pri_a) || (b != 0 && pri_b)))))
        frag.rgb = shade_top;
    if (veiled)
        frag.rgb = veil;
    if (lava_here)
        frag.rgb = lava_lit(frag.rgb, lava_y, x, s == 0 && (ta.r != 0u || (a == 0 && tb.r != 0u)), s == 0 && a != 0, s != 0);
    if (lit)
        frag.rgb = frag.rgb * (1.0 - soft.a) + soft.rgb;
#endif
#endif
#endif
}
)";

// The soft sprites' blur, at game pixels, across (pass 0) then down (1): just wide enough to make
// their dots one see-through colour. Then filled out a little: the dots thin out as it fades.
const char* kSoftBlurFragment = R"(
uniform sampler2D map;
uniform ivec2 size;             // (its game pixels across; the last line above the HUD)
uniform int pass;
out vec4 frag;
void main()
{
    ivec2 o = ivec2(gl_FragCoord.xy), d = pass == 0 ? ivec2(1, 0) : ivec2(0, 1);
    int top = o.y >= 224 ? 224 : 0;                 // (the clouds' map)
    vec4 c = vec4(0.0);
    float total = 0.0;
    for (int k = -5; k <= 5; k++) {
        float w = exp(-float(k * k) / (2.0 * 1.6 * 1.6));
        c += texelFetch(map, clamp(o + d * k, ivec2(0, top), ivec2(size.x - 1, top + size.y - 1)), 0) * w;
        total += w;
    }
    c /= total;
    if (pass == 1 && c.a > 0.0)
        c *= (1.0 - pow(1.0 - min(c.a, 1.0), top != 0 ? 2.0 : 1.35)) / c.a;
    frag = c;
}
)";

// The sky's blur (lights::Sky), at game pixels. Pass 0 across, pass 1 down: the sky's colours
// (its dithered steps are some 24 lines high, so wide down), the clouds' cover (a little, and
// filled out: their dots are about four fifths of their middles) and the dust's (wide, a haze).
// Pass 1 adds the dust and the aurora to the sky: curtains of light over wavering lines, with
// rays that shimmer, green below to violet above, with a little red.
const char* kSkyBlurFragment = R"(
uniform sampler2D colors, covers;
uniform vec2 size;
uniform int pass;
uniform int stars;              // the starfield: `colors` holds the stars, covers' green and alpha their cores
uniform vec3 space;             // (the colour behind them)
uniform int bottom;             // the last line above the HUD
uniform float left, aurora, shift, time;
uniform vec3 dust;
layout(location = 0) out vec4 sky_color;
layout(location = 1) out vec4 sky_cover;
float hash(float n) { return fract(sin(n) * 43758.5453); }
float noise(float x) { float i = floor(x), f = fract(x); return mix(hash(i), hash(i + 1.0), f * f * (3.0 - 2.0 * f)); }
vec3 curtain(vec2 p, float n, float y0, float tall, float t)
{
    float x = p.x + 17.0 * sin(p.y * 0.021 + n * 2.0 + t * 0.0031);     // (leaning a little)
    float edge = y0 + 20.0 * sin(x * 0.0125 + n * 1.9 + t * 0.0040) + 9.0 * sin(x * 0.031 - n - t * 0.0063);
    float h = edge - p.y;                                               // above its lower edge
    float rays = 0.45 + 0.35 * noise(x * 0.11 + n * 31.0 + t * 0.010) + 0.35 * noise(x * 0.31 + n * 57.0 - t * 0.017);
    float along = smoothstep(0.22, 0.75, noise(x * 0.0095 + n * 13.0 + t * 0.0016));
    float k = smoothstep(-9.0, 5.0, h) * exp(-max(h, 0.0) / (tall * (0.6 + 0.6 * rays))) * rays * along;
    vec3 c = mix(vec3(0.10, 0.95, 0.50), vec3(0.42, 0.20, 0.90), smoothstep(4.0, tall * 1.5, h));
    // A little red: the tops of the rays crimson, and here and there a rose lower edge.
    float red = smoothstep(0.35, 0.75, noise(x * 0.013 + n * 23.0 - t * 0.0021));
    c = mix(c, vec3(1.05, 0.12, 0.26), red * 0.75 * smoothstep(tall * 0.55, tall * 1.7, h));
    c = mix(c, vec3(1.00, 0.28, 0.42), (1.0 - red) * 0.55 * (1.0 - smoothstep(-6.0, 9.0, h)));
    return c * k;
}
void main()
{
    ivec2 o = ivec2(gl_FragCoord.xy), most = ivec2(int(size.x) - 1, bottom);
    ivec2 d = pass == 0 ? ivec2(1, 0) : ivec2(0, 1);
    float wide = pass == 0 ? 3.0 : 7.0;
    if (stars != 0)
        wide = 3.5;
    vec3 c = vec3(0.0), m = vec3(0.0), wm = vec3(0.0);
    float wc = 0.0;
    vec2 core = vec2(0.0);
    vec3 sigma = pass == 0 ? vec3(2.6, 2.6, 6.0) : vec3(1.3, 1.3, 6.0);
    for (int k = -16; k <= 16; k++) {
        ivec2 at = clamp(o + d * k, ivec2(0), most);
        float f = float(k * k), w = exp(-f / (2.0 * wide * wide));
        vec3 w3 = exp(-vec3(f) / (2.0 * sigma * sigma));
        c += texelFetch(colors, at, 0).rgb * w;
        wc += w;
        vec4 cv = texelFetch(covers, at, 0);
        m += cv.rgb * w3;
        core += cv.ga * exp(-f / 2.42) * 0.3627;
        wm += w3;
    }
    c /= wc;
    m /= wm;
    if (stars != 0) {                               // (scaled up in two steps: 8 bits hold little of so thin a light)
        c *= pass == 0 ? 6.0 : 2.7;
        core *= pass == 0 ? 2.65 : 2.0;
        m.g = core.x;
    }
    if (pass == 0) {
        sky_color = vec4(c, 1.0);
        sky_cover = vec4(m, stars != 0 ? core.y : 1.0);
        return;
    }
    if (stars != 0) {
        float tx = gl_FragCoord.x / size.x;
        c = space + c * vec3(0.667 + 0.333 * tx, 0.745 + 0.157 * (1.0 - abs(tx - 0.5) * 2.0), 1.0 - 0.353 * tx);
    }
    c += dust * min(m.b * 2.2, 0.6);
    if (aurora > 0.0) {
        vec2 p = vec2(gl_FragCoord.x - left, gl_FragCoord.y + shift);
        vec3 a = curtain(p, 1.0, 120.0, 46.0, time) * 0.55 + curtain(p, 2.0, 165.0, 60.0, time)
               + curtain(p, 3.0, 205.0, 52.0, time) * 0.7;
        a = (1.0 - exp(-a * 0.54)) * aurora;
        c = 1.0 - (1.0 - c) * (1.0 - a);
    }
    sky_color = vec4(c, 1.0);
    sky_cover = vec4(min(m.r * 1.25, 1.0), stars != 0 ? m.g : min(m.g * 1.25, 1.0), m.b, stars != 0 ? core.y : 1.0);
}
)";

// Lighting (lights.h). Each light is an instance: a box round its segment (a round light's two
// ends are one point), in game pixels (row 0 is line 0, as the picture); the light buffer has
// kLightRes pixels to each, so small sparks move by fractions of a pixel.
const char* kLightVertex = R"(
layout(location = 0) in vec4 seg;       // x0, y0, x1, y1
layout(location = 1) in vec4 rad_col;   // radius, r, g, b
layout(location = 2) in vec4 more;      // the light it gives the dark, time, shape (0 round, 1 sheath, 2-3 a Bioship's own), and its underside's farthest reach
uniform vec2 size;                      // the light buffer's size in game pixels
out vec2 p;
flat out vec4 v_seg;
flat out vec4 v_rc;
flat out vec4 v_more;
void main()
{
    const vec2 corners[6] = vec2[6](vec2(0, 0), vec2(1, 0), vec2(1, 1), vec2(0, 0), vec2(1, 1), vec2(0, 1));
    float r = rad_col.x * (more.z > 1.5 ? 2.2 : more.z > 0.5 ? 1.6 : 1.0);
    vec2 lo = min(seg.xy, seg.zw) - r, hi = max(seg.xy, seg.zw) + r;
    p = mix(lo, hi, corners[gl_VertexID]);
    v_seg = seg;
    v_rc = rad_col;
    v_more = more;
    gl_Position = vec4(p / size * 2.0 - 1.0, 0.0, 1.0);
}
)";

// A soft halo to the radius and a hot core in its colour (the glow), and a wide soft sphere in
// alpha (the light it gives the dark); added together (blend one, one), at half so that 8 bits
// leave room for lights that overlap (the composite doubles it again). The sheath: a bow of
// light round the nose and streaks trailing back, flickering; a Bioship's own follows its
// underside (ships::underside), a little way off it and softly.
const char* kLightFragment = R"(
in vec2 p;
flat in vec4 v_seg;
flat in vec4 v_rc;
flat in vec4 v_more;
out vec4 frag;
uniform vec4 under[20];                 // two ships' undersides (40 places each), and:
uniform vec4 hull[2];                   // the ship's origin, its nose and tail (across)
float reach(int ship, float across)
{
    float i = clamp(across / 2.0 + 19.5, 0.0, 38.999);
    int k = int(i), a = ship * 40 + k, b = a + 1;
    return mix(under[a >> 2][a & 3], under[b >> 2][b & 3], i - float(k));
}
float hash(float n) { return fract(sin(n) * 43758.5453); }
float noise(float x) { float i = floor(x), f = fract(x); return mix(hash(i), hash(i + 1.0), f * f * (3.0 - 2.0 * f)); }
void main()
{
    float r = v_rc.x;
    if (v_more.z > 0.5) {                               // the sheath
        vec2 nose = v_seg.zw;
        float len = length(v_seg.zw - v_seg.xy);
        vec2 f = (v_seg.zw - v_seg.xy) / max(len, 1e-3), n = vec2(-f.y, f.x);
        vec2 q = vec2(dot(p - nose, f), dot(p - nose, n)) / r;   // forward, across; in radii
        float t = v_more.y;
        if (v_more.z > 1.5) {
            int ship = v_more.z > 2.5 ? 1 : 0;
            vec4 h = hull[ship];
            float along = dot(p - h.xy, f), across = dot(p - h.xy, n) * (f.x < 0.0 ? -1.0 : 1.0);
            float at = reach(ship, across), slope = (reach(ship, across + 2.0) - reach(ship, across - 2.0)) / 4.0;
            // The shell: along the hull, 3 pixels off, brightest where it meets the air squarely.
            float d = (along - at - 3.0) / sqrt(1.0 + slope * slope);
            float past = max(max(h.z - across, across - h.w), 0.0);
            float square = 1.0 / (1.0 + 0.22 * slope * slope), first = exp(-max(v_more.w - at, 0.0) / 9.0);
            float shell = exp(-d * d / (d < 0.0 ? 30.0 : 24.0)) * square * exp(-past * past / 130.0) * (0.62 + 0.48 * first);
            float halo = exp(-d * d / 150.0) * square * exp(-past * past / 130.0);
            // The streaks: back from the hull's own nose and tail, fainter between.
            float half_w = max((h.w - h.z) * 0.5, 6.0), qy = (across - (h.w + h.z) * 0.5) / half_w;
            float behind = reach(ship, clamp(across, h.z, h.w)) + 2.0 - along, back = clamp(behind / len, 0.0, 1.0);
            float rim = abs(qy) - (0.98 + 0.24 * back);
            float band = exp(-rim * rim * 10.0) + 0.24 * exp(-qy * qy * 1.5);
            float lines = 0.35 + 0.65 * noise(qy * 6.0 + 20.0 + floor(t * 0.5) * 1.7 - behind / r * 0.6);
            float streak = band * lines * pow(1.0 - back, 1.6) * smoothstep(0.0, 13.0, behind);
            float flicker = (0.75 + 0.25 * noise(t * 0.37)) * (0.90 + 0.20 * noise(across * 0.16 + t * 0.23));
            float k = (shell * 1.05 + halo * 0.22 + streak * 1.0) * flicker;
            vec3 c = mix(v_rc.yzw, vec3(1.0, 0.92, 0.85) * max(max(v_rc.y, v_rc.z), v_rc.w), clamp(shell * shell * first * 0.8, 0.0, 1.0));
            frag = vec4(c * (k * 0.5), 0.0);
            return;
        }
        // The bow: a shell round the nose, brightest straight ahead.
        float e = length(vec2(q.x * 1.25, q.y));
        float shell = exp(-pow((e - 0.9) / 0.28, 2.0)) * smoothstep(-0.9, 0.5, q.x);
        float core = exp(-dot(q - vec2(0.35, 0.0), q - vec2(0.35, 0.0)) * 3.0);
        // The streaks: thin lines trailing back from the bow's rims (and fainter between),
        // spreading a little, wavering, fading with distance.
        float back = clamp(-q.x / (len / r), 0.0, 1.0);
        float rim = abs(q.y) - (0.75 + 0.35 * back);
        float band = (exp(-rim * rim * 5.0) + 0.3 * exp(-q.y * q.y * 1.5)) * step(q.x, 0.6);
        float lines = 0.35 + 0.65 * noise(q.y * 6.0 + floor(t * 0.5) * 1.7 + q.x * 0.6);
        float streak = band * lines * pow(1.0 - back, 1.6) * smoothstep(0.7, -0.2, q.x);
        float flicker = 0.75 + 0.25 * noise(t * 0.37);
        float k = (shell * 1.1 + core * 0.3 + streak * 0.9) * flicker;
        vec3 c = mix(v_rc.yzw, vec3(1.0, 0.92, 0.85) * max(max(v_rc.y, v_rc.z), v_rc.w), clamp(shell * core * 1.5, 0.0, 1.0));
        frag = vec4(c * (k * 0.5), 0.0);
        return;
    }
    vec2 a = v_seg.xy, ab = v_seg.zw - v_seg.xy;
    float len2 = dot(ab, ab);
    float u = len2 > 0.0 ? clamp(dot(p - a, ab) / len2, 0.0, 1.0) : 0.0;
    float d = length(p - (a + ab * u));
    float q = clamp(1.0 - d / r, 0.0, 1.0);
    float k = q * q * 0.8 + exp(-d * d / (r * r * 0.03)) * 0.7;
    float lit = q * q * (3.0 - 2.0 * q);
    frag = vec4(v_rc.yzw * (k * 0.5), v_more.x * lit * 0.5);
}
)";

// The plane glow's blur (lights::PlaneGlow). Pass 0, across, game pixels: a soft blur of the
// glow's colour, and in alpha a glint's arm (a sharper fall). Pass 1, down, into the light
// buffer (added): the colour blurred again, and the glints' arms across and down (a star), in the
// glow's colour about them; alpha: the light it gives the dark.
const char* kBloomFragment = R"(
uniform sampler2D src;          // pass 0: the plane glow; pass 1: pass 0's
uniform sampler2D emis;         // the plane glow (pass 1: the glints, for their arms down)
uniform vec2 size;              // game pixels
uniform int pass;
uniform float res;              // pass 1: light buffer pixels to a game pixel
out vec4 frag;
void main()
{
    vec3 c = vec3(0.0);
    float arm = 0.0;
    if (pass == 0) {
        ivec2 o = ivec2(gl_FragCoord.xy);
        for (int k = -12; k <= 12; k++) {
            vec4 t = texelFetch(src, ivec2(clamp(o.x + k, 0, int(size.x) - 1), o.y), 0);
            c += t.rgb * exp(-float(k * k) / 50.0);
            arm += t.a * exp(-abs(float(k)) / 2.5);
        }
        frag = vec4(c / 12.53, min(arm, 1.0));
        return;
    }
    vec2 g = gl_FragCoord.xy / res;
    for (int k = -12; k <= 12; k++) {
        vec2 at = (g + vec2(0.0, float(k))) / size;
        c += texture(src, at).rgb * exp(-float(k * k) / 50.0);
        arm += texture(emis, at).a * exp(-abs(float(k)) / 2.5);
    }
    c /= 12.53;
    float spark = arm + texture(src, g / size).a;
    vec3 tint = c / max(max(c.r, c.g), max(c.b, 1e-3));
    vec3 o = c * 2.0 + mix(vec3(1.0), tint, 0.45) * spark * 1.3;
    frag = vec4(o * 0.5, (dot(c, vec3(0.5)) + spark * 0.4) * 0.5);
}
)";

// The picture and the light buffer: the picture darkened where no light falls (`darkness`;
// the buffer's alpha and its colour light it, `ambient` the least), then the light added as a
// screen blend (1 - (1 - a)(1 - b): never past white), above the HUD.
const char* kCompositeFragment = R"(
uniform sampler2D scene;
uniform sampler2D light;
uniform vec2 picture;          // the picture's texels
uniform int hud_top;            // the first line of the HUD (the window plane), left unlit
uniform float gain, darkness, ambient;
out vec4 frag;
void main()
{
    ivec2 o = ivec2(gl_FragCoord.xy);
    vec3 s = texelFetch(scene, o, 0).rgb;
    if (o.y >= hud_top) {
        frag = vec4(s, 1.0);
        return;
    }
    vec4 L = texture(light, gl_FragCoord.xy / picture) * 2.0;
    vec3 l = L.rgb;
    vec3 base = s * mix(vec3(1.0), clamp(vec3(ambient + L.a) + l, 0.0, 1.0), darkness);
    vec3 g = 1.0 - exp(-l * gain);
    frag = vec4(1.0 - (1.0 - base) * (1.0 - g), 1.0);
}
)";

GLuint compile(GLenum type, const char* body, const char* defines = "")
{
#ifdef __ANDROID__
    // OpenGL ES 3.0 takes the shaders as GLSL ES 3.00, with precisions (display.cpp does the same).
    std::string code = "#version 300 es\nprecision highp float;\nprecision highp int;\n"
                       "precision highp sampler2D;\nprecision highp usampler2D;\n";
#else
    std::string code = "#version 330 core\n";
#endif
    code += defines;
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

// The Spin Laser's double helix: each picture 32 x 16, by power and phase, one under another.
const char* const kHelixArt[] = {
#include "helix_art.inc"
};

GLuint helix_texture()
{
    constexpr int kAcross = 32, kRows = 3 * 8 * 16;
    static const struct { int loop, rows; } kPowers[3] = {{4, 5}, {8, 10}, {16, 12}};
    std::vector<uint8_t> px(kAcross * kRows);
    const char* const* art = kHelixArt;
    for (int power = 0; power < 3; power++)
        for (int phase = 0; phase < 8; phase++)
            for (int row = 0; row < kPowers[power].rows; row++, art++)
                for (int x = 0; x < kAcross; x++) {
                    const char c = (*art)[x % kPowers[power].loop];
                    px[((power * 8 + phase) * 16 + row) * kAcross + x]
                        = c == 'W' ? 1 : c == 'Y' ? 4 : c == 'd' ? 4 + 64 : 0;
                }
    const GLuint t = integer_texture(GL_R8UI, kAcross, kRows);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kAcross, kRows, GL_RED_INTEGER, GL_UNSIGNED_BYTE, px.data());
    return t;
}

GLuint link_program(const char* defines, const char* vertex = kVertex, const char* fragment = kFragment)
{
    GLuint vs = compile(GL_VERTEX_SHADER, vertex), fs = compile(GL_FRAGMENT_SHADER, fragment, defines);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return 0;
    }
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(p, sizeof(log), nullptr, log);
        std::fprintf(stderr, "gpu-vdp: shader link error:\n%s\n", log);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

}  // namespace

bool GpuVdp::init()
{
    if (!load())
        return false;
    program = link_program("");
    if (!program)
        return false;
    // The layers need eight draw buffers (OpenGL 3.3 has them; OpenGL ES 3.0 promises four).
    GLint buffers = 0, attachments = 0;
    glGetIntegerv(GL_MAX_DRAW_BUFFERS, &buffers);
    glGetIntegerv(GL_MAX_COLOR_ATTACHMENTS, &attachments);
    if (buffers >= kLayerCount && attachments >= kLayerCount)
        layer_program = link_program("#define LAYERED\n");
    if (!layer_program)
        std::fprintf(stderr, "gpu-vdp: no layers on the GPU (%d draw buffers): the CPU draws them\n", buffers);
    else
        glGenFramebuffers(1, &layer_fbo);
    glGenVertexArrays(1, &vao);
    glGenTextures(1, &vram_tex);
    glGenTextures(1, &maps_tex);
    lines_tex = integer_texture(GL_R32UI, kLineWords, kLines);
    helix_tex = helix_texture();
    glGenTextures(1, &own_tex);
    glBindTexture(GL_TEXTURE_2D, own_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, ships::kWidth, 64 + 2 * ships::kHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    overlay_tex = integer_texture(GL_R32UI, 1, 1);   // (grown when overlays come)
    strip_tex = integer_texture(GL_R32UI, kMaxWidth + 2 * kStripMargin, kLines);
    glGenTextures(1, &target);
    glGenFramebuffers(1, &fbo);
    // The sky (without it: as the game draws it).
    skymap_program = link_program("#define SKYMAP\n");
    skyblur_program = link_program("", kVertex, kSkyBlurFragment);
    if (!skymap_program || !skyblur_program) {
        std::fprintf(stderr, "gpu-vdp: no smooth sky (its shaders didn't build)\n");
        if (skymap_program)
            glDeleteProgram(skymap_program);
        if (skyblur_program)
            glDeleteProgram(skyblur_program);
        skymap_program = skyblur_program = 0;
    } else {
        glGenTextures(4, sky_tex);
        glGenFramebuffers(2, sky_fbo);
    }
    // The soft sprites (without them: as the game draws them).
    softmap_program = link_program("#define SOFTMAP\n");
    softblur_program = link_program("", kVertex, kSoftBlurFragment);
    if (!softmap_program || !softblur_program) {
        std::fprintf(stderr, "gpu-vdp: no soft sprites (their shaders didn't build)\n");
        if (softmap_program)
            glDeleteProgram(softmap_program);
        if (softblur_program)
            glDeleteProgram(softblur_program);
        softmap_program = softblur_program = 0;
    } else {
        glGenTextures(2, soft_tex);
        glGenFramebuffers(2, soft_fbo);
    }
    // Lighting: without it the picture is shown unlit.
    light_program = link_program("", kLightVertex, kLightFragment);
    composite_program = link_program("", kVertex, kCompositeFragment);
    if (!light_program || !composite_program) {
        std::fprintf(stderr, "gpu-vdp: no lighting (its shaders didn't build)\n");
        if (light_program)
            glDeleteProgram(light_program);
        if (composite_program)
            glDeleteProgram(composite_program);
        light_program = composite_program = 0;
    } else {
        glGenVertexArrays(1, &light_vao);
        glGenBuffers(1, &light_vbo);
        glBindVertexArray(light_vao);
        glBindBuffer(GL_ARRAY_BUFFER, light_vbo);
        for (int i = 0; i < 3; i++) {
            glEnableVertexAttribArray(i);
            glVertexAttribPointer(i, 4, GL_FLOAT, 0, 12 * sizeof(float), (const void*)(i * 4 * sizeof(float)));
            glVertexAttribDivisor(i, 1);
        }
        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glGenTextures(1, &light_tex);
        glGenTextures(1, &lit_target);
        glGenFramebuffers(1, &light_fbo);
        glGenFramebuffers(1, &lit_fbo);
        // The plane glow (without it: none).
        emis_program = link_program("#define EMISSIVE\n");
        bloom_program = link_program("", kVertex, kBloomFragment);
        if (!emis_program || !bloom_program) {
            std::fprintf(stderr, "gpu-vdp: no plane glow (its shaders didn't build)\n");
            if (emis_program)
                glDeleteProgram(emis_program);
            if (bloom_program)
                glDeleteProgram(bloom_program);
            emis_program = bloom_program = 0;
        } else {
            glGenTextures(1, &emis_tex);
            glGenTextures(1, &bloom_tex);
            glGenFramebuffers(1, &emis_fbo);
            glGenFramebuffers(1, &bloom_fbo);
        }
    }
    return true;
}

void GpuVdp::shutdown()
{
    if (!program)
        return;
    glDeleteProgram(program);
    glDeleteVertexArrays(1, &vao);
    GLuint textures[8] = {vram_tex, maps_tex, lines_tex, strip_tex, target, overlay_tex, helix_tex, own_tex};
    glDeleteTextures(8, textures);
    glDeleteFramebuffers(1, &fbo);
    program = 0;
    if (shade_tex[0])
        glDeleteTextures(2, shade_tex);
    shade_tex[0] = shade_tex[1] = 0;
    if (far_tex)
        glDeleteTextures(1, &far_tex);
    far_tex = 0;
    shade_serial = 0;
    if (skymap_program) {
        glDeleteProgram(skymap_program);
        glDeleteProgram(skyblur_program);
        glDeleteTextures(4, sky_tex);
        glDeleteFramebuffers(2, sky_fbo);
        skymap_program = skyblur_program = 0;
        sky_width = 0;
    }
    if (softmap_program) {
        glDeleteProgram(softmap_program);
        glDeleteProgram(softblur_program);
        glDeleteTextures(2, soft_tex);
        glDeleteFramebuffers(2, soft_fbo);
        softmap_program = softblur_program = 0;
        soft_width = 0;
    }
    if (light_program) {
        glDeleteProgram(light_program);
        glDeleteProgram(composite_program);
        glDeleteVertexArrays(1, &light_vao);
        glDeleteBuffers(1, &light_vbo);
        GLuint lit[2] = {light_tex, lit_target};
        glDeleteTextures(2, lit);
        glDeleteFramebuffers(1, &light_fbo);
        glDeleteFramebuffers(1, &lit_fbo);
        light_program = composite_program = 0;
        if (emis_program) {
            glDeleteProgram(emis_program);
            glDeleteProgram(bloom_program);
            GLuint glow[2] = {emis_tex, bloom_tex};
            glDeleteTextures(2, glow);
            glDeleteFramebuffers(1, &emis_fbo);
            glDeleteFramebuffers(1, &bloom_fbo);
            emis_program = bloom_program = 0;
            glow_width = 0;
        }
        light_width = lit_width = 0;
        lit_drawn = false;
    }
    if (layer_program) {
        glDeleteProgram(layer_program);
        glDeleteTextures(kLayerCount, layer_tex);
        glDeleteFramebuffers(1, &layer_fbo);
        layer_program = 0;
        layer_width = 0;
    }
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
        soft_captured[0] = soft_captured[1] = false;
        helix_phase = vdp.helix_phase;
        std::fill(own_used, own_used + 4, false);
        ship_used[0] = ship_used[1] = false;
        own_px.resize((size_t)16 * 16 * 4 * 4);
        overlay_px.clear();                         // the overlays, one after another
        overlay_start.clear();
        for (const Vdp::Overlay& o : vdp.overlays) {
            overlay_start.push_back((uint32_t)overlay_px.size());
            overlay_px.insert(overlay_px.end(), o.argb.begin(), o.argb.end());
        }
    }
    // (Lines with the display off show only the backdrop, so they need no copy.)
    if ((vdp.reg[1] & 0x40) && (versions == 0 || vdp.vram_writes != vram_writes)) {
        if (pool.size() < (size_t)kPoolRows * 256)
            pool.resize((size_t)kPoolRows * 256);
        bool changed = versions == 0;
        for (int page = 0; page < 256; page++) {
            const uint8_t* now = vdp.vram + page * 256;
            if (versions > 0 && (!(vdp.vram_dirty[page >> 6] >> (page & 63) & 1)
                                 || std::memcmp(&pool[(size_t)map_now[page] * 256], now, 256) == 0))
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
        if (!overflowed)                            // (else the rest are looked at again)
            for (uint64_t& d : vdp.vram_dirty)
                d = 0;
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
    window_lines[line] = window_line && (reg[1] & 0x40);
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
    constexpr int kSoftEdge = 5;                    // (the soft blur's reach: the shader's 5 as well)
    constexpr int kCloud = -1;                      // (as `own` here: 2 on are pictures)
    auto add = [&](uint16_t attr, int row, int cells_w, int cells_h, int x, int kind, int own) {
        const bool cloud = own == kCloud, soft = own == 1 || cloud, helix = own > 1 && !cloud;
        const bool edge = row < 0 || row >= cells_h * 8;
        if (edge)
            row = 0;
        if (count == kSprites) {
            overflow = true;
            return;
        }
        w[92 + count * 2] = attr | (uint32_t)row << 16 | (uint32_t)(cells_w - 1) << 24 | (uint32_t)(cells_h - 1) << 26
                            | (uint32_t)kind << 28 | (soft ? 1u << 30 : 0u) | (edge || helix ? 1u << 31 : 0u);
        if (soft)
            soft_captured[cloud] = true, soft_priority[cloud] = (attr & 0x8000) != 0, soft_kind[cloud] = kind;
        w[93 + count * 2] = helix ? ((uint32_t)x & 0xFFFF) | (uint32_t)(own - 2) << 16
                            : soft ? ((uint32_t)x & 0xFFFF) | (cloud ? 1u << 16 : 0u) : (uint32_t)x;
        count++;
    };
    auto soft_of = [](const std::vector<uint8_t>& soft, size_t i) { return i >= soft.size() ? 0 : soft[i] == 7 ? kCloud : (int)soft[i]; };
    // The Power Star's picture (or its flash's) for a sprite at (x, y), in the line's colours.
    auto add_picture = [&](int own, uint16_t attr, int x, int y, int kind) {
        const int slot = own & 3, row = line - (y - (own >> 4 & 7));
        const float* weights = vdp.own_pictures[slot];
        if (row < 0 || row >= 16 || !weights)
            return;
        if (!own_used[slot]) {
            own_used[slot] = true;
            const uint32_t* colors = &w[24 + (attr >> 13 & 3) * 16];
            uint8_t* px = &own_px[(size_t)slot * 16 * 16 * 4];
            for (int i = 0; i < 16 * 16; i++, px += 4, weights += 8) {
                float sum[4] = {};
                for (int c = 1; c < 8; c++) {
                    sum[0] += weights[c] * (colors[c] >> 16 & 255), sum[1] += weights[c] * (colors[c] >> 8 & 255);
                    sum[2] += weights[c] * (colors[c] & 255), sum[3] += weights[c] * 255.0f;
                }
                for (int c = 0; c < 4; c++)
                    px[c] = (uint8_t)std::min(sum[c] + 0.5f, 255.0f);
            }
        }
        add(attr, attr & 0x1000 ? 15 - row : row, 2, 2, x, kind, 5 + slot);
    };
    // A Bioship's pose in place of its sprites; (x, y) its first one's.
    auto add_ship = [&](int own, uint16_t attr, int x, int y, int kind) {
        const int slot = own & 1;
        const Vdp::OwnShip& s = vdp.own_ships[slot];
        const int row = line - (y + s.dy);
        if (row < 0 || row >= ships::kHeight)
            return;
        if (!ship_used[slot]) {
            ship_px[slot].assign((size_t)ships::kWidth * ships::kHeight * 4, 0);
            ship_used[slot] = true;
            ships::draw(vdp.own_rom, vdp.own_rom_size, s.ship, s.tilt, s.clock, &w[24 + (attr >> 13 & 3) * 16], ship_px[slot].data());
        }
        add(attr, 0, 4, 4, x + s.dx, kind, 2 + (8 + slot | row << 4));
    };
    // (A sprite's shift, as render_line picks it: kind 0 plane A's, 1 the level sprites', 2 none.)
    auto kind_of = [&](const std::vector<uint8_t>& level, size_t i) {
        if (level.empty())
            return 0;
        return i < level.size() && level[i] && (scale > 1 || layered) ? 1 : 2;
    };
    if (reg[1] & 0x40) {
        const int base_sprites = h40 ? (reg[5] & 0x7E) << 9 : (reg[5] & 0x7F) << 9;
        const int max_sprites = h40 ? 80 : 64;
        const int max_per_line = vdp.sprite_limit ? (h40 ? 20 : 16) : max_sprites;
        // Overlays (Vdp::overlays) replace the sprites they hide, as render_line has them.
        const bool hiding = !vdp.overlays.empty() && !(reg[11] & 0x04) && !window_line;
        int rows = 0;
        for (size_t k = 0; hiding && k < vdp.overlays.size(); k++) {
            const Vdp::Overlay& o = vdp.overlays[k];
            int dx = 0, dy = 0;
            if (vdp.sprite_offset)
                vdp.sprite_offset(o.sprite, line, 0, scale, dx, dy);
            const int row = line - (o.y + vdp.sprite_y_shift + dy);
            if (row < 0 || row >= o.h)
                continue;
            if (rows == kOverlayRows) {
                overlay_overflow++;
                break;
            }
            w[253 + 3 * rows] = overlay_start[k] + (uint32_t)(row * o.w);
            w[254 + 3 * rows] = (uint32_t)(o.x * scale + dx);
            w[255 + 3 * rows] = (uint32_t)o.w | (o.priority ? 1u << 16 : 0u);
            rows++;
        }
        w[2] |= (uint32_t)rows << 24;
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
                if (hiding && (size_t)link < vdp.hidden_sprites.size() && vdp.hidden_sprites[link])
                    row = -1;                       // drawn as an overlay instead
                if (row >= 0 && row < cells_h * 8) {
                    if (attr & 0x1000)
                        row = cells_h * 8 - 1 - row;
                    const int own = soft_of(vdp.soft_sprites, link);
                    add(attr, row, cells_w, cells_h, raw_x - 128 + shift, kind_of(vdp.sprite_level, link),
                        own > 0 && (own & 0xC0) ? 9 : own);
                }
            }
            if (const int own = soft_of(vdp.soft_sprites, link); own > 0 && (own & 0x80 || (own & 0x48) == 0x48)) {
                int dx = 0, dy = 0;
                if (vdp.sprite_offset)
                    vdp.sprite_offset(link, line, attr, 1, dx, dy);
                if (own & 0x80)
                    add_picture(own, attr, raw_x - 128 + dx, y + dy, kind_of(vdp.sprite_level, link));
                else
                    add_ship(own, attr, raw_x - 128 + dx, y + dy, kind_of(vdp.sprite_level, link));
            }
            if (const int own = soft_of(vdp.soft_sprites, link); (own == 1 || own == kCloud) && ((line < line_y && line >= line_y - kSoftEdge)
                                                    || (line >= line_y + cells_h * 8 && line < line_y + cells_h * 8 + kSoftEdge))) {
                int dx = 0, dy = 0;
                if (vdp.sprite_offset)
                    vdp.sprite_offset(link, line, attr, 1, dx, dy);
                add(attr, -1, cells_w, cells_h, raw_x - 128 + dx, kind_of(vdp.sprite_level, link), own);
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
            const int own = soft_of(vdp.soft_extra_sprites, i / 8), x = ((s[6] << 8 | s[7]) & 0x1FF) - 128;
            if (own > 0 && (own & 0x80))
                add_picture(own, attr, x, y, kind_of(vdp.extra_sprite_level, i / 8));
            else if (own > 0 && (own & 0x48) == 0x48)
                add_ship(own, attr, x, y, kind_of(vdp.extra_sprite_level, i / 8));
            int row = line - y;
            if ((own == 1 || own == kCloud) && ((row < 0 && row >= -kSoftEdge) || (row >= cells_h * 8 && row < cells_h * 8 + kSoftEdge)))
                add(attr, -1, cells_w, cells_h, x, kind_of(vdp.extra_sprite_level, i / 8), own);
            if (row < 0 || row >= cells_h * 8)
                continue;
            if (attr & 0x1000)
                row = cells_h * 8 - 1 - row;
            add(attr, row, cells_w, cells_h, x, kind_of(vdp.extra_sprite_level, i / 8), own > 0 && (own & 0xC0) ? 9 : own);
        }
    }
    sprite_overflow += overflow;
    w[91] = count | (versions > 0 ? versions - 1 : 0) << 8;

    // (Layers: the shifts they are moved by when shown, asked as render_line asks them.)
    int sub_a = 0, sub_b = 0;
    if ((scale > 1 || layered) && vdp.smooth_scroll && (reg[1] & 0x40))
        vdp.smooth_scroll(line, hs_a, hs_b, layered ? layer_sub : scale, sub_a, sub_b);
    w[88] = (uint32_t)sub_a;
    w[89] = (uint32_t)sub_b;
    w[90] = (uint32_t)(scale > 1 && !layered ? vdp.sub_sprites_b : 0);

    // The strip rules' remapped pixels (render_line's), by plane position.
    // (A row is cleared only if it was written: clearing all 224 each frame, 460 KB, pushed the
    // emulator's own data out of a phone's caches.)
    uint32_t* row = strip[line];
    if (!(reg[1] & 0x40) || (!vdp.extend_plane_a && !vdp.extend_plane_b)) {
        if (strip_row_written[line])
            std::memset(row, 0, sizeof(strip[0]));
        strip_row_written[line] = false;
        return;
    }
    if (strip_row_written[line] && strip_row_width[line] > strip_width)   // (past this line's words)
        std::memset(row + strip_width, 0, (strip_row_width[line] - strip_width) * sizeof(uint32_t));
    strip_row_written[line] = true;
    strip_row_width[line] = strip_width;
    static const int kSizes[4] = {32, 64, 32, 128};
    const int plane_w = kSizes[reg[16] & 3], plane_h = kSizes[(reg[16] >> 4) & 3];
    const int base_a = (reg[2] & 0x38) << 10, base_b = (reg[4] & 0x07) << 13;
    const bool column_vscroll = reg[11] & 0x04;
    for (int i = 0; i < strip_width; i++) {
        row[i] = 0;                                 // (every word of the row written: no clearing)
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

void GpuVdp::upload()
{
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
    // Only the words in use: the most sprites any line has, and the overlay rows when any.
    int used = 92;
    for (const auto& l : lines)
        used = std::max(used, l[2] >> 24 ? kLineWords : 92 + 2 * (int)(l[91] & 255));
    if (!overlay_px.empty()) {
        const int rows = (int)((overlay_px.size() + kOverlayWidth - 1) / kOverlayWidth);
        overlay_px.resize((size_t)rows * kOverlayWidth, 0);
        fit(overlay_tex, 5, GL_R32UI, kOverlayWidth, overlay_tex_rows, rows);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kOverlayWidth, rows, GL_RED_INTEGER, GL_UNSIGNED_INT, overlay_px.data());
    }
    if (own_used[0] || own_used[1] || own_used[2] || own_used[3]) {
        glActiveTexture(GL_TEXTURE0 + 12);
        glBindTexture(GL_TEXTURE_2D, own_tex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 16, 64, GL_RGBA, GL_UNSIGNED_BYTE, own_px.data());
    }
    for (int i = 0; i < 2; i++) {
        if (!ship_used[i])
            continue;
        glActiveTexture(GL_TEXTURE0 + 12);
        glBindTexture(GL_TEXTURE_2D, own_tex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 64 + i * ships::kHeight, ships::kWidth, ships::kHeight, GL_RGBA, GL_UNSIGNED_BYTE,
                        ship_px[i].data());
    }
    put_smooth_colors();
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
}

// The colours that move evenly (lights::SmoothColor) into the captured lines.
void GpuVdp::put_smooth_colors()
{
    game_colors.clear();
    if (smooth_colors.empty())
        return;
    game_colors.resize((size_t)kLines * 64);
    for (int l = 0; l < kLines; l++) {
        std::copy(lines[l] + 24, lines[l] + 88, game_colors.begin() + l * 64);
        for (const lights::SmoothColor& c : smooth_colors)
            if (game_colors[(size_t)l * 64 + c.index] == c.from)
                lines[l][24 + c.index] = c.to;
    }
}

// Draws the uploaded frame with `prog` into the framebuffer bound (its viewport set).
void GpuVdp::draw(unsigned prog, int left, int sprite_shift, bool unit_scale)
{
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glUseProgram(prog);
    glUniform1i(glGetUniformLocation(prog, "vram"), 1);
    glUniform1i(glGetUniformLocation(prog, "lines"), 2);
    glUniform1i(glGetUniformLocation(prog, "strips"), 3);
    glUniform1i(glGetUniformLocation(prog, "maps"), 4);
    glUniform1i(glGetUniformLocation(prog, "overlay_px"), 5);
    glActiveTexture(GL_TEXTURE0 + 5);
    glBindTexture(GL_TEXTURE_2D, overlay_tex);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(glGetUniformLocation(prog, "view_left"), left);
    glUniform1i(glGetUniformLocation(prog, "scale"), layered || unit_scale ? 1 : scale);
    glUniform1i(glGetUniformLocation(prog, "strip_on"), strip_used ? 1 : 0);
    if (prog == layer_program)
        glUniform1i(glGetUniformLocation(prog, "sprite_shift"), sprite_shift);
    const bool with_sky = sky_drawn && (prog == program || prog == layer_program);
    glUniform1i(glGetUniformLocation(prog, "sky_tex"), 8);      // (units of their own: never an integer texture's)
    glUniform1i(glGetUniformLocation(prog, "sky_cov"), 9);
    glUniform1i(glGetUniformLocation(prog, "sky_on"), with_sky || prog == skymap_program ? 1 : 0);
    glUniform1i(glGetUniformLocation(prog, "sky_stars"), sky.starfield ? 1 : 0);
    glUniform1f(glGetUniformLocation(prog, "sky_time"), sky.time);
    glUniform1i(glGetUniformLocation(prog, "sky_cloud_a"), sky.cloud_a ? 1 : 0);
    if (with_sky) {
        glUniform1f(glGetUniformLocation(prog, "sky_size"), (float)sky_width);
        glActiveTexture(GL_TEXTURE0 + 8);
        glBindTexture(GL_TEXTURE_2D, sky_tex[0]);
        glActiveTexture(GL_TEXTURE0 + 9);
        glBindTexture(GL_TEXTURE_2D, sky_tex[1]);
        glActiveTexture(GL_TEXTURE0);
    }
    const bool with_soft = soft_drawn && (prog == program || prog == layer_program);
    glUniform1i(glGetUniformLocation(prog, "soft_on"), !with_soft ? 0 : soft_captured[1] ? 2 : 1);
    glUniform1i(glGetUniformLocation(prog, "soft_tex"), 10);
    if (with_soft) {
        glUniform1f(glGetUniformLocation(prog, "soft_size"), (float)soft_width);
        glUniform2i(glGetUniformLocation(prog, "soft_pri"), soft_priority[0] ? 1 : 0, soft_priority[1] ? 1 : 0);
        glUniform2i(glGetUniformLocation(prog, "soft_kind"), soft_kind[0], soft_kind[1]);
        glActiveTexture(GL_TEXTURE0 + 10);
        glBindTexture(GL_TEXTURE_2D, soft_tex[0]);
        glActiveTexture(GL_TEXTURE0);
    }
    const bool with_shade = shade_drawn && (prog == program || prog == layer_program);
    glUniform1i(glGetUniformLocation(prog, "shade_on"), with_shade ? 1 : 0);
    const bool lava = with_shade && backdrop.picture->lava;
    glUniform1i(glGetUniformLocation(prog, "shade_lava"), lava ? 1 : 0);
    glUniform1i(glGetUniformLocation(prog, "lava_cam"), backdrop.camera);
    glUniform1f(glGetUniformLocation(prog, "lava_time"), backdrop.time);
    glUniform1f(glGetUniformLocation(prog, "lava_light"), lava ? backdrop.light : 0.0f);
    glUniform1i(glGetUniformLocation(prog, "shade_tex0"), 13);
    glUniform1i(glGetUniformLocation(prog, "shade_tex1"), 14);
    if (with_shade) {
        const backdrop::Picture& p = *backdrop.picture;
        const backdrop::Layer &l0 = p.layer[0], &l1 = p.layer[1];
        glUniform1i(glGetUniformLocation(prog, "shade_steps"), p.path_length - 1);
        glUniform2i(glGetUniformLocation(prog, "shade_second"), l0.second, l1.second);
        glUniform1i(glGetUniformLocation(prog, "shade_repeat"), p.repeat);
        glUniform1i(glGetUniformLocation(prog, "shade_veil"), p.veil ? 1 : 0);
        for (int r = 0; p.lava && r < 16; r++) {    // (the surface's rows, in the palette shown)
            float c[3] = {};
            for (int i = 0; i < 16; i++)
                for (int k = 0; k < 3; k++)
                    c[k] += p.rows[r][i] * (lines[0][24 + 48 + i] >> (16 - 8 * k) & 255) / 255.0f;
            char name[24];
            std::snprintf(name, sizeof(name), "lava_rows[%d]", r);
            glUniform3f(glGetUniformLocation(prog, name), c[0], c[1], c[2]);
        }
        glUniform4i(glGetUniformLocation(prog, "shade_box0"), l0.x0, l0.y0, l0.w, l0.h);
        glUniform4i(glGetUniformLocation(prog, "shade_box1"), l1.x0, l1.y0, l1.w, l1.h);
        glUniform2i(glGetUniformLocation(prog, "shade_from"), backdrop.from[0], backdrop.from[1]);
        int path[2] = {};
        for (int i = 0; i < p.path_length; i++)
            path[i / 4] |= p.path[i] << (i % 4 * 8);
        glUniform2i(glGetUniformLocation(prog, "shade_path"), path[0], path[1]);
        for (int i = 0; i < 2; i++) {
            glActiveTexture(GL_TEXTURE0 + 13 + i);
            glBindTexture(GL_TEXTURE_2D, shade_tex[i]);
        }
        glActiveTexture(GL_TEXTURE0);
    }
    const bool with_far = far_drawn && (prog == program || prog == layer_program);
    glUniform1i(glGetUniformLocation(prog, "far_on"), with_far ? 1 : 0);
    glUniform1i(glGetUniformLocation(prog, "far_tex"), 15);
    if (with_far) {
        glActiveTexture(GL_TEXTURE0 + 15);
        glBindTexture(GL_TEXTURE_2D, far_tex);
    }
    glUniform1i(glGetUniformLocation(prog, "helix_tex"), 11);
    glUniform1i(glGetUniformLocation(prog, "helix_phase"), helix_phase);
    glActiveTexture(GL_TEXTURE0 + 11);
    glBindTexture(GL_TEXTURE_2D, helix_tex);
    glUniform1i(glGetUniformLocation(prog, "own_tex"), 12);
    glActiveTexture(GL_TEXTURE0 + 12);
    glBindTexture(GL_TEXTURE_2D, own_tex);
    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

namespace {
struct SavedGl {                                    // (the window's frame draws after these)
    GLint fbo = 0, viewport[4] = {}, program = 0, active = 0, vao = 0;
    SavedGl()
    {
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fbo);
        glGetIntegerv(GL_VIEWPORT, viewport);
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
    }
    ~SavedGl()
    {
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)fbo);
        glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        glUseProgram((GLuint)program);
        glBindVertexArray((GLuint)vao);
        glActiveTexture((GLenum)active);
    }
};
}  // namespace

void GpuVdp::render(int width, int left)
{
    width = std::min(width, kMaxTexels);
    SavedGl saved;
    upload();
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
    take_backdrop();
    take_far();
    draw_sky(std::max(1, width / std::max(1, scale)), left);
    draw_soft(std::max(1, width / std::max(1, scale)), left);
    last_width = width, last_left = left;
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, width, kLines);
    draw(program, left, 0);
    lit_drawn = light_drawn = false;
    if (light_program && (!light_list.empty() || darkness > 0 || plane_glow.on))
        draw_lights(width, left);
}

int GpuVdp::hud_top() const
{
    int top = kLines;
    while (top > 0 && window_lines[top - 1])
        top--;
    return top;
}

namespace {
// A colour texture for a framebuffer (made again when its size changes).
void color_target(GLuint tex, GLuint fbo, int width, int height, GLenum filter)
{
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, (GLint)filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, (GLint)filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        std::fprintf(stderr, "gpu-vdp: a lighting framebuffer is incomplete\n");
}
}  // namespace

// The still background's maps into shade_tex, when they aren't there yet.
void GpuVdp::take_backdrop()
{
    shade_drawn = backdrop.picture != nullptr;
    if (!shade_drawn || shade_serial == backdrop.picture->serial)
        return;
    shade_serial = backdrop.picture->serial;
    if (!shade_tex[0])
        glGenTextures(2, shade_tex);
    glActiveTexture(GL_TEXTURE0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    for (int i = 0; i < 2; i++) {
        const backdrop::Layer& l = backdrop.picture->layer[i];
        const uint32_t none = 0;
        glBindTexture(GL_TEXTURE_2D, shade_tex[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8UI, std::max(1, l.w), std::max(1, l.h), 0, GL_RGBA_INTEGER,
                     GL_UNSIGNED_BYTE, l.px.empty() ? &none : l.px.data());
    }
}

// The far creatures' picture into far_tex: the rows drawn on now or before.
void GpuVdp::take_far()
{
    far_drawn = far_things != nullptr;
    if (!far_drawn || far_serial == far_things->serial)
        return;
    far_serial = far_things->serial;
    using P = scenery::Picture;
    glActiveTexture(GL_TEXTURE0);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    if (!far_tex) {
        glGenTextures(1, &far_tex);
        glBindTexture(GL_TEXTURE_2D, far_tex);
        for (int i : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER})
            glTexParameteri(GL_TEXTURE_2D, (GLenum)i, GL_NEAREST);
        for (int i : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T})
            glTexParameteri(GL_TEXTURE_2D, (GLenum)i, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, P::kW, P::kH, 0, GL_RGBA, GL_UNSIGNED_BYTE, far_things->px.data());
    } else {
        glBindTexture(GL_TEXTURE_2D, far_tex);
        for (int i = 0; i < 2; i++) {
            const int from = std::min(far_from[i], far_things->from[i]), to = std::max(far_to[i], far_things->to[i]);
            if (to > from)
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, from, P::kW, to - from, GL_RGBA, GL_UNSIGNED_BYTE, &far_things->px[(size_t)from * P::kW]);
        }
    }
    std::copy(far_things->from, far_things->from + 2, far_from);
    std::copy(far_things->to, far_things->to + 2, far_to);
}

// The sky into sky_tex[0] (its colours, with the dust and the aurora) and [1] (the clouds' cover).
// (Called with the frame uploaded, its GL state saved.)
void GpuVdp::draw_sky(int pixels, int left)
{
    sky_drawn = false;
    if (!sky.on || !skymap_program)
        return;
    if (pixels != sky_width) {
        for (int i = 0; i < 4; i++)                 // (0, 1: the second framebuffer's; 2, 3 the first's)
            color_target(sky_tex[i], sky_fbo[i < 2 ? 1 : 0], pixels, kLines, GL_LINEAR);
        const GLenum both[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT0 + 1};
        for (int f = 0; f < 2; f++) {
            glBindFramebuffer(GL_FRAMEBUFFER, sky_fbo[f]);
            for (int i = 0; i < 2; i++)
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, sky_tex[(f ? 0 : 2) + i], 0);
            glDrawBuffers(2, both);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
                std::fprintf(stderr, "gpu-vdp: a sky framebuffer is incomplete\n");
        }
        sky_width = pixels;
    }
    // The parts into [0, 1], blurred across into [2, 3], then down into [0, 1].
    glBindFramebuffer(GL_FRAMEBUFFER, sky_fbo[1]);
    glViewport(0, 0, pixels, kLines);
    draw(skymap_program, left, 0, true);
    const GLuint p = skyblur_program;
    glUseProgram(p);
    const uint32_t c = lines[0][24 + 60];
    glUniform1i(glGetUniformLocation(p, "colors"), 8);
    glUniform1i(glGetUniformLocation(p, "covers"), 9);
    glUniform2f(glGetUniformLocation(p, "size"), (float)pixels, (float)kLines);
    const uint32_t space = lines[0][24 + ((lines[0][1] & 255) & 63)];
    glUniform1i(glGetUniformLocation(p, "stars"), sky.starfield ? 1 : 0);
    glUniform3f(glGetUniformLocation(p, "space"), (space >> 16 & 255) / 255.0f, (space >> 8 & 255) / 255.0f, (space & 255) / 255.0f);
    glUniform1i(glGetUniformLocation(p, "bottom"), std::max(0, hud_top() - 1));
    glUniform1f(glGetUniformLocation(p, "left"), (float)left);
    glUniform1f(glGetUniformLocation(p, "aurora"), sky.aurora);
    glUniform1f(glGetUniformLocation(p, "shift"), sky.shift);
    glUniform1f(glGetUniformLocation(p, "time"), sky.time);
    glUniform3f(glGetUniformLocation(p, "dust"), (c >> 16 & 255) / 255.0f, (c >> 8 & 255) / 255.0f, (c & 255) / 255.0f);
    glBindVertexArray(vao);
    for (int pass = 0; pass < 2; pass++) {
        const int from = pass == 0 ? 0 : 2;
        glActiveTexture(GL_TEXTURE0 + 8);
        glBindTexture(GL_TEXTURE_2D, sky_tex[from]);
        glActiveTexture(GL_TEXTURE0 + 9);
        glBindTexture(GL_TEXTURE_2D, sky_tex[from + 1]);
        glActiveTexture(GL_TEXTURE0);
        glBindFramebuffer(GL_FRAMEBUFFER, sky_fbo[pass]);
        glUniform1i(glGetUniformLocation(p, "pass"), pass);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    sky_drawn = true;
}

// The soft sprites into soft_tex[0]. (Called as draw_sky.)
void GpuVdp::draw_soft(int pixels, int left)
{
    soft_drawn = false;
    if (!(soft_captured[0] || soft_captured[1]) || !softmap_program)
        return;
    if (pixels != soft_width) {
        for (int i = 0; i < 2; i++)
            color_target(soft_tex[i], soft_fbo[i], pixels, kLines * 2, GL_LINEAR);
        soft_width = pixels;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, soft_fbo[0]);
    glViewport(0, 0, pixels, soft_captured[1] ? kLines * 2 : kLines);   // (the clouds below the others)
    draw(softmap_program, left, 0, true);
    glUseProgram(softblur_program);
    glUniform1i(glGetUniformLocation(softblur_program, "map"), 10);
    glUniform2i(glGetUniformLocation(softblur_program, "size"), pixels, std::max(1, hud_top()));
    glBindVertexArray(vao);
    for (int pass = 0; pass < 2; pass++) {
        glActiveTexture(GL_TEXTURE0 + 10);
        glBindTexture(GL_TEXTURE_2D, soft_tex[pass]);
        glActiveTexture(GL_TEXTURE0);
        glBindFramebuffer(GL_FRAMEBUFFER, soft_fbo[1 - pass]);
        glUniform1i(glGetUniformLocation(softblur_program, "pass"), pass);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    soft_drawn = true;
}

// The lights into the light buffer (game pixels: the picture's width over `scale`), then the
// picture and the light into lit_target. (Called from render, its GL state saved.)
void GpuVdp::draw_light_buffer(int pixels, int left)
{
    light_drawn = false;
    if (!light_program || (light_list.empty() && darkness <= 0 && !plane_glow.on))
        return;
    SavedGl saved;
    pixels = std::max(1, pixels);
    if (pixels != light_width) {
        color_target(light_tex, light_fbo, pixels * kLightRes, kLines * kLightRes, GL_LINEAR);
        light_width = pixels;
    }
    // The lights: in buffer pixels (the console's picture starts `left` pixels in; pixel centres).
    static std::vector<float> data;
    data.clear();
    int hulls = 0;                                      // (Bioships whose sheath has its own shape)
    float under[2][ships::kUnder] = {}, hull[2][4] = {};
    for (const lights::Light& l : light_list) {
        float shape = l.kind == lights::Sheath ? 1.0f : 0.0f;
        ships::Underside u;
        if (shape > 0 && hulls < 2 && ships::underside(l.ship, l.tilt, u)) {
            std::copy(u.reach, u.reach + ships::kUnder, under[hulls]);
            hull[hulls][0] = l.ox + left + 0.5f, hull[hulls][1] = l.oy + 0.5f, hull[hulls][2] = u.nose, hull[hulls][3] = u.tail;
            shape = 2.0f + hulls++;
        }
        const float most = shape > 1.5f ? u.most : 0.0f;
        const float d[12] = {l.x0 + left + 0.5f, l.y0 + 0.5f, l.x1 + left + 0.5f, l.y1 + 0.5f, l.radius, l.r, l.g, l.b,
                             l.light, l.time, shape, most};
        data.insert(data.end(), d, d + 12);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, light_fbo);
    glViewport(0, 0, pixels * kLightRes, kLines * kLightRes);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(light_program);
    glUniform2f(glGetUniformLocation(light_program, "size"), (float)pixels, (float)kLines);
    if (hulls) {
        glUniform4fv(glGetUniformLocation(light_program, "under"), 2 * ships::kUnder / 4, under[0]);
        glUniform4fv(glGetUniformLocation(light_program, "hull"), 2, hull[0]);
    }
    glBindVertexArray(light_vao);
    glBindBuffer(GL_ARRAY_BUFFER, light_vbo);
    glBufferData(GL_ARRAY_BUFFER, (std::ptrdiff_t)(data.size() * sizeof(float)), data.data(), GL_STREAM_DRAW);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    if (!light_list.empty())
        glDrawArraysInstanced(GL_TRIANGLES, 0, 6, (GLsizei)light_list.size());
    glDisable(GL_BLEND);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    if (plane_glow.on && emis_program)
        draw_plane_glow(pixels, left);
    light_drawn = true;
}

// The plane glow added to the light buffer: plane A's glowing pixels drawn at game pixels, blurred
// across, then down into the buffer (light_fbo bound on return, its viewport set).
void GpuVdp::draw_plane_glow(int pixels, int left)
{
    if (pixels != glow_width) {
        color_target(emis_tex, emis_fbo, pixels, kLines, GL_LINEAR);
        color_target(bloom_tex, bloom_fbo, pixels, kLines, GL_LINEAR);
        glow_width = pixels;
    }
    const lights::PlaneGlow& p = plane_glow;
    glUseProgram(emis_program);                     // (its uniforms kept for draw())
    glUniform1i(glGetUniformLocation(emis_program, "emis_mask0"), (int)p.mask[0]);
    glUniform1i(glGetUniformLocation(emis_program, "emis_mask1"), (int)p.mask[1]);
    glUniform1i(glGetUniformLocation(emis_program, "emis_lo"), p.lo);
    glUniform1i(glGetUniformLocation(emis_program, "emis_hi"), p.hi);
    glUniform1i(glGetUniformLocation(emis_program, "emis_spark"), p.spark);
    glUniform1i(glGetUniformLocation(emis_program, "emis_cam"), p.camera);
    glUniform1f(glGetUniformLocation(emis_program, "emis_time"), p.time);
    glUniform1f(glGetUniformLocation(emis_program, "emis_gain"), p.gain);
    glBindFramebuffer(GL_FRAMEBUFFER, emis_fbo);
    glViewport(0, 0, pixels, kLines);
    draw(emis_program, left, 0, true);
    glUseProgram(bloom_program);
    glActiveTexture(GL_TEXTURE0 + 6);
    glBindTexture(GL_TEXTURE_2D, emis_tex);
    glActiveTexture(GL_TEXTURE0 + 7);
    glBindTexture(GL_TEXTURE_2D, bloom_tex);
    glActiveTexture(GL_TEXTURE0);
    glUniform2f(glGetUniformLocation(bloom_program, "size"), (float)pixels, (float)kLines);
    glUniform1f(glGetUniformLocation(bloom_program, "res"), (float)kLightRes);
    glUniform1i(glGetUniformLocation(bloom_program, "emis"), 6);
    glBindVertexArray(vao);
    glBindFramebuffer(GL_FRAMEBUFFER, bloom_fbo);  // across
    glUniform1i(glGetUniformLocation(bloom_program, "src"), 6);
    glUniform1i(glGetUniformLocation(bloom_program, "pass"), 0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindFramebuffer(GL_FRAMEBUFFER, light_fbo);  // down, added to the lights
    glViewport(0, 0, pixels * kLightRes, kLines * kLightRes);
    glUniform1i(glGetUniformLocation(bloom_program, "src"), 7);
    glUniform1i(glGetUniformLocation(bloom_program, "pass"), 1);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_BLEND);
}

void GpuVdp::draw_lights(int width, int left)
{
    const int pixels = std::max(1, width / std::max(1, scale));
    draw_light_buffer(pixels, left);
    if (!light_drawn || !bake_lights)
        return;
    if (width != lit_width) {
        color_target(lit_target, lit_fbo, width, kLines, GL_NEAREST);
        lit_width = width;
    }
    // The composite: the HUD's lines (the window plane, at the bottom) are left unlit.
    glBindFramebuffer(GL_FRAMEBUFFER, lit_fbo);
    glViewport(0, 0, width, kLines);
    glUseProgram(composite_program);
    glActiveTexture(GL_TEXTURE0 + 6);
    glBindTexture(GL_TEXTURE_2D, target);
    glActiveTexture(GL_TEXTURE0 + 7);
    glBindTexture(GL_TEXTURE_2D, light_tex);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(glGetUniformLocation(composite_program, "scene"), 6);
    glUniform1i(glGetUniformLocation(composite_program, "light"), 7);
    glUniform2f(glGetUniformLocation(composite_program, "picture"), (float)width, (float)kLines);
    glUniform1i(glGetUniformLocation(composite_program, "hud_top"), hud_top());
    glUniform1f(glGetUniformLocation(composite_program, "gain"), glow_gain);
    glUniform1f(glGetUniformLocation(composite_program, "darkness"), darkness);
    glUniform1f(glGetUniformLocation(composite_program, "ambient"), ambient);
    glBindVertexArray(vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    lit_drawn = true;
}

void GpuVdp::render_layers(int width, int left, int sprite_shift)
{
    if (!layer_program)
        return;
    width = std::min(width, kMaxTexels);
    SavedGl saved;
    upload();
    if (width != layer_width) {
        if (!layer_tex[0])
            glGenTextures(kLayerCount, layer_tex);
        glBindFramebuffer(GL_FRAMEBUFFER, layer_fbo);
        for (int i = 0; i < kLayerCount; i++) {
            glBindTexture(GL_TEXTURE_2D, layer_tex[i]);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, kLines, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, layer_tex[i], 0);
        }
        GLenum buffers[kLayerCount];
        for (int i = 0; i < kLayerCount; i++)
            buffers[i] = GL_COLOR_ATTACHMENT0 + i;
        glDrawBuffers(kLayerCount, buffers);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            std::fprintf(stderr, "gpu-vdp: the layers' framebuffer is incomplete\n");
        glBindTexture(GL_TEXTURE_2D, 0);
        layer_width = width;
    }
    take_backdrop();
    take_far();
    draw_sky(width, left);
    draw_soft(width, left);
    glBindFramebuffer(GL_FRAMEBUFFER, layer_fbo);
    glViewport(0, 0, width, kLines);
    draw(layer_program, left, sprite_shift);
}

void GpuVdp::layer_line(int line, int& sub_a, int& sub_b, bool& window_line, uint32_t& backdrop) const
{
    const uint32_t* w = lines[line];
    const bool on = w[0] & 0x40;                    // (register 1's display bit)
    sub_a = on ? (int)w[88] : 0;
    sub_b = on ? (int)w[89] : 0;
    window_line = window_lines[line];
    backdrop = w[24 + ((w[1] & 255) & 63)];
}

void GpuVdp::read_layer(int i, std::vector<uint32_t>& argb)
{
    argb.resize((size_t)layer_width * kLines);
    GLint was_fbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &was_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, layer_fbo);
    glReadBuffer(GL_COLOR_ATTACHMENT0 + i);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
#ifdef __ANDROID__
    glReadPixels(0, 0, layer_width, kLines, GL_RGBA, GL_UNSIGNED_BYTE, argb.data());
    for (uint32_t& p : argb)
        p = (p & 0xFF00FF00u) | ((p >> 16) & 0xFFu) | ((p & 0xFFu) << 16);
#else
    glReadPixels(0, 0, layer_width, kLines, GL_BGRA, GL_UNSIGNED_BYTE, argb.data());
#endif
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)was_fbo);
}

void GpuVdp::read(std::vector<uint32_t>& argb, bool unlit)
{
    if (unlit && (sky_drawn || soft_drawn || shade_drawn || far_drawn || helix_phase >= 0 || !game_colors.empty())) {   // (all as the game draws it)
        SavedGl saved;
        sky_drawn = soft_drawn = shade_drawn = far_drawn = false;
        helix_phase = -1;
        if (!game_colors.empty()) {
            glActiveTexture(GL_TEXTURE0 + 2);
            glBindTexture(GL_TEXTURE_2D, lines_tex);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 24, 0, 64, kLines, GL_RED_INTEGER, GL_UNSIGNED_INT, game_colors.data());
            glActiveTexture(GL_TEXTURE0);
            game_colors.clear();
        }
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glViewport(0, 0, last_width, kLines);
        draw(program, last_left, 0);
    }
    argb.resize((size_t)target_width * kLines);
    GLint was_fbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &was_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, lit_drawn && !unlit ? lit_fbo : fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
#ifdef __ANDROID__
    // OpenGL ES reads RGBA only: red and blue swapped back into 0xAARRGGBB words.
    glReadPixels(0, 0, target_width, kLines, GL_RGBA, GL_UNSIGNED_BYTE, argb.data());
    for (uint32_t& p : argb)
        p = (p & 0xFF00FF00u) | ((p >> 16) & 0xFFu) | ((p & 0xFFu) << 16);
#else
    glReadPixels(0, 0, target_width, kLines, GL_BGRA, GL_UNSIGNED_BYTE, argb.data());
#endif
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)was_fbo);
}
