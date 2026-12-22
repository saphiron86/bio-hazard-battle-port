#include "scenery.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>

#include "smooth_enemies.h"

namespace scenery {
namespace {

constexpr float kTurn = 6.28318531f;

// The drawings' palettes, as the game has them while the creatures are there (not always loaded).
constexpr uint32_t kSnake[16] = {0, 0xFFFFFF, 0x000000, 0x00FF00, 0xFFFF00, 0xFF6D00, 0xFF0000, 0x6D0000,
                                 0x00FFFF, 0x002400, 0x6D4824, 0xB69148, 0xFFDA6D, 0xB6B600, 0x6D0091, 0x000000};
constexpr uint32_t kBomber[16] = {0, 0xFFFFFF, 0x000000, 0xFF916D, 0xB64824, 0x6D2424, 0xB6DAFF, 0x6DB6DA,
                                  0x249191, 0x242400, 0x484824, 0x91916D, 0xB6B691, 0xFF4800, 0x484848, 0x919191};
constexpr uint32_t kTentacle[16] = {0, 0xFFFFFF, 0x000000, 0xFF916D, 0xB64824, 0x6D2424, 0xB6DAFF, 0x6DB6DA,
                                    0x249191, 0x48B648, 0x249124, 0x246D24, 0x004800, 0x002400, 0x000000, 0x000000};

// A drawing, shrunk: each pixel the average of those it covers, colours times cover.
struct Small {
    int w = 0, h = 0;
    float ox = 0, oy = 0;                           // the object's origin in it
    std::vector<float> px;                          // R, G, B, A, 0-1
};

const Small& small(const uint8_t* rom, size_t rom_size, int drawing, bool flip_x, bool flip_y, float size, const uint32_t palette[16],
                   float gain, float most)
{
    static std::map<std::tuple<int, int, int, int>, Small> made;
    const auto [at, fresh] = made.try_emplace({drawing, flip_x + 2 * flip_y, (int)std::lround(size * 1000), (int)std::lround(gain * 1000)});
    Small& s = at->second;
    if (!fresh)
        return s;
    constexpr int kBox = 192, kMid = kBox / 2;
    std::vector<uint8_t> full((size_t)kBox * kBox);
    if (!smooth_enemies::drawing_pixels(rom, rom_size, drawing, kMid, kMid, kBox, kBox, full.data()))
        return s;
    int x0 = kBox, y0 = kBox, x1 = 0, y1 = 0;
    for (int y = 0; y < kBox; y++)
        for (int x = 0; x < kBox; x++)
            if (full[(size_t)y * kBox + x])
                x0 = std::min(x0, x), x1 = std::max(x1, x + 1), y0 = std::min(y0, y), y1 = std::max(y1, y + 1);
    if (x1 <= x0)
        return s;
    const int w = x1 - x0, h = y1 - y0;
    s.w = std::max(1, (int)std::lround(w * size)), s.h = std::max(1, (int)std::lround(h * size));
    s.ox = (flip_x ? x1 - kMid : kMid - x0) * size, s.oy = (flip_y ? y1 - kMid : kMid - y0) * size;
    s.px.assign((size_t)s.w * s.h * 4, 0.0f);
    const float sx = (float)w / s.w, sy = (float)h / s.h;
    for (int y = 0; y < s.h; y++)
        for (int x = 0; x < s.w; x++) {
            float* o = &s.px[((size_t)y * s.w + x) * 4];
            for (int v = (int)(y * sy); v < h && v < (y + 1) * sy; v++)
                for (int u = (int)(x * sx); u < w && u < (x + 1) * sx; u++) {
                    const float part = (std::min((x + 1) * sx, u + 1.0f) - std::max(x * sx, (float)u))
                                     * (std::min((y + 1) * sy, v + 1.0f) - std::max(y * sy, (float)v)) / (sx * sy);
                    const int c = full[(size_t)(y0 + (flip_y ? h - 1 - v : v)) * kBox + x0 + (flip_x ? w - 1 - u : u)] & 15;
                    if (!c || part <= 0)
                        continue;
                    for (int k = 0; k < 3; k++)
                        o[k] += part * std::min((palette[c] >> (16 - 8 * k) & 255) * gain, most) / 255.0f;
                    o[3] += part;
                }
        }
    return s;
}

// `s` over the picture's part `part`, its origin at (x, y). In the towers' part, a map's place: it
// wraps, as the plane does, which shows the map's columns `held` to `held` + 511 at most.
void stamp(Picture& p, int part, const Small& s, float x, float y, float cover, float level, int held = 0)
{
    const int left = (int)std::lround(x - s.ox), top = (int)std::lround(y - s.oy);
    for (int v = 0; v < s.h; v++) {
        int row = top + v;
        if (part ? false : row < 0 || row >= Picture::kSky)
            continue;
        row = part ? Picture::kSky + (row & 511) : row;
        bool drawn = false;
        for (int u = 0; u < s.w; u++) {
            const float* c = &s.px[((size_t)v * s.w + u) * 4];
            const int col = part ? (left + u) & 511 : left + u + Picture::kLeft;
            if (part && (left + u < held || left + u >= held + 512))
                continue;
            if (c[3] <= 0 || col < 0 || col >= Picture::kW)
                continue;
            uint8_t* o = (uint8_t*)&p.px[(size_t)row * Picture::kW + col];
            const float under = 1.0f - c[3] * cover;
            for (int k = 0; k < 4; k++)
                o[k] = (uint8_t)std::min(255.0f, o[k] * under + c[k] * cover * (k < 3 ? level : 1.0f) * 255.0f + 0.5f);
            drawn = true;
        }
        if (drawn)
            p.from[part] = std::min(p.from[part], row), p.to[part] = std::max(p.to[part], row + 1);
    }
}

// The game's chain snake ($008FC0 head, $009084 links): the head weaves and surges, turning towards a
// point 1.4 degrees a frame at most; each link is where the head was so many frames ago.
struct Place {
    float x, y;
    uint16_t angle;
};
struct Way {
    int until;
    float x, y;
};
struct Snake {
    float size, cover;                              // (the farther, the more of the sky's colour)
    int start;                                      // its frame in the group
    float x, y;
    uint16_t heading;
    Way way[3];                                     // the points it homes on in turn; then it flies on
};
constexpr int kEdge = 88;                           // past the widest picture's sides
constexpr int kLater = 90;
constexpr Snake kSnakes[3] = {                      // (the farthest first)
    {0.3f, 0.9f * 0.38f, 420, 320 + kEdge, 34, 0x8000, {{330 + 2 * kLater, 200, 45}, {520 + 2 * kLater, 140, 20}, {640 + 2 * kLater, 140, -30}}},
    {0.4f, 0.9f * 0.44f, 200, -kEdge, 80, 0x0000, {{240 + kLater, 120, 35}, {430 + kLater, 215, 90}, {600 + kLater, 240, 20}}},
    {0.5f, 0.9f * 0.5f, 0, 320 + kEdge, 50, 0x8000, {{230 + kLater, 185, 90}, {400 + kLater, 90, 30}, {560 + kLater, 150, 100}}},
};
constexpr int kTrail = 1500, kGroup = 2400;         // a snake's frames; a group's, with the quiet after it
constexpr int kLinks = 17;
constexpr int link_delay(int i) { return i < 14 ? 6 * (i + 1) : i == 14 ? 89 : i == 15 ? 93 : 96; }

const std::vector<Place>& trail(int which)
{
    static std::vector<Place> made[3];
    std::vector<Place>& t = made[which];
    if (!t.empty())
        return t;
    const Snake& s = kSnakes[which];
    float x = s.x / s.size, y = s.y / s.size;
    uint16_t heading = s.heading, c = 0;
    for (int i = 0; i < kTrail; i++) {
        for (const Way& w : s.way)
            if (i < w.until) {
                const float want = std::atan2(w.y / s.size - y, w.x / s.size - x) / kTurn * 65536;
                const int16_t d = (int16_t)(((uint16_t)(int)std::lround(want) + 0x800 & 0xF000) - heading);
                heading += d > 0 ? 0x100 : d < 0 ? -0x100 : 0;
                break;
            }
        c += 0x200;
        int weave = c & 0x3FFF;
        weave = weave < 0x2000 ? weave : 0x4000 - weave;
        const uint16_t a = (uint16_t)(heading + weave - 0x1000);
        int v = c >> 8 & 0x7F;
        v = v < 0x40 ? v : 0x80 - v;
        const float speed = (v + 0x40) / 64.0f;
        x += speed * std::cos(a / 65536.0f * kTurn), y += speed * std::sin(a / 65536.0f * kTurn);
        t.push_back({x * s.size, y * s.size, a});
    }
    return t;
}

void swarm(Picture& p, const uint8_t* rom, size_t rom_size, int ticks, float level, float there, float down)
{
    const int f = ticks % kGroup;
    const bool mirrored = ticks / kGroup % 2;       // (every other group from the other side)
    if (f >= 620 && f < 1250) {
        float x = 320 + kEdge - (f - 620) * 0.8f;
        stamp(p, 0, small(rom, rom_size, 0x30B + f / 8 % 3, mirrored, false, 0.22f, kBomber, 1, 255), mirrored ? 319 - x : x,
              20 + 4 * std::sin(f / 20.0f) + down, 0.9f * 0.45f * there, level);
    }
    for (int n = 0; n < 3; n++) {
        const Snake& s = kSnakes[n];
        const int now = f - s.start;
        const std::vector<Place>& t = trail(n);
        for (int j = kLinks - 1; j >= -1; j--) {
            const int at = now - (j < 0 ? 0 : link_delay(j));
            if (at < 0 || at >= kTrail)
                continue;
            Place q = t[at];
            if (mirrored)
                q.x = 319 - q.x, q.angle = (uint16_t)(0x8000 - q.angle);
            if (q.x < -kEdge - 20 || q.x > 320 + kEdge + 20 || q.y + down < -30 || q.y + down > Picture::kSky + 30)
                continue;
            // Its drawing for the direction: 5 of them for a quarter turn, flipped for the rest.
            const int dir = (uint16_t)(q.angle + 0x800) >> 12;
            const int turned = dir & 7, d = turned <= 4 ? turned : 8 - turned;
            const bool fx = dir >= 4 && dir < 12, fy = dir >= 8;
            const bool tail = j >= 14;
            const Small& m = small(rom, rom_size, tail ? 0x2FC + j - 14 : (j < 0 ? 0x2F2 : 0x2F7) + d, !tail && fx, !tail && fy, s.size, kSnake, 1, 255);
            stamp(p, 0, m, q.x, q.y + down, s.cover * there, level);
        }
    }
}

// The tentacles: 8 pieces 12 pixels apart. The root swings, each link has the angle the one before it
// had 8 frames ago ($01A35A, $01A420). By the tower's own place on the far map: two sets of four.
struct Root {
    int x, y;                                       // from the tower's column; the map's row
    int phase;
    float aim, size;                                // degrees, -90 up
};
constexpr Root kRoots[2][4] = {{{0, 380, 0, -140, 0.5f}, {-3, 396, 50, -190, 0.5f}, {-1, 388, 95, -165, 0.4f}, {39, 416, 25, -50, 0.45f}},
                               {{0, 279, 20, -150, 0.5f}, {3, 288, 80, -200, 0.4f}, {-2, 378, 60, -160, 0.5f}, {35, 313, 0, -40, 0.45f}}};
constexpr struct {
    int x, set;
} kTowers[7] = {{4521, 1}, {5033, 0}, {5801, 1}, {6057, 0}, {6441, 0}, {7081, 1}, {7593, 0}};

void tentacles(Picture& p, const uint8_t* rom, size_t rom_size, int ticks, float level, float there, int far_x)
{
    for (int n = 0; n < 7; n++) {
        if (kTowers[n].x < far_x - 180 || kTowers[n].x > far_x + 540)
            continue;
        for (const Root& r : kRoots[kTowers[n].set]) {
            const int f = ticks + n * 37;
            const auto angle = [&](int j) {
                const int g = f - 8 * j;
                return r.aim + 14 * std::sin((g + 3 * r.phase) / 512.0f * kTurn) + 45 * std::cos((g + r.phase) / 128.0f * kTurn);
            };
            float x[8], y[8];
            x[0] = (float)(kTowers[n].x + r.x), y[0] = (float)r.y;
            for (int j = 1; j < 8; j++) {
                x[j] = x[j - 1], y[j] = y[j - 1];
                for (int k : {j - 1, j}) {
                    const float a = angle(k) / 360 * kTurn;
                    x[j] += 6 * r.size * std::cos(a), y[j] += 6 * r.size * std::sin(a);
                }
            }
            for (int j = 7; j >= 0; j--) {
                const float a = angle(j) / 360;
                const int s = (int)((a - std::floor(a)) * 32 + 0.5f) & 31;
                const int d = s < 8 ? s : s < 16 ? 16 - s : s < 24 ? s - 16 : 32 - s;
                const float dark = j == 0 ? 0.4f : j == 1 ? 0.7f : 1.0f;    // (out of the dark of the hole)
                stamp(p, 1, small(rom, rom_size, 0x33D + d, s >= 8 && s < 24, s >= 16, r.size, kTentacle, 1.7f * dark, 235), x[j], y[j], there, level, far_x - 80);
            }
        }
    }
}

}  // namespace

const Picture* stage2(const uint8_t* rom, size_t rom_size, int ticks, float level, int cam_x, int cam_y, int far_x)
{
    static Picture made[6];                         // (one being built, sent and shown at a time, and spare)
    static uint32_t serial = 0;
    const float there = std::clamp((14900 - cam_x) / 200.0f, 0.0f, 1.0f);  // (none at the boss)
    if (level <= 0.01f || there <= 0)
        return nullptr;
    Picture& p = made[++serial % 6];
    p.serial = serial;
    for (int n = 0; n < 2; n++) {
        if (p.to[n] > p.from[n])
            std::fill(p.px.begin() + (size_t)p.from[n] * Picture::kW, p.px.begin() + (size_t)p.to[n] * Picture::kW, 0u);
        p.from[n] = Picture::kH, p.to[n] = 0;
    }
    // (As the camera climbs, the sky's creatures sink half as far.)
    swarm(p, rom, rom_size, ticks, level, there, (312 - cam_y) * 0.5f);
    tentacles(p, rom, rom_size, ticks, level, there, far_x);
    return p.to[0] > p.from[0] || p.to[1] > p.from[1] ? &p : nullptr;
}

}  // namespace scenery
