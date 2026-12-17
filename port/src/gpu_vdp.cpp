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
//             sprites', 2: none); then its X in the view (the port's moves applied)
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
#else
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

vec4 color(int index)
{
    uint c = L(24 + (index & 63));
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

// The overlay colour (straight 0xAARRGGBB) at output texel ox, 0 if none (Vdp::overlay_at).
uint overlay_at(int ox, int rows, int shift, out bool priority)
{
    priority = false;
    for (int k = 0; k < rows; k++) {
        int rel = ox - (int(L(254 + 3 * k)) + shift);
        if (rel < 0)
            continue;
        uint wp = L(255 + 3 * k);
        int x = rel / scale;
        if (x < int(wp & 0xFFFFu)) {
            uint at = L(253 + 3 * k) + uint(x);
            uint c = texelFetch(overlay_px, ivec2(int(at & 1023u), int(at >> 10)), 0).r;
            if (c != 0u) {
                priority = (wp >> 16) != 0u;
                return c;
            }
        }
    }
    return 0u;
}

void main()
{
    int ox = int(gl_FragCoord.x);
    line = int(gl_FragCoord.y);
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
#elif defined(EMISSIVE)
    int sub_a = 0, sub_b = 0, sub_level = 0;
#else
    int sub_a = int(L(88)), sub_b = int(L(89)), sub_level = int(L(90));
#endif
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
#ifdef LAYERED
            lay[6] = L(24 + (a & 63));
            layered_out(lay, window_line, r1);
#else
            frag = color(a);
#endif
            return;
        }
    } else
        a = plane_pixel(base_a, xa - hs_a, line + vs_a, plane_w, plane_h, pri_a);

    int s = 0, s_kind = 0;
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
        s_kind = kind;
        break;
    }
#ifdef LAYERED
    // render_pixels' layers: the planes by priority, the sprites into the screen's (kind 2) or
    // the level's layers, and a see-through overlay pixel laid over what lies beneath it here.
    if (b != 0) lay[pri_b ? 3 : 0] = L(24 + (b & 63));
    if (a != 0) lay[pri_a ? 4 : 1] = L(24 + (a & 63));
    int rows_here = int(w2 >> 24);
    if (s != 0 && s_kind == 2) lay[pri_s ? 5 : 7] = L(24 + (s & 63));
    else if (s != 0) lay[pri_s ? 6 : 2] = L(24 + (s & 63));
    else if (rows_here > 0) {
        bool op;
        uint over = overlay_at(ox, rows_here, view_left * scale, op);
        int alpha = int(over >> 24);
        if (alpha != 0) {
            int under = op ? (a != 0 && pri_a ? a : b != 0 && pri_b ? b : a != 0 ? a : b)
                           : (a != 0 && !pri_a ? a : b != 0 && !pri_b ? b : 0);
            uint u = L(24 + (under != 0 ? under & 63 : r7 & 63));
            uvec3 uu = uvec3((u >> 16) & 255u, (u >> 8) & 255u, u & 255u);
            uvec3 o = uvec3((over >> 16) & 255u, (over >> 8) & 255u, over & 255u);
            uvec3 m = (uu * uint(255 - alpha) + o * uint(alpha) + 127u) / 255u;
            lay[op ? 6 : 2] = 0xFF000000u | m.r << 16 | m.g << 8 | m.b;
        }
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
        if (alpha != 0 && (over_priority || !((a != 0 && pri_a) || (b != 0 && pri_b)))) {
            uint under = L(24 + (pixel & 63));
            uvec3 u = uvec3((under >> 16) & 255u, (under >> 8) & 255u, under & 255u);
            uvec3 o = uvec3((over >> 16) & 255u, (over >> 8) & 255u, over & 255u);
            uvec3 m = (u * uint(255 - alpha) + o * uint(alpha) + 127u) / 255u;
            frag = vec4(vec3(m) / 255.0, 1.0);
            return;
        }
    }
    frag = color(pixel);
#endif
}
)";

// Lighting (lights.h). Each light is an instance: a box round its segment (a round light's two
// ends are one point), in game pixels (row 0 is line 0, as the picture); the light buffer has
// kLightRes pixels to each, so small sparks move by fractions of a pixel.
const char* kLightVertex = R"(
layout(location = 0) in vec4 seg;       // x0, y0, x1, y1
layout(location = 1) in vec4 rad_col;   // radius, r, g, b
layout(location = 2) in vec4 more;      // the light it gives the dark, time, shape (0 round, 1 sheath)
uniform vec2 size;                      // the light buffer's size in game pixels
out vec2 p;
flat out vec4 v_seg;
flat out vec4 v_rc;
flat out vec4 v_more;
void main()
{
    const vec2 corners[6] = vec2[6](vec2(0, 0), vec2(1, 0), vec2(1, 1), vec2(0, 0), vec2(1, 1), vec2(0, 1));
    float r = rad_col.x * (more.z > 0.5 ? 1.6 : 1.0);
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
// light round the nose and streaks trailing back, flickering.
const char* kLightFragment = R"(
in vec2 p;
flat in vec4 v_seg;
flat in vec4 v_rc;
flat in vec4 v_more;
out vec4 frag;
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
    overlay_tex = integer_texture(GL_R32UI, 1, 1);   // (grown when overlays come)
    strip_tex = integer_texture(GL_R32UI, kMaxWidth + 2 * kStripMargin, kLines);
    glGenTextures(1, &target);
    glGenFramebuffers(1, &fbo);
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
    GLuint textures[6] = {vram_tex, maps_tex, lines_tex, strip_tex, target, overlay_tex};
    glDeleteTextures(6, textures);
    glDeleteFramebuffers(1, &fbo);
    program = 0;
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
    for (const lights::Light& l : light_list) {
        const float d[12] = {l.x0 + left + 0.5f, l.y0 + 0.5f, l.x1 + left + 0.5f, l.y1 + 0.5f, l.radius, l.r, l.g, l.b,
                             l.light, l.time, l.kind == lights::Sheath ? 1.0f : 0.0f, 0.0f};
        data.insert(data.end(), d, d + 12);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, light_fbo);
    glViewport(0, 0, pixels * kLightRes, kLines * kLightRes);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    glUseProgram(light_program);
    glUniform2f(glGetUniformLocation(light_program, "size"), (float)pixels, (float)kLines);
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
