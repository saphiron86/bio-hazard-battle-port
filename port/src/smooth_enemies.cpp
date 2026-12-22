// Smooth Animations: see smooth_enemies.h.
//
// A drawing (an animation index, the object's +$26 plus +$28) is read from the ROM as the
// game's sprite builder ($010674) draws it: the long at $1C000 + index * 4 holds the number of
// tiles less one (top byte) and the address of its tiles, which the game copies to VRAM when
// the drawing is first shown (a single tile as it is; more packed, unpacked by $007E22: see
// unpack); the four bytes before that address are its box, and its pieces (4 bytes each: size,
// tile step to the next piece, X and Y from the object) run backwards from there.
//
// Each enemy has its rule (`Kind`): which objects (their code address, +$0A), where their pose
// lies between two drawings (from the object's own words), and how a pose is drawn.
//
// The rail gunner's barrel (code $0096EC, drawings $31B-$321, every 30 degrees from right
// through down to left): its +$44 is the true aim, 0-$8000 for 180 degrees, turned $100 a frame;
// the game shows the nearest drawing. Drawn here: the nearest drawing turned the rest of the way
// about the object's origin (as square pixels doubled three times, EPX, so edges stay sharp),
// the two nearest mixed near the halfway point.
//
// The giant centipede (head $009C92, drawings $34A-$35A; body segments and tail $009DE4, $35B and
// $36C, 17 drawings each, drawings 0 and 16 the two ends of a half turn, the other half the same
// mirrored): the head picks its drawing from its direction (+$44: the table at $009D3A, a 64th of
// a turn each, rounded), and keeps it, with its place, in a ring of 128 frames (8 bytes each, at
// its +$12, written at its +$4A, which goes down 8 a frame); each segment shows the entry at its
// own +$4A, a few frames behind. So the head's pose is exact, from its direction, and a segment's
// is the head's pose of that frame, kept here as the head goes (or, until then, worked out from
// how long the ring holds each drawing). Drawn here: the two drawings either side moved towards
// each other along their motion data (config/smooth_motion.bin, from tools/smooth_motion.py: for
// each pixel, where it goes in the next drawing) and mixed.
//
// The spinning palm trees ($3B5: 0-4 opening, 5-8 the spin, which goes round) and the
// dragonflies' tails ($3A0, 5 drawings of a wave, going round) keep their drawing in the high
// byte of +$28 and how far on in the low byte. The dragonflies' wings ($009BC6, $3A5, 4 drawings)
// follow a flap counter (+$46, 20 frames, up and down). Palms and wings are morphed as the
// centipede; the tail's columns slide to the height between two drawings, both drawings' dashes
// faded into each other there.
//
// The winged worm (head $009F0C, $38D; segments $009FE2/$009FFE/$00A03E, $37D, 16 drawings of
// the see-through wing from up to down): the head turns a phase (+$44) $200 a frame, its wing
// drawing the phase's top 5 bits less 4, up and back down; it keeps the drawing in a ring as the
// centipede's head does, which each segment shows a few frames late. So a segment's pose is the
// head's phase that many frames back. Drawn as layers, as the approved preview: the body (the
// drawings' middle rows, the bare segment $38E above and below) mixed, the wing's outline rows
// matched by their distance from the tip, and the glint on the way down as real see-through
// white, 70% at most.
//
// Stage 7's winged worm ($0158FA head, $0159A6 segments and tail: see worm7) is morphed, its
// wing's dithered greens first blended into see-through colour (soften, morph_soft).
//
// The small enemies that turn (stage 2's homing missile, stage 5's small jellyfish, stage 8's
// two viruses): smooth_turners.inc. Those that flap (the green bats, the last boss's shell flyer's
// tail): smooth_flappers.inc. The squids, the large jellyfish, the worms and the blue drip:
// smooth_crawlers.inc. Stage 4's slime and pink columns: smooth_slime.inc.
//
// The giant bee ($2C3: 0-7 its barrel roll, from the word at +$28, $80 a frame; 8-10 its wings, by
// the count at +$4A, 4 frames each) and stage 2's, which only flies ($2CB: 0-2, the word at +$28 down
// $280 a frame of $300, which is $80 up) are morphed, both rounds without an end.

#include "smooth_enemies.h"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <map>
#include <string>
#include <unordered_map>

#include "vdp.h"
#include "smooth_motion_data.h"

