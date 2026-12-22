#include "power_star.h"

#include "smooth_enemies.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace power_star {
namespace {
// The drawings are read 18 x 16, from 9 left of and 8 above the object; the star's axis is the
// middle of row 7. Pictures hold columns 1-16.
constexpr int W = 18, H = 16, K = 8;                // (K: samples a pixel's side)
constexpr float kAxis = 7.5f;
using Drawing = std::array<uint8_t, W * H>;
using Weights = std::array<float, kColors>;
constexpr size_t kPicture = (size_t)kSize * kSize * kColors;

std::vector<float> g_pictures;                      // the roll's poses, then the flash's
const uint8_t* g_rom = nullptr;
bool g_good = false;

// The fins: their column, how far from the axis in each of the four drawings (edge-on, in the
// third, they are behind the body), and their shade in each: lit on one side, dark on the other.
struct Fin {
    int x;
    float reach[4];
    Weights shade[4];
};
Weights one(int color)
{
    Weights w{};
    w[color] = 1.0f;
    return w;
}

// Pixels the body reaches from the axis' middle in a column, up (0) or down (1).
float reach(const Drawing& d, int x, int side)
{
    if (!d[7 * W + x])
        return 0.0f;
    const int step = side ? 1 : -1;
    int n = 0;
    while (7 + step * (n + 1) >= 0 && 7 + step * (n + 1) < H && d[(7 + step * (n + 1)) * W + x])
        n++;
    return n + 0.5f;
}

float ease(float t) { return t * t * (3.0f - 2.0f * t); }

void draw_star(const Drawing (&body)[4], int frame, float* out)
{
    Weights grey{};
    grey[1] = grey[2] = 0.5f;
    const Weights lit = one(1), dark = one(2), tan = one(6);
    std::vector<Fin> fins;
    const float places[6][3] = {{3, 2, 2}, {4, 3, 3}, {5, 4, 2}, {6, 5, 3}, {5, 2, 2}, {6, 3, 3}};
    for (const auto& p : places)
        fins.push_back({(int)p[0], {p[1], p[2], 0, p[2]}, {tan, dark, grey, lit}});
    fins.push_back({7, {6, 4, 2, 4}, {one(4), one(3), one(5), one(5)}});
    fins.push_back({7, {4, 2, 1, 2}, {tan, one(4), one(5), one(4)}});

    // The middle of a drawing's 8 frames is its exact pose.
    const float pose = std::fmod((frame + 0.5f) / 8.0f - 0.5f + 4.0f, 4.0f);
    const int k = std::min((int)pose, 3), m = (k + 1) % 4;
    const float t = pose - k, quarter = t * 1.57079633f;
    // Heights turn as a cosine, shades mix evenly, and the body's drawings mix eased.
    const float turn = k == 0 ? 1.0f - std::cos(quarter) : k == 3 ? std::sin(quarter) : t;
    const float mix = ease(t);
    // The eye's end (columns 9 on) stays open as long as the game shows it.
    float eye_mix = mix, eye_turn = turn;
    if (k == 1 || k == 2) {
        const float c = ease(std::clamp(((k == 1 ? t : 1.0f - t) - 0.42f) / 0.5f, 0.0f, 1.0f));
        eye_mix = eye_turn = k == 1 ? c : 1.0f - c;
    }
    for (int x = 1; x <= kSize; x++)
        for (int i = 0; i < H * K; i++) {
            const float y = (i + 0.5f) / K - kAxis;
            Weights w{};
            for (const Fin& f : fins) {
                if (f.x != x)
                    continue;
                const float r = f.reach[k] + (f.reach[m] - f.reach[k]) * turn;
                if (std::abs(y - r) < 0.5f || std::abs(y + r) < 0.5f)
                    for (int c = 0; c < kColors; c++)
                        w[c] = f.shade[k][c] * (1.0f - t) + f.shade[m][c] * t;
            }
            const int side = y >= 0.0f;
            const float from = reach(body[k], x, side), to = reach(body[m], x, side);
            const float high = from + (to - from) * (x >= 9 ? eye_turn : turn), part = x >= 9 ? eye_mix : mix;
            if (high > 0.0f && std::abs(y) < high) {
                w = {};
                for (int n = 0; n < 2; n++) {
                    const int row = std::clamp((int)std::floor(y / high * (n ? to : from) * 0.999f + kAxis), 0, H - 1);
                    const uint8_t c = body[n ? m : k][row * W + x] & 7;
                    if (c)
                        w[c] += n ? part : 1.0f - part;
                }
            }
            float* px = out + ((size_t)(i / K) * kSize + (x - 1)) * kColors;
            for (int c = 0; c < kColors; c++)
                px[c] += w[c] / K;
        }
}

// The flash: its outline goes from one drawing's to the next's (by the distance to each), and its
// yellow and white mix as they change places.
struct Shape {
    std::vector<float> inside;                      // a sample's distance in (+) or out of (-) it
    std::vector<uint8_t> color;                     // the nearest pixel's
};
Shape shape(const Drawing& d)
{
    Shape s;
    s.inside.resize((size_t)W * K * H * K);
    s.color.resize(s.inside.size());
    for (int j = 0; j < H * K; j++)
        for (int i = 0; i < W * K; i++) {
            const float gx = (i + 0.5f) / K, gy = (j + 0.5f) / K;
            float in = 1e9f, off = 1e9f, middle = 1e9f;
            uint8_t color = 0;
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++) {
                    const float cx = std::abs(gx - x - 0.5f), cy = std::abs(gy - y - 0.5f);
                    const float ex = std::max(cx - 0.5f, 0.0f), ey = std::max(cy - 0.5f, 0.0f), e = ex * ex + ey * ey;
                    const uint8_t v = d[y * W + x];
                    (v ? in : off) = std::min(v ? in : off, e);
                    if (v && cx * cx + cy * cy < middle)
                        middle = cx * cx + cy * cy, color = v;
                }
            s.inside[(size_t)j * W * K + i] = std::sqrt(off) - std::sqrt(in);
            s.color[(size_t)j * W * K + i] = color & 7;
        }
    return s;
}