namespace smooth_enemies {
namespace {

bool g_on = false;

uint32_t rom_l(const uint8_t* rom, size_t size, uint32_t a)
{
    return a + 4 <= size ? (uint32_t)rom[a] << 24 | rom[a + 1] << 16 | rom[a + 2] << 8 | rom[a + 3] : 0;
}
uint16_t ram_w(const uint8_t* ram, uint32_t a) { return (uint16_t)(ram[a & 0xFFFF] << 8 | ram[(a + 1) & 0xFFFF]); }

// A drawing as colour indices (0 clear, 1-15), unflipped, with the object's origin at (ox, oy).
struct Indexed {
    int w = 0, h = 0, ox = 0, oy = 0;
    std::vector<uint8_t> px;
    uint8_t at(int x, int y) const { return x >= 0 && y >= 0 && x < w && y < h ? px[(size_t)y * w + x] : 0; }
};

// The game's packing of tiles ($007E22): a word as it is, then a word of 16 flags, top first, then for each flag a
// word as it is (1) or a copy (0): a byte, the distance back in words less 256, and a byte, the
// words to copy less one (0 ends it). Words, high byte first.
std::vector<uint8_t> unpack(const uint8_t* rom, size_t size, uint32_t at, size_t most)
{
    std::vector<uint16_t> out;
    auto word = [&]() -> int {
        if (at + 2 > size)
            return -1;
        const int w = rom[at] << 8 | rom[at + 1];
        at += 2;
        return w;
    };
    int flags = 0, left = 0;
    if (const int first = word(); first >= 0)       // (it starts with a word as it is)
        out.push_back((uint16_t)first);
    while (out.size() < most) {
        if (left == 0) {
            if ((flags = word()) < 0)
                break;
            left = 16;
        }
        const bool literal = flags & 0x8000;
        flags <<= 1;
        left--;
        if (literal) {
            const int w = word();
            if (w < 0)
                break;
            out.push_back((uint16_t)w);
            continue;
        }
        if (at + 2 > size)
            break;
        const int back = 256 - rom[at], count = rom[at + 1];
        at += 2;
        if (count == 0)
            break;
        for (int i = 0; i <= count; i++) {
            const size_t from = out.size() - (size_t)back;
            out.push_back(from < out.size() ? out[from] : 0);
        }
    }
    std::vector<uint8_t> bytes(out.size() * 2);
    for (size_t i = 0; i < out.size(); i++)
        bytes[2 * i] = (uint8_t)(out[i] >> 8), bytes[2 * i + 1] = (uint8_t)out[i];
    return bytes;
}

Indexed read_drawing(const uint8_t* rom, size_t size, int index)
{
    static const int kHalfH[16] = {4, 8, 12, 16, 4, 8, 12, 16, 4, 8, 12, 16, 4, 8, 12, 16};
    static const int kHalfW[16] = {4, 4, 4, 4, 8, 8, 8, 8, 12, 12, 12, 12, 16, 16, 16, 16};
    constexpr int S = 256, C = 128;
    std::vector<uint8_t> canvas((size_t)S * S, 0);
    const uint32_t entry = rom_l(rom, size, 0x1C000 + (uint32_t)(index & 0x3FFF) * 4);
    const uint32_t map = entry & 0xFFFFFF;
    const int tiles = (int)(entry >> 24) + 1;
    Indexed d;
    if (map < 4 + 64 * 4 || map >= size)
        return d;
    const std::vector<uint8_t> art = tiles == 1 ? std::vector<uint8_t>(rom + map, rom + std::min(size, (size_t)map + 32))
                                                : unpack(rom, size, map, (size_t)tiles * 16);
    int tile = 0;
    uint32_t p = map - 4;
    int x0 = S, y0 = S, x1 = 0, y1 = 0;
    for (int piece = 0; piece < 64; piece++) {
        const int dy = (int8_t)rom[p - 1], dx = (int8_t)rom[p - 2];
        const uint8_t sz = rom[p - 4];
        const int8_t next = (int8_t)rom[p - 3];
        p -= 4;
        const int cw = (sz >> 2 & 3) + 1, ch = (sz & 3) + 1;
        const int left = C + dx - kHalfW[sz & 15], top = C + dy - kHalfH[sz & 15];
        for (int cx = 0; cx < cw; cx++)
            for (int cy = 0; cy < ch; cy++) {
                const size_t at = (size_t)((tile + cx * ch + cy) & 0x7FF) * 32;
                if (at + 32 > art.size())
                    continue;
                for (int y = 0; y < 8; y++)
                    for (int x = 0; x < 8; x++) {
                        const uint8_t b = art[at + y * 4 + (x >> 1)];
                        const uint8_t v = x & 1 ? b & 15 : b >> 4;
                        const int X = left + cx * 8 + x, Y = top + cy * 8 + y;
                        if (!v || X < 0 || Y < 0 || X >= S || Y >= S || canvas[(size_t)Y * S + X])
                            continue;                       // (the first piece drawn wins)
                        canvas[(size_t)Y * S + X] = v;
                        x0 = std::min(x0, X), y0 = std::min(y0, Y), x1 = std::max(x1, X + 1), y1 = std::max(y1, Y + 1);
                    }
            }
        if (!next)
            break;
        tile += next;
    }
    if (x1 <= x0)
        return d;
    d.w = x1 - x0, d.h = y1 - y0, d.ox = C - x0, d.oy = C - y0;
    d.px.resize((size_t)d.w * d.h);
    for (int y = 0; y < d.h; y++)
        std::copy_n(&canvas[(size_t)(y0 + y) * S + x0], d.w, &d.px[(size_t)y * d.w]);
    return d;
}

// EPX (Scale2x): twice the size, diagonal edges kept sharp.
Indexed epx(const Indexed& a)
{
    Indexed o;
    o.w = a.w * 2, o.h = a.h * 2, o.ox = a.ox * 2, o.oy = a.oy * 2;
    o.px.resize((size_t)o.w * o.h);
    auto get = [&](int x, int y) { return a.px[(size_t)std::clamp(y, 0, a.h - 1) * a.w + std::clamp(x, 0, a.w - 1)]; };
    for (int y = 0; y < a.h; y++)
        for (int x = 0; x < a.w; x++) {
            const uint8_t e = get(x, y), A = get(x, y - 1), B = get(x + 1, y), C = get(x - 1, y), D = get(x, y + 1);
            uint8_t* r0 = &o.px[(size_t)(2 * y) * o.w + 2 * x];
            uint8_t* r1 = r0 + o.w;
            r0[0] = C == A && C != D && A != B ? A : e;
            r0[1] = A == B && A != C && B != D ? B : e;
            r1[0] = D == C && D != B && C != A ? C : e;
            r1[1] = B == D && B != A && D != C ? D : e;
        }
    return o;
}

// The ROM's drawings, read once, eight times the size (EPX three times).
struct Drawings {
    const uint8_t* rom = nullptr;
    size_t size = 0;
    std::map<int, Indexed> big;
    const Indexed& get(int index)
    {
        auto found = big.find(index);
        if (found != big.end())
            return found->second;
        Indexed d = read_drawing(rom, size, index);
        if (d.w)
            d = epx(epx(epx(d)));
        return big.emplace(index, std::move(d)).first->second;
    }
    std::map<int, Indexed> small;
    const Indexed& native(int index)
    {
        auto found = small.find(index);
        if (found != small.end())
            return found->second;
        return small.emplace(index, read_drawing(rom, size, index)).first->second;
    }
} g_drawings;
constexpr int kBig = 8;                             // texels a game pixel in Drawings::big

// config/smooth_motion.bin: for a pair of drawings (from, to), a box about the origin and, for
// each of its pixels, how far it moves from the one drawing to the other (in steps of `unit`
// pixels: an eighth, or a quarter or half where the moves are large, as the stage 7 worm's wing).
struct Motion {
    int to = 0;
    int left = 0, top = 0, w = 0, h = 0;
    float unit = 1.0f / 8;
    const int8_t* moves = nullptr;                  // Y, X for each pixel, rows top first
};
const std::map<int, Motion>& motions()
{
    static const std::map<int, Motion> all = [] {
        std::map<int, Motion> m;
        const unsigned char* d = kSmoothMotion;
        const size_t size = sizeof kSmoothMotion;
        auto u16 = [&](size_t at) { return (int)(d[at] | d[at + 1] << 8); };
        if (size < 8 || std::string(reinterpret_cast<const char*>(d), 4) != "BHBM" || (u16(4) != 2 && u16(4) != 3))
            return m;
        const size_t head = u16(4) == 2 ? 12 : 14;      // (version 3: each record has its step)
        size_t at = 8;
        for (int n = u16(6); n > 0 && at + head <= size; n--) {
            Motion r;
            const int first = u16(at);
            r.to = u16(at + 2);
            r.left = (int16_t)u16(at + 4), r.top = (int16_t)u16(at + 6), r.w = u16(at + 8), r.h = u16(at + 10);
            if (head == 14)
                r.unit = (float)u16(at + 12) / 8;
            at += head;
            if (at + (size_t)r.w * r.h * 2 > size)
                break;
            r.moves = reinterpret_cast<const int8_t*>(d + at);
            at += (size_t)r.w * r.h * 2;
            m[first] = r;
        }
        return m;
    }();
    return all;
}

enum class Kind { RailGunner, Morph, SoftMorph, Tail, Worm, SerpentHead, SerpentBody, SerpentTail, Plain, Copied, CrabBone, CrabArm,
                  Missile, Jelly, FlyVirus, WalkVirus, Bat, Flyer, Squid, Bell, Curl, Splash, Recoil, Drop, Column };

// An enemy object in the table built: its sprites, where its origin is, and its pose.
struct Shown {
    Kind kind;
    int first_sprite = 0;                           // (table index: the overlay moves as it does)
    std::vector<int> sprites;                       // table indices to hide
    int x = 0, y = 0;                               // the origin, in view pixels
    uint16_t attr = 0;                              // priority, palette, flips
    int drawing = 0;                                // the animation index of its first drawing
    float pose = 0;                                 // in drawings
    int last = 0;                                   // (Morph: its last drawing; Jelly, FlyVirus: the heading; Curl, Splash:
                                                    // the drawings from and to, 32 a step; Recoil: its frame;
                                                    // Drop: see slime::packed; Column: frames since it joined)
    float air = 0, up = 0;                          // (WalkVirus: see turners::hop; Squid: air, the degrees turned;
                                                    // Column: air, the tips from where they join, up, this part)
    uint16_t object = 0;                            // (its RAM address)
    bool under = false;                             // drawn beneath the others (the gunner's body)
};
std::vector<Shown> g_built, g_shown;

// The rail gunner's barrel at pose p (0-6, a drawing every 30 degrees): straight ARGB, w x h
// pixels with the origin at (ox, oy).
struct Picture {
    int w = 0, h = 0, ox = 0, oy = 0;
    bool priority = false;                          // (Copied: its first sprite's)
    std::vector<uint32_t> argb;
};

// Drawing `index` turned `degrees` clockwise about its origin, sampled at pixel (px, py) of a
// picture whose origin is at (ox, oy): the colour index there, 0 for none.
uint8_t turned(const Indexed& d, float c, float s, int px, int py, int ox, int oy)
{
    const float x = px + 0.5f - ox, y = py + 0.5f - oy;
    const float xs = x * c + y * s, ys = -x * s + y * c;
    return d.at((int)std::floor(xs * kBig) + d.ox, (int)std::floor(ys * kBig) + d.oy);
}

Picture rail_gunner(int first, float p, const uint32_t* colors)
{
    // 12 drawings round, one every 30 degrees (p 0-12, 12 being 0 again).
    p = std::fmod(std::fmod(p, 12.0f) + 12.0f, 12.0f);
    const int k = (int)std::floor(p + 0.5f);
    const int o = (int)std::floor(p);
    const float t = p - o;
    // Mixed with the other drawing near the halfway point: its weight up to a half.
    int n = -1;
    float w = 0;
    if (t > 0.3f && t < 0.7f) {
        n = k == o + 1 ? o : o + 1;
        w = std::clamp(k == o + 1 ? (0.7f - t) / 0.4f : (t - 0.3f) / 0.4f, 0.0f, 1.0f) * 0.5f;
    }
    const Indexed& a = g_drawings.get(first + k % 12);
    if (!a.w)
        return {};
    const Indexed* b = n >= 0 ? &g_drawings.get(first + n % 12) : nullptr;
    if (b && !b->w)
        b = nullptr;
    // A square about the origin holding either drawing however it turns.
    auto reach = [](const Indexed& d) {
        const float rx = (float)std::max(d.ox, d.w - d.ox), ry = (float)std::max(d.oy, d.h - d.oy);
        return std::sqrt(rx * rx + ry * ry) / kBig;
    };
    const int r = (int)std::ceil(std::max(reach(a), b ? reach(*b) : 0.0f)) + 1;
    Picture pic;
    pic.w = pic.h = 2 * r, pic.ox = pic.oy = r;
    pic.argb.assign((size_t)pic.w * pic.h, 0);
    const float ta = (p - k) * 30.0f * 3.14159265f / 180.0f, tb = (p - n) * 30.0f * 3.14159265f / 180.0f;
    const float ca = std::cos(ta), sa = std::sin(ta), cb = std::cos(tb), sb = std::sin(tb);
    for (int y = 0; y < pic.h; y++)
        for (int x = 0; x < pic.w; x++) {
            const uint8_t va = turned(a, ca, sa, x, y, pic.ox, pic.oy);
            const uint8_t vb = b ? turned(*b, cb, sb, x, y, pic.ox, pic.oy) : 0;
            const float wa = va ? 1.0f - w : 0.0f, wb = vb ? w : 0.0f;
            if (wa + wb < 0.5f)
                continue;
            const uint32_t A = va ? colors[va] : 0, B = vb ? colors[vb] : 0;
            auto mix = [&](int shift) {
                return (uint32_t)std::lround(((A >> shift & 255) * wa + (B >> shift & 255) * wb) / (wa + wb)) << shift;
            };
            pic.argb[(size_t)y * pic.w + x] = 0xFF000000u | mix(16) | mix(8) | mix(0);
        }
    return pic;
}

// Pose p (0 to last) of a morphed enemy: drawing first + floor(p) and the next (as the motion
// data has it) moved along their motion data towards each other and mixed. Unflipped, w x h with
// the origin at (ox, oy).
Picture morph(int first, int last, float p, const uint32_t* colors)
{
    p = std::clamp(p, 0.0f, (float)last);
    const int i = (int)std::floor(p);
    const float t = p - (float)i;
    const auto& all = motions();
    const auto found = all.find(first + i);
    Picture pic;
    if (found == all.end() || t < 1.0f / 64) {      // (the drawing as it is)
        const Indexed& d = g_drawings.native(first + i);
        pic.w = d.w, pic.h = d.h, pic.ox = d.ox, pic.oy = d.oy;
        pic.argb.resize(d.px.size());
        for (size_t n = 0; n < d.px.size(); n++)
            pic.argb[n] = d.px[n] ? 0xFF000000u | colors[d.px[n]] : 0;
        return pic;
    }
    const Motion& m = found->second;
    const Indexed& a = g_drawings.native(first + i);
    const Indexed& b = g_drawings.native(m.to);
    pic.w = m.w, pic.h = m.h, pic.ox = -m.left, pic.oy = -m.top;
    pic.argb.assign((size_t)m.w * m.h, 0);
    for (int y = 0; y < m.h; y++)
        for (int x = 0; x < m.w; x++) {
            const int8_t* q = m.moves + ((size_t)y * m.w + x) * 2;
            const float my = q[0] * m.unit, mx = q[1] * m.unit;
            const float X = (float)(m.left + x) + 0.5f, Y = (float)(m.top + y) + 0.5f;
            const uint8_t va = a.at((int)std::floor(X - t * mx) + a.ox, (int)std::floor(Y - t * my) + a.oy);
            const uint8_t vb = b.at((int)std::floor(X + (1 - t) * mx) + b.ox, (int)std::floor(Y + (1 - t) * my) + b.oy);
            const float wa = va ? 1.0f - t : 0.0f, wb = vb ? t : 0.0f;
            if (wa + wb < 0.5f)
                continue;
            const uint32_t A = va ? colors[va] : 0, B = vb ? colors[vb] : 0;
            auto mix = [&](int shift) {
                return (uint32_t)std::lround(((A >> shift & 255) * wa + (B >> shift & 255) * wb) / (wa + wb)) << shift;
            };
            pic.argb[(size_t)y * m.w + x] = 0xFF000000u | mix(16) | mix(8) | mix(0);
        }
    return pic;
}

// A drawing in colour (straight RGBA, 0-255), with the checkered dither of colours `soft` (a mask
// of colour indices) blended: those colours, and each pixel with them on 3 of its 4 sides (the gaps
// of a checker, clear or another colour), become the 1-2-1 average of their neighbours among them.
// So a checker of wing and nothing is the wing half seen through, and of two greens their mix.
struct Soft {
    int w = 0, h = 0, ox = 0, oy = 0;
    std::vector<float> rgba;
    const float* at(int x, int y) const
    {
        static const float none[4] = {};
        return x >= 0 && y >= 0 && x < w && y < h ? &rgba[((size_t)y * w + x) * 4] : none;
    }
};
Soft soften(const Indexed& d, const uint32_t* colors, uint16_t soft)
{
    Soft o;
    o.w = d.w, o.h = d.h, o.ox = d.ox, o.oy = d.oy;
    const size_t n = d.px.size();
    std::vector<float> pm(n * 4);                   // (premultiplied)
    for (size_t i = 0; i < n; i++)
        if (const uint8_t v = d.px[i]) {
            const uint32_t c = colors[v];
            pm[i * 4] = (float)(c >> 16 & 255), pm[i * 4 + 1] = (float)(c >> 8 & 255), pm[i * 4 + 2] = (float)(c & 255);
            pm[i * 4 + 3] = 1;
        }
    auto is_soft = [&](int x, int y) { return x >= 0 && y >= 0 && x < d.w && y < d.h && (soft >> d.at(x, y) & 1) && d.at(x, y); };
    std::vector<uint8_t> in(n);
    for (int y = 0; y < d.h; y++)
        for (int x = 0; x < d.w; x++)
            in[(size_t)y * d.w + x] = is_soft(x, y) ||
                                      is_soft(x - 1, y) + is_soft(x + 1, y) + is_soft(x, y - 1) + is_soft(x, y + 1) >= 3;
    std::vector<float> out = pm;
    for (int y = 0; y < d.h; y++)
        for (int x = 0; x < d.w; x++) {
            if (!in[(size_t)y * d.w + x])
                continue;
            float acc[4] = {}, ws = 0;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    const int X = x + dx, Y = y + dy;
                    if (X < 0 || Y < 0 || X >= d.w || Y >= d.h || !in[(size_t)Y * d.w + X])
                        continue;
                    const float k = (float)((dx ? 1 : 2) * (dy ? 1 : 2));
                    for (int c = 0; c < 4; c++)
                        acc[c] += pm[((size_t)Y * d.w + X) * 4 + c] * k;
                    ws += k;
                }
            for (int c = 0; c < 4; c++)
                out[((size_t)y * d.w + x) * 4 + c] = acc[c] / ws;
        }
    o.rgba.resize(n * 4);
    for (size_t i = 0; i < n; i++) {
        const float a = out[i * 4 + 3];
        for (int c = 0; c < 3; c++)
            o.rgba[i * 4 + c] = a > 0 ? out[i * 4 + c] / a : 0;
        o.rgba[i * 4 + 3] = a;
    }
    return o;
}

uint32_t argb_of(const float* c, float alpha)
{
    const uint32_t a = (uint32_t)std::lround(std::clamp(alpha, 0.0f, 1.0f) * 255);
    if (!a)
        return 0;
    auto ch = [&](int i) { return (uint32_t)std::lround(std::clamp(c[i], 0.0f, 255.0f)); };
    return a << 24 | ch(0) << 16 | ch(1) << 8 | ch(2);
}

// As morph, from the softened drawings (see soften): where both drawings have a pixel, colours and
// see-through mixed; the outline where the two together cover half or more, as morph's.
Picture morph_soft(int first, int last, float p, const uint32_t* colors, uint16_t soft)
{
    p = std::clamp(p, 0.0f, (float)last);
    const int i = (int)std::floor(p);
    const float t = p - (float)i;
    const auto& all = motions();
    const auto found = all.find(first + i);
    Picture pic;
    const Soft a = soften(g_drawings.native(first + i), colors, soft);
    if (found == all.end() || t < 1.0f / 64) {
        pic.w = a.w, pic.h = a.h, pic.ox = a.ox, pic.oy = a.oy;
        pic.argb.resize((size_t)a.w * a.h);
        for (size_t n = 0; n < pic.argb.size(); n++)
            pic.argb[n] = argb_of(&a.rgba[n * 4], a.rgba[n * 4 + 3]);
        return pic;
    }
    const Motion& m = found->second;
    const Soft b = soften(g_drawings.native(m.to), colors, soft);
    pic.w = m.w, pic.h = m.h, pic.ox = -m.left, pic.oy = -m.top;
    pic.argb.assign((size_t)m.w * m.h, 0);
    for (int y = 0; y < m.h; y++)
        for (int x = 0; x < m.w; x++) {
            const int8_t* q = m.moves + ((size_t)y * m.w + x) * 2;
            const float my = q[0] * m.unit, mx = q[1] * m.unit;
            const float X = (float)(m.left + x) + 0.5f, Y = (float)(m.top + y) + 0.5f;
            const float* A = a.at((int)std::floor(X - t * mx) + a.ox, (int)std::floor(Y - t * my) + a.oy);
            const float* B = b.at((int)std::floor(X + (1 - t) * mx) + b.ox, (int)std::floor(Y + (1 - t) * my) + b.oy);
            const float wa = A[3] > 0 ? 1.0f - t : 0.0f, wb = B[3] > 0 ? t : 0.0f;
            if (wa + wb < 0.5f)
                continue;
            float c[3];
            for (int k = 0; k < 3; k++)
                c[k] = (A[k] * wa + B[k] * wb) / (wa + wb);
            pic.argb[(size_t)y * m.w + x] = argb_of(c, (A[3] * wa + B[3] * wb) / (wa + wb));
        }
    return pic;
}

// Stage 7's winged worm (head $0158FA, drawings $613-$61A: the wing beating; segments $0159A6,
// $61B-$61E: a leg swinging, and the tail, the same object's drawings 4-5, $61F-$620).
namespace worm7 {
constexpr uint32_t kHeadCode = 0x0158FA, kBodyCode = 0x0159A6;
constexpr int kHead = 0x613, kBody = 0x61B, kTail = 0x61F;
constexpr uint16_t kWing = 1 << 12 | 1 << 13;     // (the wing's two greens, dithered)
// The head's +$44 goes up 2 a frame; the game shows drawing (+$44 >> 4) up to 7, then back down
// (8-15 show 7-0): the pose is the middle of that, held at the two ends.
float head(uint8_t c)
{
    const float t = (float)c / 16;
    return std::clamp(std::min(t, 16 - t) - 0.5f, 0.0f, 7.0f);
}
// A segment's +$4A goes down 8 a frame from $400; the leg shows drawing ($400 - it) / $80 up to 3,
// then back down.
float leg(uint16_t w)
{
    const float u = (float)(0x400 - (w & 0x3FF)) / 0x80;
    return std::clamp(std::min(u, 8 - u) - 0.5f, 0.0f, 3.0f);
}
// The tail shows its two drawings 8 frames each by +$4A (bit 6, mirrored about $200): a sway.
float tail(uint16_t w)
{
    w &= 0x3FF;
    const int m = w >= 0x200 ? w : 0x3F8 - w;
    const float r = (float)(m - 0x200) / 0x40;
    return 0.5f + 0.5f * std::cos(3.14159265f * (r - 0.5f));
}
}  // namespace worm7

// The dragonfly's tail at pose p (0-5, going round): each column at the height between two
// drawings (the middle of its pixels), both drawings' pixels faded into each other there.
Picture tail(int first, float p, const uint32_t* colors)
{
    p = std::fmod(std::fmod(p, 5.0f) + 5.0f, 5.0f);
    const int k = std::min((int)std::floor(p), 4), n = (k + 1) % 5;
    const float t = p - (float)k;
    const Indexed& a = g_drawings.native(first + k);
    const Indexed& b = g_drawings.native(first + n);
    Picture pic;
    if (!a.w || !b.w)
        return pic;
    const int left = std::min(-a.ox, -b.ox), right = std::max(a.w - a.ox, b.w - b.ox);
    const int top = std::min(-a.oy, -b.oy) - 2, bottom = std::max(a.h - a.oy, b.h - b.oy) + 2;
    pic.w = right - left, pic.h = bottom - top, pic.ox = -left, pic.oy = -top;
    std::vector<float> rgb((size_t)pic.w * pic.h * 3, 0.0f), alpha((size_t)pic.w * pic.h, 0.0f);
    // A column X (from the origin) of a drawing: the middle of its pixels' heights.
    auto middle = [](const Indexed& d, int X, float& c) {
        const int x = X + d.ox;
        if (x < 0 || x >= d.w)
            return false;
        int sum = 0, count = 0;
        for (int y = 0; y < d.h; y++)
            if (d.px[(size_t)y * d.w + x])
                sum += y - d.oy, count++;
        if (!count)
            return false;
        c = (float)sum / (float)count;
        return true;
    };
    for (int X = left; X < right; X++) {
        float ca = 0, cb = 0;
        const bool ha = middle(a, X, ca), hb = middle(b, X, cb);
        if (!ha && !hb)
            continue;
        const float c = (ha ? ca : cb) * (1 - t) + (hb ? cb : ca) * t;
        for (int side = 0; side < 2; side++) {
            const Indexed& d = side ? b : a;
            const float weight = side ? t : 1 - t, from = side ? cb : ca;
            if (!(side ? hb : ha) || weight <= 0)
                continue;
            const int x = X + d.ox;
            for (int y = 0; y < d.h; y++) {
                const uint8_t v = d.px[(size_t)y * d.w + x];
                if (!v)
                    continue;
                const int Y = (int)std::lround(c + (float)(y - d.oy) - from) + pic.oy;
                if (Y < 0 || Y >= pic.h)
                    continue;
                const size_t at = (size_t)Y * pic.w + (X - left);
                const float al = alpha[at], na = al + weight * (1 - al);
                for (int ch = 0; ch < 3; ch++) {
                    const float col = (float)(colors[v] >> (16 - 8 * ch) & 255);
                    rgb[at * 3 + ch] = (rgb[at * 3 + ch] * al + col * weight * (1 - al)) / na;
                }
                alpha[at] = na;
            }
        }
    }
    pic.argb.assign((size_t)pic.w * pic.h, 0);
    for (size_t at = 0; at < pic.argb.size(); at++)
        if (alpha[at] > 0)
            pic.argb[at] = (uint32_t)std::lround(alpha[at] * 255) << 24 | (uint32_t)std::lround(rgb[at * 3]) << 16 |
                           (uint32_t)std::lround(rgb[at * 3 + 1]) << 8 | (uint32_t)std::lround(rgb[at * 3 + 2]);
    return pic;
}

// The dragonfly's wings from the flap counter (0-19): at each drawing's middle on the way up and
// down, eased into the two ends.
float wing_pose(int c)
{
    static const float knots[7][2] = {{-0.5f, 0}, {2.5f, 1}, {4.5f, 2}, {7.5f, 3}, {11.5f, 2}, {15.5f, 1}, {19.5f, 0}};
    for (int n = 0; n < 6; n++) {
        const float a = knots[n][0], b = knots[n + 1][0], p = knots[n][1], q = knots[n + 1][1];
        if (c >= a && c <= b) {
            float t = ((float)c - a) / (b - a);
            if (p == 0 || p == 3 || q == 0 || q == 3)
                t = t * t * (3 - 2 * t);
            return p + (q - p) * t;
        }
    }
    return 0;
}

// The worm's wing. Numbers about the drawings as the preview measured them, on the drawings
// mirrored (as the worms are shown): rows and columns from the origin.
namespace worm {
constexpr int kFirst = 0x37D, kBare = 0x38E, kX0 = -10;     // (kX0: the wing's first column)
const float kTip[16] = {-32, -29, -25, -21, -16, -12, -8, -3, 3, 8, 12, 16, 21, 25, 29, 32};  // tip's row
const float kRoot[16] = {-4, -4, -4, -4, -4, -4, -4, -2, 3, 4, 4, 4, 4, 4, 4, 4};              // where it leaves the body
const float kDotted[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 21, 16.5f, 4, 3};               // the glint from
const float kSolid[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 21, 25, 16.5f, 3};               // solid from

struct Row {
    float lo, li, ri, ro;                           // the left wall's outer and inner edge, the right's
    uint8_t left, right;                            // their colours
};

// The colour index at (x, y) from the origin, of drawing `index` mirrored.
uint8_t at(int index, int x, int y)
{
    const Indexed& d = g_drawings.native(index);
    return d.at(-1 - x + d.ox, y + d.oy);
}

// The wing's outline, row by row from the tip.
const std::vector<Row>& profile(int k)
{
    static std::map<std::pair<const uint8_t*, int>, std::vector<Row>> cache;
    auto& out = cache[{g_drawings.rom, k}];
    if (!out.empty())
        return out;
    const int step = k < 8 ? 1 : -1;
    for (int y = k < 8 ? (int)kTip[k] : (int)kTip[k] - 1; k < 8 ? y < -11 : y > 7; y += step) {
        uint8_t r[21];
        int lo = -1, ro = -1;
        for (int x = 0; x < 21; x++) {
            r[x] = at(kFirst + k, kX0 + x, y);
            if (r[x] > 1) {
                if (lo < 0)
                    lo = x;
                ro = x + 1;
            }
        }
        if (lo < 0)
            break;
        int li = lo, ri = ro;
        while (li < ro && r[li] > 1)
            li++;
        while (ri > li && r[ri - 1] > 1)
            ri--;
        Row row{(float)lo, (float)li, (float)ri, (float)ro, r[lo], r[ro - 1]};
        if (li >= ri)
            row.li = row.ri = (lo + ro) / 2.0f;
        out.push_back(row);
    }
    return out;
}

Row row(int k, int s)
{
    k = k < 8 ? std::min(k, 4) : std::max(k, 10);
    const auto& p = profile(k);
    if (s < (int)p.size())
        return p[(size_t)s];
    const uint8_t c = k < 8 ? 7 : 9;
    return {5, 6, 14, 15, c, c};
}

// The body of drawing k: its middle rows, the bare segment's above and below.
uint8_t body(int k, int x, int y)
{
    if (y <= -5 || y >= 4 || (k == 15 && y == 3 && x >= -4 && x < 4))
        return at(kBare, x, y);
    return at(kFirst + k, x, y);
}

// From the phase: -0.5 (up) to 15.5 (down) and back, as the game rounds it to drawings.
float pose(uint16_t phase)
{
    const float v = std::fmod(phase / 2048.0f - 4 + 64, 32.0f);
    return v < 16 ? v - 0.5f : 31.5f - v;
}

// Slowing into each end, where the game holds the drawing.
float ease(float p)
{
    if (p < 0.5f)
        return (p + 0.5f) * (p + 0.5f) / 2;
    if (p > 14.5f)
        return 15 - (15.5f - p) * (15.5f - p) / 2;
    return p;
}

Picture draw(float p, const uint32_t* colors)
{
    constexpr int N = 128, C = 64;
    p = std::clamp(p, 0.0f, 15.0f);
    const int k = std::min((int)p, 14), n = k + 1;
    const float t = p - (float)k;
    std::vector<float> rgb((size_t)N * N * 3, 0.0f), alpha((size_t)N * N, 0.0f);
    auto put = [&](int x, int y, float r, float g, float b, float a) {
        const size_t i = (size_t)(y + C) * N + (x + C);
        rgb[i * 3] = r, rgb[i * 3 + 1] = g, rgb[i * 3 + 2] = b, alpha[i] = a;
    };
    auto ch = [](uint32_t c, int n) { return (float)(c >> (16 - 8 * n) & 255); };
    for (int y = -C; y < C; y++)
        for (int x = -C; x < C; x++) {
            const uint8_t a = body(k, x, y), b = body(n, x, y);
            if (a || b)
                put(x, y, ch(colors[a], 0) * (1 - t) + ch(colors[b], 0) * t, ch(colors[a], 1) * (1 - t) + ch(colors[b], 1) * t,
                    ch(colors[a], 2) * (1 - t) + ch(colors[b], 2) * t, 1);
        }
    if (k != 7) {
        const bool up = k < 7;
        const float tip = kTip[k] * (1 - t) + kTip[n] * t, root = kRoot[k] * (1 - t) + kRoot[n] * t;
        for (int Y = -C; Y < C; Y++) {
            const float y = (float)Y + 0.5f;
            if (up ? !(tip <= y && y < root) : !(root <= y && y < tip))
                continue;
            const int s = (int)(up ? y - tip : tip - y);
            const Row a = row(k, s), b = row(n, s);
            const float e[4] = {a.lo * (1 - t) + b.lo * t, a.li * (1 - t) + b.li * t, a.ri * (1 - t) + b.ri * t,
                                a.ro * (1 - t) + b.ro * t};
            int q[4];
            for (int i = 0; i < 4; i++)
                q[i] = (int)std::lround(kX0 + e[i]);
            if (q[1] >= q[2])
                q[1] = q[2] = (int)std::floor((q[0] + q[3]) / 2.0);
            if (!up && k >= 12) {                       // the glint: see-through white, clear to 70%
                const float dt = kDotted[k] * (1 - t) + kDotted[n] * t, wt = kSolid[k] * (1 - t) + kSolid[n] * t;
                const float mid = (dt + wt) / 2, len = std::max(wt - dt, 3.0f);
                float v = std::clamp((y - mid) / len + 0.5f, 0.0f, 1.0f);
                v = v * v * (3 - 2 * v);
                if (k == 14)
                    v = std::max(v, (t - 0.75f) * 4);
                v *= 0.7f;
                for (int x = q[1]; x < q[2]; x++) {
                    if (x < -C || x >= C)
                        continue;
                    const size_t i = (size_t)(Y + C) * N + (x + C);
                    const float al = alpha[i], na = v + al * (1 - v);
                    if (na <= 0)
                        continue;
                    for (int c = 0; c < 3; c++)
                        rgb[i * 3 + c] = (252 * v + rgb[i * 3 + c] * al * (1 - v)) / na;
                    alpha[i] = na;
                }
            }
            const uint32_t L[2] = {colors[a.left], colors[b.left]}, R[2] = {colors[a.right], colors[b.right]};
            for (int side = 0; side < 2; side++) {
                const uint32_t* c = side ? R : L;
                const int from = side ? q[2] : q[0], to = side ? q[3] : q[1];
                for (int x = std::max(from, -C); x < std::min(to, C); x++)
                    put(x, Y, ch(c[0], 0) * (1 - t) + ch(c[1], 0) * t, ch(c[0], 1) * (1 - t) + ch(c[1], 1) * t,
                        ch(c[0], 2) * (1 - t) + ch(c[1], 2) * t, 1);
            }
        }
    }
    // Cropped to what is drawn, and mirrored back to the drawings' own way round.
    int x0 = N, y0 = N, x1 = 0, y1 = 0;
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++)
            if (alpha[(size_t)y * N + x] > 0)
                x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x + 1), y1 = std::max(y1, y + 1);
    Picture pic;
    if (x1 <= x0)
        return pic;
    pic.w = x1 - x0, pic.h = y1 - y0, pic.ox = C - x0, pic.oy = C - y0;
    pic.argb.resize((size_t)pic.w * pic.h);
    for (int y = 0; y < pic.h; y++)
        for (int x = 0; x < pic.w; x++) {
            const size_t i = (size_t)(y + y0) * N + (x + x0);
            pic.argb[(size_t)y * pic.w + x] =
                alpha[i] > 0 ? (uint32_t)std::lround(alpha[i] * 255) << 24 | (uint32_t)std::lround(rgb[i * 3]) << 16 |
                                   (uint32_t)std::lround(rgb[i * 3 + 1]) << 8 | (uint32_t)std::lround(rgb[i * 3 + 2])
                             : 0;
        }
    for (int y = 0; y < pic.h; y++)
        std::reverse(pic.argb.begin() + (ptrdiff_t)y * pic.w, pic.argb.begin() + (ptrdiff_t)(y + 1) * pic.w);
    pic.ox = pic.w - pic.ox;
    return pic;
}
}  // namespace worm

#include "smooth_serpent.inc"
#include "smooth_crab.inc"
#include "smooth_turners.inc"
#include "smooth_flappers.inc"
#include "smooth_crawlers.inc"
#include "smooth_slime.inc"

// Each object in the game's list ($A5E2 on, linked at +4, $A5A6 of them).
template <typename F> void each_object(const uint8_t* ram, F f)
{
    uint16_t o = 0xA5E2;
    for (int left = ram_w(ram, 0xA5A6), guard = 0; left > 0 && guard < 1024; guard++) {
        o = ram_w(ram, o + 4);
        if (!ram_w(ram, o))
            continue;
        left--;
        f(o, ((uint32_t)ram_w(ram, o + 0x0A) << 16 | ram_w(ram, o + 0x0C)) & 0xFFFFFF);
    }
}

// The worms' heads this table: by ring, the head's ring entry and phase.
struct WormHead {
    int at = 0;
    uint16_t phase = 0;
};

// Mirrored as the game flips a sprite (a pixel X from the origin to -1 - X).
void flip(Picture& pic, bool across, bool down)
{
    if (across) {
        for (int y = 0; y < pic.h; y++)
            std::reverse(pic.argb.begin() + (ptrdiff_t)y * pic.w, pic.argb.begin() + (ptrdiff_t)(y + 1) * pic.w);
        pic.ox = pic.w - pic.ox;
    }
    if (down) {
        for (int y = 0; y < pic.h / 2; y++)
            std::swap_ranges(pic.argb.begin() + (ptrdiff_t)y * pic.w, pic.argb.begin() + (ptrdiff_t)(y + 1) * pic.w,
                             pic.argb.begin() + (ptrdiff_t)(pic.h - 1 - y) * pic.w);
        pic.oy = pic.h - pic.oy;
    }
}