void draw_flash(const Shape (&shapes)[3], int frame, float* out)
{
    const float pose = std::clamp((frame + 0.5f) / 4.0f - 0.5f, 0.0f, 1.999f);
    const int k = (int)pose;
    const float t = pose - k;
    for (int j = 0; j < H * K; j++)
        for (int i = K; i < (kSize + 1) * K; i++) {
            const size_t at = (size_t)j * W * K + i;
            if (shapes[k].inside[at] * (1.0f - t) + shapes[k + 1].inside[at] * t <= 0.0f)
                continue;
            float* px = out + ((size_t)(j / K) * kSize + (i / K - 1)) * kColors;
            px[shapes[k].color[at]] += (1.0f - t) / (K * K);
            px[shapes[k + 1].color[at]] += t / (K * K);
        }
}

bool ready(const uint8_t* rom, size_t size)
{
    if (rom == g_rom)
        return g_good;
    g_rom = rom;
    g_good = false;
    Drawing d[7];
    for (int i = 0; i < 7; i++)
        if (!smooth_enemies::drawing_pixels(rom, size, kStar + i, 9, 8, W, H, d[i].data()))
            return false;
    Drawing body[4];                                // the star without its fins
    for (int i = 0; i < 4; i++) {
        body[i] = d[i];
        for (int y = 0; y < H; y++) {
            for (int x = 3; x <= 6; x++)
                if (i != 2 && std::abs(y - 7) >= 2)
                    body[i][y * W + x] = 0;
            if (std::abs(y - 7) > 2)
                body[i][y * W + 7] = 0;
        }
    }
    const Shape shapes[3] = {shape(d[4]), shape(d[5]), shape(d[6])};
    g_pictures.assign(kPicture * (kRoll + kFlashFrames), 0.0f);
    for (int i = 0; i < kRoll; i++)
        draw_star(body, i, &g_pictures[kPicture * i]);
    for (int i = 0; i < kFlashFrames; i++)
        draw_flash(shapes, i, &g_pictures[kPicture * (kRoll + i)]);
    g_good = true;
    return true;
}
}  // namespace

const float* star(const uint8_t* rom, size_t rom_size, int frame)
{
    return ready(rom, rom_size) ? &g_pictures[kPicture * (frame & (kRoll - 1))] : nullptr;
}

const float* flash(const uint8_t* rom, size_t rom_size, int frame)
{
    return ready(rom, rom_size) ? &g_pictures[kPicture * (kRoll + std::clamp(frame, 0, kFlashFrames - 1))] : nullptr;
}

int lead(int index)                                 // (from the sprites' places in the drawings)
{
    static const int kLead[7] = {1, 3, 5, 3, 0, 0, 0};
    return index >= kStar && index < kStar + 7 ? kLead[index - kStar] : 0;
}

}  // namespace power_star