// The centipede head's poses, by its ring (RAM address) and ring entry, with the drawing word the
// game kept there (to know an entry is still the one seen).
struct HeadPoses {
    float pose[128] = {};
    uint16_t word[128] = {};
    bool seen[128] = {};
};
std::map<uint16_t, HeadPoses> g_heads;

// The head's pose (0-16) from its direction, as $009CF8 picks its drawing, between the two nearest
// of the table's 64; -1 if the table has no drawing there.
float head_pose(const uint8_t* rom, size_t size, uint16_t direction)
{
    auto entry = [&](int n) -> int {
        const uint32_t a = 0x9D3A + (uint32_t)(n & 63) * 2;
        return a + 2 <= size ? rom[a] << 8 | rom[a + 1] : 0;
    };
    const float f = direction / 1024.0f;
    const int n = (int)std::floor(f);
    const int A = entry(n), B = entry(n + 1);
    if ((A & 255) == (B & 255) && std::abs((A >> 8) - (B >> 8)) == 1)
        return (float)(A >> 8) + (f - (float)n) * (float)((B >> 8) - (A >> 8));
    return (float)(entry((int)std::floor(f + 0.5f)) >> 8);
}

// A segment's pose when the head's isn't known: from the runs of the same drawing in the ring
// (the game shows the nearest drawing, so each run spans a drawing's half to the next half).
float ring_pose(const uint8_t* ram, uint16_t ring, int at)
{
    auto word = [&](int k) { return ram_w(ram, (uint32_t)ring + (uint32_t)((at + 8 * k) & 0x3FF) + 4); };
    const uint16_t d = word(0);
    int older = 0, newer = 0;
    while (older < 40 && word(older + 1) == d)
        older++;
    while (newer < 40 && word(-newer - 1) == d)
        newer++;
    const float t = ((float)older + 0.5f) / (float)(older + newer + 1);
    const int D = d >> 8;
    const uint16_t o = word(older + 1), n = word(-newer - 1);
    const bool o_ok = (o & 255) == (d & 255) && (o >> 8) != D, n_ok = (n & 255) == (d & 255) && (n >> 8) != D;
    if (o_ok && n_ok && o == n)                     // a turning point
        return (float)D + 0.5f * (1.0f - std::fabs(2 * t - 1)) * ((o >> 8) < D ? 1.0f : -1.0f);
    int step = n_ok ? (n >> 8) - D : o_ok ? D - (o >> 8) : 0;
    step = std::clamp(step, -1, 1);
    return (float)D - 0.5f * (float)step + t * (float)step;
}

// Sprites `sprites` (table indices) as the game shows them, from the sprite table and tiles in
// VRAM, with every sprite behind them that they overlap (a picture lies behind every sprite, so
// those would come in front): a picture placed on the view (ox, oy: its top left, in view
// pixels). `hide` gets the sprites it holds.
Picture copied(const Vdp& vdp, const std::vector<int>& sprites, std::vector<int>& hide)
{
    const bool h40 = vdp.reg[12] & 0x01;
    const int table = h40 ? (vdp.reg[5] & 0x7E) << 9 : (vdp.reg[5] & 0x7F) << 9;
    auto word = [&](int at) { return vdp.vram[at & 0xFFFF] << 8 | vdp.vram[(at + 1) & 0xFFFF]; };
    struct Entry { int x, y, cw, ch; uint16_t attr; };
    // Front first is the link order, from sprite 0 (not the order in the table).
    int rank[80];
    std::fill(rank, rank + 80, -1);
    for (int n = 0, r = 0; r < 80 && rank[n] < 0; r++) {
        rank[n] = r;
        n = vdp.vram[(table + n * 8 + 3) & 0xFFFF] & 0x7F;
        if (!n || n >= 80)
            break;
    }
    auto entry = [&](int n) {
        const int at = table + n * 8;
        Entry e;
        e.y = (word(at) & 0x3FF) - 128;
        const int size = vdp.vram[(at + 2) & 0xFFFF];
        e.cw = (size >> 2 & 3) + 1, e.ch = (size & 3) + 1;
        e.attr = (uint16_t)word(at + 4);
        e.x = (word(at + 6) & 0x1FF) - 128;
        return e;
    };
    std::vector<int> order;
    int last = -1;
    for (int n : sprites)
        if (n >= 0 && n < 80 && rank[n] >= 0)
            order.push_back(n), last = std::max(last, rank[n]);
    int x0 = INT_MAX, y0 = INT_MAX, x1 = INT_MIN, y1 = INT_MIN;
    for (int n : order) {
        const Entry e = entry(n);
        x0 = std::min(x0, e.x), y0 = std::min(y0, e.y);
        x1 = std::max(x1, e.x + e.cw * 8), y1 = std::max(y1, e.y + e.ch * 8);
    }
    for (int n = 0; n < 80; n++)                    // (those behind, overlapping)
        if (rank[n] > last && std::find(order.begin(), order.end(), n) == order.end()) {
            const Entry e = entry(n);
            if (e.x < x1 && e.x + e.cw * 8 > x0 && e.y < y1 && e.y + e.ch * 8 > y0)
                order.push_back(n);
        }
    std::sort(order.begin(), order.end(), [&](int a, int b) { return rank[a] < rank[b]; });
    std::vector<Entry> entries;
    for (int n : order) {
        const Entry e = entry(n);
        entries.push_back(e);
        x0 = std::min(x0, e.x), y0 = std::min(y0, e.y);
        x1 = std::max(x1, e.x + e.cw * 8), y1 = std::max(y1, e.y + e.ch * 8);
    }
    hide = order;
    Picture pic;
    if (entries.empty())
        return pic;
    pic.w = x1 - x0, pic.h = y1 - y0, pic.ox = x0, pic.oy = y0;
    pic.priority = (entries[0].attr & 0x8000) != 0;
    pic.argb.assign((size_t)pic.w * pic.h, 0);
    for (const Entry& e : entries) {
        const int line = (e.attr >> 13) & 3;
        const bool hf = e.attr & 0x0800, vf = e.attr & 0x1000;
        for (int y = 0; y < e.ch * 8; y++)
            for (int x = 0; x < e.cw * 8; x++) {
                const int sx = hf ? e.cw * 8 - 1 - x : x, sy = vf ? e.ch * 8 - 1 - y : y;
                const int tile = ((e.attr & 0x7FF) + (sx >> 3) * e.ch + (sy >> 3)) & 0x7FF;
                const uint8_t b = vdp.vram[(tile * 32 + (sy & 7) * 4 + ((sx & 7) >> 1)) & 0xFFFF];
                const int v = sx & 1 ? b & 15 : b >> 4;
                uint32_t& out = pic.argb[(size_t)(e.y - y0 + y) * pic.w + (e.x - x0 + x)];
                if (v && !out)                      // (the first sprite drawn wins)
                    out = 0xFF000000u | vdp.shown_color(line * 16 + v);
            }
    }
    return pic;
}

std::unordered_map<uint64_t, Picture> g_pictures;  // (see draw)
struct LastPicture { uint64_t key; int drawing; uint32_t seen; };
std::map<uint16_t, LastPicture> g_last_pictures;   // (each object's, by its RAM address)
uint32_t g_draws = 0;
size_t g_turn = 0;                                  // (whose new picture is made first)

// BHB_SMOOTH_TIME=1 or --smooth-time (testing): the time spent here, building and drawing, printed every 300 frames
// that drew something: the mean and the longest frame.
struct Timing {
    bool on = std::getenv("BHB_SMOOTH_TIME") != nullptr;
    double frame_ms = 0, sum_ms = 0, max_ms = 0;
    int frames = 0, pictures = 0;
    void frame_done(int drawn)
    {
        if (drawn) {
            if (frame_ms > 3)
                std::fprintf(stderr, "smooth time: a long frame, %.3f ms, %d pictures\n", frame_ms, drawn);
            frames++;
            pictures += drawn;
            sum_ms += frame_ms;
            max_ms = std::max(max_ms, frame_ms);
            if (frames == 300)
                report();
        }
        frame_ms = 0;
    }
    void report()
    {
        if (frames)
            std::fprintf(stderr, "smooth time: %d frames, %.1f pictures, mean %.3f ms, longest %.3f ms\n",
                         frames, double(pictures) / frames, sum_ms / frames, max_ms);
        frames = pictures = 0;
        sum_ms = max_ms = 0;
    }
    ~Timing() { report(); }
} g_timing;

struct Timed {
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    ~Timed()
    {
        if (g_timing.on)
            g_timing.frame_ms +=
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    }
};

}  // namespace

void set_timing(bool on) { g_timing.on = on; }

bool drawing_pixels(const uint8_t* rom, size_t size, int index, int left, int up, int w, int h, uint8_t* out)
{
    const Indexed d = read_drawing(rom, size, index);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            out[y * w + x] = d.at(x - left + d.ox, y - up + d.oy);
    return !d.px.empty();
}

bool drawing_stats(const uint8_t* rom, size_t size, int index, int count[16], float& cx, float& cy, int& w, int& h,
                   float* left)
{
    const Indexed d = read_drawing(rom, size, index);
    std::fill(count, count + 16, 0);
    if (d.px.empty())
        return false;
    double sx = 0, sy = 0;
    int n = 0;
    for (int y = 0; y < d.h; y++)
        for (int x = 0; x < d.w; x++)
            if (const uint8_t v = d.at(x, y)) {
                count[v]++;
                sx += x, sy += y, n++;
            }
    cx = n ? float(sx / n + 0.5 - d.ox) : 0.0f;
    cy = n ? float(sy / n + 0.5 - d.oy) : 0.0f;
    w = d.w, h = d.h;
    if (left)
        *left = float(-d.ox);
    return n > 0;
}

void set_enabled(bool on)
{
    g_on = on;
    if (!on)
        clear();
}

bool enabled() { return g_on; }

void clear()
{
    g_built.clear();
    g_shown.clear();
    g_heads.clear();
    crab::g_tracks.clear();
    turners::clear();
    slime::clear();
    g_pictures.clear();
    g_last_pictures.clear();
}

void table_built(const uint8_t* ram, const uint8_t* rom, size_t rom_size, const std::vector<uint16_t>& owners,
                 int first, int count)
{
    Timed timed;
    g_built.clear();
    if (!g_on)
        return;
    if (g_drawings.rom != rom || g_drawings.size != rom_size) {
        g_drawings = {};
        g_drawings.rom = rom;
        g_drawings.size = rom_size;
    }
    std::map<uint16_t, WormHead> worm_heads;        // (by ring)
    const int camera_x = (int16_t)ram_w(ram, 0xF22A), camera_y = (int16_t)ram_w(ram, 0xF22E);
    struct CrabNow {
        uint16_t obj, word;
        int base, y;                                // (y: on the screen now)
    };
    std::vector<CrabNow> crab_now;
    crab::g_frame++;
    each_object(ram, [&](uint16_t o, uint32_t c) {
        const int base = (int16_t)ram_w(ram, o + 0x26);
        if (c == 0x009F0C && base == 0x38D)
            worm_heads[ram_w(ram, o + 0x12)] = {ram_w(ram, o + 0x4A) & 0x3FF, ram_w(ram, o + 0x44)};
        if (crab::part(base)) {
            int x = (int16_t)ram_w(ram, o + 0x2C), y = (int16_t)ram_w(ram, o + 0x30);
            if (!(ram[o] & 2))                      // (placed on the screen: to the level)
                x += camera_x, y += camera_y;
            crab::State st;
            st.x = x, st.y = y, st.drawing = base + ram[(o + 0x28) & 0xFFFF], st.flips = ram_w(ram, o) & 0x7800;
            st.base = base, st.code = c;
            crab::record(o, st);
            crab_now.push_back({o, ram_w(ram, o), base, y - camera_y});
        }
    });
    crab::forget_old();
    turners::next_table();
    slime::next_table();
    std::map<uint16_t, size_t> found;               // object -> g_built
    for (int n = first; n < count && (size_t)(n - first) < owners.size(); n++) {
        const uint16_t obj = owners[(size_t)(n - first)];
        auto it = found.find(obj);
        if (it != found.end()) {
            g_built[it->second].sprites.push_back(n);
            continue;
        }
        const uint32_t code = ((uint32_t)ram_w(ram, obj + 0x0A) << 16 | ram_w(ram, obj + 0x0C)) & 0xFFFFFF;
        int base = (int16_t)ram_w(ram, obj + 0x26);
        const int drawing = ram[(obj + 0x28) & 0xFFFF];
        const uint16_t word = ram_w(ram, obj);
        int move_y = 0;                             // (shown this much lower than it is)
        Shown s;
        if (code == 0x0096EC && base == 0x31B && drawing <= 11 && !(word & 0x1800)) {
            // The barrel's drawing is ((aim + $AAA) * 12) >> 16: twelve round, from straight down.
            s.kind = Kind::RailGunner;
            s.pose = (float)ram_w(ram, obj + 0x44) / 0x1555;
            if (std::fabs(std::fmod(s.pose - drawing + 18.0f, 12.0f) - 6.0f) > 0.75f)
                continue;                           // (not the drawing it shows: left as it is)
        } else if (code == 0x0095DC && base == 0x31A) {
            // The gunner's body, copied from its sprites as they are, beneath the barrel's picture:
            // the barrel's sprite lay in front of it, and a picture lies behind every sprite.
            s.kind = Kind::Copied;
            s.under = true;
        } else if ((code == 0x009C92 && base == 0x34A) || (code == 0x009DE4 && (base == 0x35B || base == 0x36C))) {
            if (drawing > 16)
                continue;
            const uint16_t ring = ram_w(ram, obj + 0x12);
            const int at = ram_w(ram, obj + 0x4A) & 0x3FF;
            const uint16_t kept = ram_w(ram, (uint32_t)ring + (uint32_t)at + 4);
            HeadPoses& h = g_heads[ring];
            if (code == 0x009C92) {
                s.pose = head_pose(rom, rom_size, ram_w(ram, obj + 0x44));
                h.pose[at >> 3] = s.pose, h.word[at >> 3] = kept, h.seen[at >> 3] = true;
            } else {
                s.pose = h.seen[at >> 3] && h.word[at >> 3] == kept ? h.pose[at >> 3] : ring_pose(ram, ring, at);
            }
            if (std::fabs(s.pose - drawing) > 0.75f)
                continue;
            s.kind = Kind::Morph;
            s.last = 16;
        } else if (base == 0x3B5 && drawing <= 8 &&
                   (code == 0x00A884 || code == 0x00A898 || code == 0x00A8F0 || code == 0x00A91A)) {
            s.pose = (float)ram_w(ram, obj + 0x28) / 256;
            if ((int)s.pose != drawing)
                continue;
            if (s.pose >= 5)                            // (the spin, 5-8, goes round)
                s.pose = 5 + std::fmod(s.pose - 5, 4.0f);
            s.kind = Kind::Morph;
            s.last = 9;
        } else if (code == 0x009BC6 && base == 0x3A5 && drawing <= 3) {
            s.pose = wing_pose(ram_w(ram, obj + 0x46) % 20);
            if (std::fabs(s.pose - drawing) > 1)
                continue;
            s.kind = Kind::Morph;
            s.last = 3;
        } else if (base == worm::kFirst && drawing <= 15 && !ram[(obj + 0x29) & 0xFFFF] &&
                   (code == 0x009FE2 || code == 0x009FFE || code == 0x00A03E)) {
            const auto head = worm_heads.find(ram_w(ram, obj + 0x12));
            if (head == worm_heads.end())
                continue;
            const int behind = (((ram_w(ram, obj + 0x4A) & 0x3FF) - head->second.at) & 0x3FF) / 8;
            const float p = worm::pose((uint16_t)(head->second.phase - behind * 0x200));
            if (std::fabs(p - drawing) > 0.75f)
                continue;
            s.pose = worm::ease(p);
            s.kind = Kind::Worm;
        } else if ((code == 0x008C8A && base == serpent::kHead && drawing <= 7) ||
                   ((code == 0x008D26 || code == 0x008D42) &&
                    ((base == serpent::kBody && drawing <= 9 && !ram[(obj + 0x29) & 0xFFFF]) ||
                     (base == serpent::kTail && drawing <= 3 && ram[(obj + 0x29) & 0xFFFF])))) {
            // (the phase: the head's own; the others', the head's kept in the ring)
            const uint16_t phase = base == serpent::kHead
                                       ? ram_w(ram, obj + 0x44)
                                       : ram_w(ram, (uint32_t)ram_w(ram, obj + 0x12) + (uint32_t)(ram_w(ram, obj + 0x4A) & 0x3FF) + 4);
            int turn;
            if (base == serpent::kHead)
                s.pose = (float)phase / 8192 - 0.5f, turn = 8, s.kind = Kind::SerpentHead;
            else if (base == serpent::kBody)
                s.pose = (float)((2u * phase) & 0xFFFF) / 0x199A - 0.5f, turn = 10, s.kind = Kind::SerpentBody;
            else
                s.pose = 3.5f - std::fmod((float)phase / 4096, 4.0f), turn = 4, s.kind = Kind::SerpentTail;
            s.pose = std::fmod(s.pose + (float)turn, (float)turn);
            const float off = std::fabs(std::fmod(s.pose - (float)drawing + 1.5f * (float)turn, (float)turn) - 0.5f * (float)turn);
            if (off > 0.75f)
                continue;
        } else if (crab::part(base) && crab::g_tracks.count(obj)) {
            const crab::Glide g = crab::shown(crab::g_tracks[obj]);
            const crab::State& now = g.t >= 0.5f ? g.b : g.a;
            const int x = (int)std::lround(g.x()) - camera_x, y = (int)std::lround(g.y()) - camera_y;
            s.x = x, s.y = y;
            s.attr = (uint16_t)(((word & 0xE000) ^ (ram[0xF11C] ? 0x8000 : 0)) | (now.flips & 0x1800));
            s.first_sprite = n;
            s.object = obj;
            s.sprites.push_back(n);
            if (base == crab::kLeg) {
                s.kind = Kind::CrabBone;
                s.pose = std::round(crab::leg_angle(g) * 2) / 2;
                s.attr = (uint16_t)((s.attr & 0xE000) | (word & 0x1800));
            } else if (g.a.code == 0x00AD9C && g.a.base == crab::kArm && g.b.base == crab::kArm) {
                s.kind = Kind::CrabArm;
                const int pa = g.a.drawing - crab::kArm;
                int pb = g.b.drawing - crab::kArm;
                if (pb < pa)
                    pb += 6;
                s.pose = std::round(((float)pa + (float)(pb - pa) * g.t) * 6) / 6;
                s.attr = (uint16_t)((s.attr & 0xE000) | (word & 0x1800));
            } else {
                s.kind = Kind::Plain;
                s.drawing = now.drawing;
            }
            found[obj] = g_built.size();
            g_built.push_back(std::move(s));
            continue;
        } else if ((code == worm7::kHeadCode && base == worm7::kHead && drawing <= 7) ||
                   (code == worm7::kBodyCode && base == worm7::kBody && drawing <= 5)) {
            int shown = drawing;
            if (code == worm7::kHeadCode)
                s.pose = worm7::head(ram[(obj + 0x44) & 0xFFFF]), s.last = 7;
            else if (drawing <= 3)
                s.pose = worm7::leg(ram_w(ram, obj + 0x4A)), s.last = 3;
            else
                s.pose = worm7::tail(ram_w(ram, obj + 0x4A)), s.last = 1, shown -= 4;
            if (std::fabs(s.pose - (float)shown) > 0.51f)
                continue;                           // (not the drawing it shows: left as it is)
            s.pose = std::round(s.pose * 32) / 32;  // (the pictures kept: a few per drawing)
            s.kind = code == worm7::kHeadCode ? Kind::SoftMorph : Kind::Morph;
            if (code == worm7::kBodyCode && drawing >= 4)
                base = worm7::kTail;
        } else if (base == turners::kMissile && drawing <= 11) {
            const uint16_t heading = ram_w(ram, obj + 0x44);
            if ((heading * 12u) >> 16 != (unsigned)drawing)
                continue;
            s.pose = turners::course(obj, heading);
            s.kind = Kind::Missile;
        } else if ((base == turners::kJelly && drawing <= 24) || (base == turners::kFly && drawing <= 14)) {
            const int count = ram_w(ram, obj + 0x4A);
            const bool jelly = base == turners::kJelly;
            if (count >= (jelly ? turners::kPulse : 12))
                continue;
            s.last = ram_w(ram, obj + 0x44);
            const turners::Direction dir = turners::direction(s.last);
            if (dir.drawing + 5 * (jelly ? turners::pulse_drawing(count) : count / 4) != drawing ||
                dir.fx != ((word & 0x0800) != 0) || dir.fy != ((word & 0x1000) != 0))
                continue;
            s.pose = jelly ? turners::pulse(count) : std::fmod(((float)count - 1.5f) / 4 + 3, 3.0f);
            s.kind = jelly ? Kind::Jelly : Kind::FlyVirus;
        } else if (base == turners::kWalk && drawing <= 5) {
            turners::hop(obj, ram_w(ram, obj + 0x28), ram_w(ram, obj + 0x4A), s.pose, s.air, s.up);
            s.kind = Kind::WalkVirus;
        } else if ((base == 0x2C3 && drawing <= 10) || (base == 0x2CB && drawing <= 2)) {
            const int count = ram_w(ram, obj + 0x4A);
            const bool bee = base == 0x2C3, roll = bee && drawing <= 7;
            if (bee && !roll && (count >= 12 || count / 4 != drawing - 8))
                continue;
            const float turn = roll ? 8.0f : 3.0f;  // (each drawing in the middle of the time it shows)
            s.pose = bee && !roll ? ((float)count - 1.5f) / 4 : (float)ram_w(ram, obj + 0x28) / 256 - 0.25f;
            s.pose = std::fmod(s.pose + turn, turn);
            s.last = (int)turn;
            s.kind = Kind::Morph;
            if (!roll)
                base = 0x2CB;
        } else if (base == flappers::kBat && drawing <= 11) {
            s.pose = flappers::flap(code, ram_w(ram, obj + 0x4A), drawing);
            if (s.pose < 0)
                continue;
            s.last = drawing / 6;                   // (seen from the side, or the front)
            s.kind = Kind::Bat;
        } else if ((base == flappers::kFlyer || base == flappers::kCityFlyer) && drawing <= 4) {
            const int count = ram_w(ram, obj + 0x4A);
            if (count / 4 != drawing)
                continue;
            s.pose = std::fmod(((float)count - 1.5f) / 4 + 5, 5.0f);
            s.kind = Kind::Flyer;
        } else if (base == crawlers::kDiver && drawing <= 27) {
            const int heading = ram_w(ram, obj + 0x44);
            s.pose = crawlers::dive_stroke(ram_w(ram, obj + 0x4A), heading, drawing);
            if (s.pose < 0)
                continue;
            const float degrees = (float)(heading - 0x8000) / 0x1000 * 22.5f;
            const int tilt = std::clamp((int)std::lround(degrees / 22.5f), 0, 3);
            s.air = std::round((degrees - (float)tilt * 22.5f) * 2) / 2;
            base = crawlers::kTilts + (3 - tilt) * 4;
            s.kind = Kind::Squid;
        } else if (base == crawlers::kLevel && drawing <= 3) {
            s.pose = crawlers::level_stroke(ram_w(ram, obj + 0x4A), drawing);
            if (s.pose < 0)
                continue;
            s.last = 3;
            s.kind = Kind::Morph;
        } else if (base == crawlers::kBell && drawing == 0) {
            s.pose = crawlers::bell_pulse(ram_w(ram, obj + 0x4A));
            s.kind = Kind::Bell;
        } else if (base == crawlers::kBell && drawing == 8 && code == 0x011AF6) {
            const uint16_t bell = ram_w(ram, obj + 0x14);
            move_y = crawlers::skirt_move(crawlers::bell_pulse(ram_w(ram, bell + 0x4A)));
            base = crawlers::kSkirt;
            s.kind = Kind::Plain;
        } else if (base == crawlers::kWorm && drawing <= 29) {
            const crawlers::Bend b = crawlers::bend(code == 0x00BFBE, ram_w(ram, obj + 0x4A), ram_w(ram, obj + 0x4C), drawing);
            if (b.from < 0)
                continue;
            s.last = b.from * 32 + b.to;
            s.pose = b.t;
            s.kind = Kind::Curl;
        } else if (base == crawlers::kDrip && drawing <= 7 && code == crawlers::kDripCode) {
            const int frame = crawlers::drip_frame(ram_w(ram, obj + 0x4A));
            if (frame < 0)
                continue;
            s.pose = crawlers::drip(frame);
            if (std::fabs(s.pose - (float)drawing) > 1)
                continue;
            s.last = 7;
            s.kind = Kind::Morph;
        } else if (base == crawlers::kDrip && drawing >= 8 && drawing <= 14) {
            const int frame = crawlers::drip_frame(ram_w(ram, (uint32_t)ram_w(ram, obj + 0x4C) + 0x4A));
            if (frame < 1 || frame >= 0x56 || rom[0xBDC8 + frame] != drawing)
                continue;
            const int before = rom[0xBDC8 + frame - 1];
            if (before != 0xFF && before != drawing) {
                s.last = before * 32 + drawing;
                s.kind = Kind::Splash;
            } else {
                base += drawing;
                s.kind = Kind::Plain;
            }
        } else if (base == slime::kSac && drawing <= 7 && code == slime::kSacCode) {
            const int count = ram_w(ram, obj + 0x4A), frame = count ? count - 1 : 128;
            if (frame > 128 || (frame < 128 ? rom[0xC084 + frame / 4] : 0) != drawing)
                continue;
            const slime::Drip d = slime::drip(rom + 0xC084, frame);
            s.pose = d.pose;
            s.last = d.back >= 0 ? d.back : 8;
            s.kind = d.back >= 0 ? Kind::Recoil : Kind::Morph;
        } else if (base == slime::kDrop && drawing <= 10) {
            // Let go by a sac: the sac shows its last drawing, $34 above.
            bool let_go = false;
            if (!slime::g_drops.count(obj))
                each_object(ram, [&](uint16_t o, uint32_t c) {
                    let_go |= c == slime::kSacCode && ram[(o + 0x28) & 0xFFFF] == 7 && ram_w(ram, o + 0x2C) == ram_w(ram, obj + 0x2C) &&
                              std::abs((int16_t)(ram_w(ram, obj + 0x30) - ram_w(ram, o + 0x30)) - slime::kHang) <= 2;
                });
            const slime::Drop& d = slime::track(obj, ram_w(ram, obj + 0x28), (word & 0x0800) != 0, let_go);
            s.last = slime::packed(d);
            s.pose = slime::share(d);
            s.kind = Kind::Drop;
        } else if (base == slime::kColumn && (drawing <= 2 || drawing == 5 || drawing == 8)) {
            const uint16_t tip = ram_w(ram, obj + 0x14);        // (the upper half's)
            if (!ram_w(ram, tip) || ram_w(ram, tip + 0x26) != slime::kColumn)
                continue;
            const bool joined = ram[(tip + 0x23) & 0xFFFF] != 0;
            const int tip_y = (int16_t)ram_w(ram, tip + 0x30), meet = (int16_t)ram_w(ram, tip + 0x36) + camera_y;
            const int join = joined ? tip_y : meet + 8, y = (int16_t)ram_w(ram, obj + 0x30);
            s.last = joined ? std::max(ram_w(ram, tip + 0x4A) - 8, 1) : 0;
            s.air = joined ? 8.0f : (float)(join - tip_y);
            base = slime::kColumn;
            if (s.last < 3 && (drawing >= 5 || y == join)) {    // (a tip: until 2 frames after they join, touching)
                const bool upper = obj == tip, touch = joined || tip_y >= meet;
                if (joined)
                    move_y = upper ? -8 : 8;
                base += (upper ? 5 : 8) - (touch ? 1 : 0);
            } else if (drawing >= 5) {
                continue;
            }
            s.up = (float)(y + move_y - join);
            s.pose = (float)(ram_w(ram, 0xF1EE) & 255);
            s.kind = Kind::Column;
        } else if (base == 0x3A0 && drawing <= 4) {
            s.pose = (float)ram_w(ram, obj + 0x28) / 256;
            if ((int)s.pose != drawing)
                continue;
            s.kind = Kind::Tail;
        } else {
            continue;
        }
        int x = (int16_t)ram_w(ram, obj + 0x2C), y = (int16_t)ram_w(ram, obj + 0x30);
        if (ram[obj & 0xFFFF] & 2)
            x -= (int16_t)ram_w(ram, 0xF22A), y -= (int16_t)ram_w(ram, 0xF22E);
        s.x = x, s.y = y + move_y;
        s.attr = (uint16_t)((word & 0xF800) ^ (ram[0xF11C] ? 0x8000 : 0));
        if (s.kind == Kind::Jelly || s.kind == Kind::FlyVirus)
            s.attr &= 0xE000;                       // (its picture is turned the way it heads)
        s.drawing = base;
        s.object = obj;
        s.first_sprite = n;
        s.sprites.push_back(n);
        found[obj] = g_built.size();
        g_built.push_back(std::move(s));
    }
    // The crab-walker's legs as chains: on each side, the lower bone (the shin) turned to reach
    // from its foot to the knee at the end of the bone above (the thigh), and drawn under it.
    for (int side = 0; side < 2; side++) {
        std::vector<CrabNow> legs;
        const CrabNow* foot = nullptr;
        for (const CrabNow& c : crab_now)
            if (((c.word & 0x0800) != 0) == (side != 0)) {
                if (c.base == crab::kLeg)
                    legs.push_back(c);
                else if (c.base == crab::kFoot && !foot)
                    foot = &c;
            }
        if (legs.size() != 2 || !foot)
            continue;
        std::sort(legs.begin(), legs.end(), [](const CrabNow& a, const CrabNow& b) { return a.y < b.y; });
        const CrabNow &thigh = legs[0], &shin = legs[1];
        const crab::Glide tg = crab::shown(crab::g_tracks[thigh.obj]), fg = crab::shown(crab::g_tracks[foot->obj]);
        float ball[2];
        crab::leg_vector(crab::kBall, crab::leg_angle(tg), thigh.word, ball);
        const float kx = tg.x() + ball[0], ky = tg.y() + ball[1];
        const float want = std::atan2(ky - fg.y(), kx - fg.x());
        float best = 1e9f, angle = 0;
        for (float a = -20; a < 130; a += 0.5f) {
            float b[2], e[2];
            crab::leg_vector(crab::kBall, a, shin.word, b);
            crab::leg_vector(crab::kEnd, a, shin.word, e);
            float d = std::atan2(b[1] - e[1], b[0] - e[0]) - want;
            d = std::fabs(std::fmod(std::fmod(d + 3.14159265f, 6.2831853f) + 6.2831853f, 6.2831853f) - 3.14159265f);
            if (d < best)
                best = d, angle = a;
        }
        const auto si = found.find(shin.obj), ti = found.find(thigh.obj);
        if (si == found.end())
            continue;
        Shown& sh = g_built[si->second];
        crab::leg_vector(crab::kBall, angle, shin.word, ball);
        sh.x = (int)std::lround(kx - ball[0]) - camera_x, sh.y = (int)std::lround(ky - ball[1]) - camera_y;
        sh.pose = angle;
        if (ti != found.end() && ti->second > si->second) {     // (the thigh drawn over it)
            const size_t from = ti->second, to = si->second;
            Shown t = std::move(g_built[from]);
            g_built.erase(g_built.begin() + (ptrdiff_t)from);
            g_built.insert(g_built.begin() + (ptrdiff_t)to, std::move(t));
            for (auto& f : found)
                if (f.second >= to && f.second < from)
                    f.second++;
            ti->second = to;
        }
    }
    std::stable_partition(g_built.begin(), g_built.end(), [](const Shown& s) { return !s.under; });
}

void table_sent()
{
    g_shown = g_built;
}

void draw(Vdp& vdp);

void apply(Vdp& vdp)
{
    if (g_timing.on) {
        {
            Timed timed;
            draw(vdp);
        }
        g_timing.frame_done((int)vdp.overlays.size());
    } else
        draw(vdp);
}

void draw(Vdp& vdp)
{
    vdp.overlays.clear();
    vdp.hidden_sprites.clear();
    if (!g_on || g_shown.empty())
        return;
    vdp.hidden_sprites.assign(80, 0);
    // The poses repeat (the worm's and serpent's phases take 128 values), so each picture is made
    // once for its pose and colours and kept. A new pose costs up to a millisecond (the serpent's),
    // and a part first seen, or a shoal of jellyfish, brings many: past 2 ms of them in a frame,
    // the rest show their last picture this frame (or, with none, the game's own sprite), and are
    // the first to get a new one in the next.
    const auto started = std::chrono::steady_clock::now();
    if (g_pictures.size() >= 1024)                  // (a few MB at most: hit flashes add colours)
        g_pictures.clear();
    g_draws++;
    auto kept = [](const Shown& s) { return s.kind != Kind::Plain && s.kind != Kind::Copied && s.kind != Kind::Column; };
    std::vector<uint64_t> keys(g_shown.size(), 0);
    auto palette = [&](const Shown& s, uint32_t* colors) {
        const int line = (s.attr >> 13) & 3;
        for (int i = 0; i < 16; i++)
            colors[i] = vdp.shown_color(line * 16 + i);
    };
    bool late = false;
    const size_t first = g_turn % g_shown.size();
    for (size_t j = 0; j < g_shown.size(); j++) {
        const size_t at = (first + j) % g_shown.size();
        const Shown& s = g_shown[at];
        if (!kept(s))
            continue;
        uint32_t colors[16];
        palette(s, colors);
        uint64_t key = 1469598103934665603ull;
        auto mix = [&](uint64_t v) { key = (key ^ v) * 1099511628211ull; };
        uint32_t pose_bits;
        std::memcpy(&pose_bits, &s.pose, 4);
        mix((uint64_t)s.kind), mix(s.drawing), mix((uint64_t)s.last), mix(pose_bits);
        mix((uint64_t)std::lround(s.air * 9)), mix((uint64_t)std::lround(s.up * 64));
        for (uint32_t c : colors)
            mix(c);
        keys[at] = key;
        if (late || g_pictures.count(key))
            continue;
        if (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count() > 2.0) {
            late = true;
            g_turn = at;
            continue;
        }
        Picture pic;
        switch (s.kind) {
        case Kind::RailGunner: pic = rail_gunner(s.drawing, s.pose, colors); break;
        case Kind::Morph: pic = morph(s.drawing, s.last, s.pose, colors); break;
        case Kind::SoftMorph: pic = morph_soft(s.drawing, s.last, s.pose, colors, worm7::kWing); break;
        case Kind::Tail: pic = tail(s.drawing, s.pose, colors); break;
        case Kind::Worm: pic = worm::draw(s.pose, colors); break;
        case Kind::SerpentHead: pic = serpent::picture(serpent::head(s.pose, colors)); break;
        case Kind::SerpentBody: pic = serpent::picture(serpent::body(s.pose, colors)); break;
        case Kind::SerpentTail: pic = serpent::picture(serpent::tail(s.pose, colors)); break;
        case Kind::CrabBone: pic = crab::bone(s.pose, colors); break;
        case Kind::CrabArm: pic = crab::arm(s.pose, colors); break;
        case Kind::Missile: pic = turners::missile(s.pose, colors); break;
        case Kind::Jelly: pic = turners::jelly(s.last, s.pose, colors); break;
        case Kind::FlyVirus: pic = turners::fly(s.last, s.pose, colors); break;
        case Kind::WalkVirus: pic = turners::walk(s.pose, s.air, s.up, colors); break;
        case Kind::Bat: pic = flappers::bat(s.last, s.pose, colors); break;
        case Kind::Flyer: pic = flappers::flyer(s.drawing, s.pose, colors); break;
        case Kind::Squid: pic = crawlers::squid(s.drawing, s.pose, s.air, colors); break;
        case Kind::Bell: pic = crawlers::bell(s.pose, colors); break;
        case Kind::Curl: pic = crawlers::worm(s.last >> 5, s.last & 31, s.pose, colors); break;
        case Kind::Splash: pic = crawlers::splash(s.last >> 5, s.last & 31, colors); break;
        case Kind::Recoil: pic = slime::recoil(s.last, colors); break;
        case Kind::Drop: pic = slime::drop(s.last, s.pose, colors); break;
        default: break;
        }
        g_pictures[key] = std::move(pic);
    }
    for (size_t at = 0; at < g_shown.size(); at++) {
        const Shown& s = g_shown[at];
        Picture pic;
        if (kept(s)) {
            auto found = g_pictures.find(keys[at]);
            LastPicture& last = g_last_pictures[s.object];
            if (found != g_pictures.end())
                last = {keys[at], s.drawing, g_draws};
            else if (last.drawing == s.drawing && last.seen + 1 == g_draws) {
                last.seen = g_draws;
                found = g_pictures.find(last.key);
            }
            if (found == g_pictures.end())
                continue;
            pic = found->second;
        } else if (s.kind == Kind::Copied) {
            std::vector<int> hide;
            pic = copied(vdp, s.sprites, hide);
            Vdp::Overlay o;
            if (!pic.w)
                continue;
            o.x = pic.ox, o.y = pic.oy, o.w = pic.w, o.h = pic.h;
            o.priority = pic.priority;
            o.sprite = s.first_sprite;
            o.argb = std::move(pic.argb);
            vdp.overlays.push_back(std::move(o));
            for (int n : hide)
                vdp.hidden_sprites[(size_t)n] = 1;
            continue;
        } else if (s.kind == Kind::Column) {        // (never the same twice: quick, and not kept)
            uint32_t colors[16];
            palette(s, colors);
            pic = slime::column(s.drawing, s.up, s.air, s.last, (int)s.pose, colors);
        } else {
            uint32_t colors[16];
            palette(s, colors);
            const Indexed& d = g_drawings.native(s.drawing);
            pic.w = d.w, pic.h = d.h, pic.ox = d.ox, pic.oy = d.oy;
            pic.argb.resize(d.px.size());
            for (size_t i = 0; i < d.px.size(); i++)
                pic.argb[i] = d.px[i] ? 0xFF000000u | colors[d.px[i]] : 0;
        }
        flip(pic, s.attr & 0x0800, s.attr & 0x1000);
        if (!pic.w)
            continue;
        Vdp::Overlay o;
        o.x = s.x - pic.ox;
        o.y = s.y - pic.oy;
        o.w = pic.w;
        o.h = pic.h;
        o.priority = (s.attr & 0x8000) != 0;
        o.sprite = s.first_sprite;
        o.argb = std::move(pic.argb);
        vdp.overlays.push_back(std::move(o));
        for (int n : s.sprites)
            if (n >= 0 && n < 80)
                vdp.hidden_sprites[(size_t)n] = 1;
    }
    if (g_last_pictures.size() > 256)               // (objects long gone)
        std::erase_if(g_last_pictures, [](const auto& e) { return e.second.seen + 60 < g_draws; });
}

}  // namespace smooth_enemies
