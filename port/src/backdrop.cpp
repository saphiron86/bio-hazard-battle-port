// See backdrop.h. The pictures are worked out in tones (a colour's place in the light-to-dark ramp
// it belongs to), not colours; every filter is masked, so tones never cross from one thing (sky,
// mountain, hull) into another.
#include "backdrop.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <thread>

namespace backdrop {
namespace {

// ---- The level maps (main.cpp, "Widescreen's strips from the level map") ----

struct Rom {
    const uint8_t* p;
    size_t size;
    int b(uint32_t a) const { return a < size ? p[a] : 0; }
    int w(uint32_t a) const { return b(a) << 8 | b(a + 1); }
};

// A 32-pixel chunk's 256 words, in 4 columns of 64 rows (sub_007E58).
void chunk(const Rom& rom, uint32_t map, int x, uint16_t* out)
{
    std::memset(out, 0, 256 * sizeof(uint16_t));
    if (x >= rom.w(map))
        return;
    uint32_t a = map + rom.w(map + 2 + (x >> 4));
    int n = 0, bits = 0, flags = 0;
    out[n++] = (uint16_t)rom.w(a);
    a += 2;
    while (n < 256) {
        if (bits == 0)
            flags = rom.w(a), a += 2, bits = 16;
        const bool literal = flags & 0x8000;
        flags = flags << 1 & 0xFFFF;
        bits--;
        if (literal) {
            out[n++] = (uint16_t)rom.w(a);
            a += 2;
            continue;
        }
        const int back = rom.b(a) - 256, count = rom.b(a + 1);
        a += 2;
        if (count == 0)
            break;
        for (int i = 0; i <= count && n < 256; i++, n++)
            out[n] = n + back >= 0 ? out[n + back] : 0;
    }
}

struct Map {                                // colour indices, 0 clear
    int w = 0, h = 0;
    std::vector<uint8_t> px;
    int at(int y, int x) const { return px[(size_t)y * w + x]; }
};

// (`fixed`: the art of the tiles from kFixed, for the map's fixed tiles, or null to leave them clear)
constexpr int kFixed = 0x500, kFixedTiles = 0x100;
Map read_map(const Rom& rom, uint32_t map, uint32_t art, int x0, int y0, int w, int h, const uint8_t* fixed = nullptr)
{
    Map m{w, h, std::vector<uint8_t>((size_t)w * h)};
    uint16_t words[256];
    int held = -1;
    for (int cx = 0; cx < w; cx += 8) {
        const int x = x0 + cx;                      // (x0, y0 and the size are whole tiles)
        if ((x & ~31) != held)
            chunk(rom, map, held = x & ~31, words);
        for (int cy = 0; cy < h; cy += 8) {
            int e = words[(x >> 3 & 3) * 64 + ((y0 + cy) >> 3 & 63)];
            const int tile = (e & 0x7FF) - kFixed;
            const bool own = !(e & 0x4000);         // (a fixed tile: not in the stage's art)
            if (own && (!e || !fixed || tile < 0 || tile >= kFixedTiles))
                continue;
            if (own)
                e |= 0x6000;
            for (int j = 0; j < 8; j++)
                for (int i = 0; i < 8; i++) {
                    const int fx = e & 0x0800 ? 7 - i : i, fy = e & 0x1000 ? 7 - j : j;
                    const int at = fy * 4 + (fx >> 1);
                    const int pair = own ? fixed[tile * 32 + at] : rom.b(art + (e & 0x7FF) * 32 + at);
                    const int p = fx & 1 ? pair & 15 : pair >> 4;
                    m.px[(size_t)(cy + j) * w + cx + i] = uint8_t(p ? (e >> 9 & 0x30) | p : 0);
                }
        }
    }
    return m;
}

// ---- Fields of floats ----

struct Grid {
    int w = 0, h = 0;
    std::vector<float> v;
    Grid() = default;
    Grid(int w_, int h_, float f = 0.0f) : w(w_), h(h_), v((size_t)w_ * h_, f) {}
    float* row(int y) { return v.data() + (size_t)y * w; }
    const float* row(int y) const { return v.data() + (size_t)y * w; }
    float& at(int y, int x) { return v[(size_t)y * w + x]; }
    float at(int y, int x) const { return v[(size_t)y * w + x]; }
    // (past the edge: the edge)
    float near(int y, int x) const { return at(std::clamp(y, 0, h - 1), std::clamp(x, 0, w - 1)); }
};

template <class F> Grid grid(const Grid& like, F f)
{
    Grid g(like.w, like.h);
    for (int i = 0; i < (int)g.v.size(); i++)
        g.v[i] = float(f(i));
    return g;
}

float smooth(float t, float lo, float hi)
{
    t = std::clamp((t - lo) / (hi - lo), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

// A weighted sum along an axis, past the edges the edge's.
Grid convolve(const Grid& z, const std::vector<float>& k, bool across)
{
    const int r = (int)k.size() / 2, w = z.w, taps = (int)k.size();     // (locals: the loops below vectorise)
    Grid o(z.w, z.h);
    if (across) {
        std::vector<float> line(z.w + 2 * r);
        for (int y = 0; y < z.h; y++) {
            const float* s = z.row(y);
            float* d = o.row(y);
            for (int x = 0; x < (int)line.size(); x++)
                line[x] = s[std::clamp(x - r, 0, z.w - 1)];
            for (int j = 0; j < taps; j++) {
                const float f = k[j], *p = line.data() + j;
                for (int x = 0; x < w; x++)
                    d[x] += f * p[x];
            }
        }
    } else {
        for (int y = 0; y < z.h; y++)
            for (int j = 0; j < taps; j++) {
                const float* s = z.row(std::clamp(y + j - r, 0, z.h - 1));
                float* d = o.row(y);
                const float f = k[j];
                for (int x = 0; x < w; x++)
                    d[x] += f * s[x];
            }
    }
    return o;
}

Grid gauss(const Grid& z, float down, float across)
{
    auto kernel = [](float s) {
        const int r = int(3 * s + 1);
        std::vector<float> k(2 * r + 1);
        float sum = 0;
        for (int i = -r; i <= r; i++)
            sum += k[i + r] = std::exp(-i * i / (2 * s * s));
        for (float& f : k)
            f /= sum;
        return k;
    };
    Grid o = convolve(z, kernel(down), false);
    return across > 0.05f ? convolve(o, kernel(across), true) : o;
}

Grid box(const Grid& z, int n, bool across) { return convolve(z, std::vector<float>(n, 1.0f / n), across); }
Grid box2(const Grid& z, int down, int across) { return box(box(z, down, false), across, true); }

// Pixels in `to` take the mean of the pixels around them in `from` only.
Grid masked(const Grid& z, const Grid& from, const Grid& to, float down, float across)
{
    const Grid w = gauss(from, down, across);
    const Grid s = gauss(grid(z, [&](int i) { return z.v[i] * from.v[i]; }), down, across);
    return grid(z, [&](int i) { return to.v[i] > 0 && w.v[i] > 0.05f ? s.v[i] / w.v[i] : z.v[i]; });
}

// Takes out connected patches (corners connect) smaller than `n` pixels where most of the patch is
// on `flat` ground (null: everywhere), and all under 10.
void drop_small(Grid& m, int n, const Grid* flat)
{
    std::vector<uint8_t> seen(m.v.size());
    std::vector<int> patch;
    for (int i = 0; i < (int)m.v.size(); i++) {
        if (m.v[i] <= 0 || seen[i])
            continue;
        patch.assign(1, i);
        seen[i] = 1;
        for (size_t k = 0; k < patch.size(); k++) {
            const int y = patch[k] / m.w, x = patch[k] % m.w;
            for (int c = std::max(y - 1, 0); c < std::min(y + 2, m.h); c++)
                for (int d = std::max(x - 1, 0); d < std::min(x + 2, m.w); d++) {
                    const int q = c * m.w + d;
                    if (m.v[q] > 0 && !seen[q])
                        seen[q] = 1, patch.push_back(q);
                }
        }
        float on = 0;
        for (int q : patch)
            on += flat ? flat->v[q] : 1.0f;
        if (patch.size() < 10 || ((int)patch.size() < n && on > 0.5f * patch.size()))
            for (int q : patch)
                m.v[q] = 0;
    }
}

// Blends each pixel of `mask` along the slope its surroundings run at: of 19, the one along which
// `light` changes least. `fields` (at most two) are what is blended (each a share or tone); `misfit`: how much it
// still changes there.
void along(const Grid& light, const Grid& mask, std::vector<Grid>& fields, int reach, float sigma, float down,
           Grid* misfit)
{
    static const float kDown[] = {0, 24, 16, 12.5f, 10.5f, 9, 8, 7, 6, 5};
    const int w = light.w, h = light.h, n = (int)fields.size();
    // Only near the mask: its rows and columns in blocks of 16.
    constexpr int kBlock = 16;
    const int bw = (w + kBlock - 1) / kBlock, bh = (h + kBlock - 1) / kBlock;
    std::vector<uint8_t> want(bw * bh);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (mask.at(y, x) > 0)
                for (int c = std::max(y - 2, 0) / kBlock; c <= std::min(y + 2, h - 1) / kBlock; c++)
                    for (int d = std::max(x - 7, 0) / kBlock; d <= std::min(x + 7, w - 1) / kBlock; d++)
                        want[c * bw + d] = 1;
    Grid pre = gauss(grid(light, [&](int i) { return light.v[i] * mask.v[i]; }), 0.8f, 1.2f);
    const Grid pw = gauss(mask, 0.8f, 1.2f);
    // The sums' sources, with room around them: the mask, the lightness, its square, the fields.
    const int pad = reach + 4, sw = w + 2 * pad;
    const int sources = 3 + n;
    std::vector<float> weight(2 * reach + 1);
    for (int t = -reach; t <= reach; t++)
        weight[t + reach] = std::exp(-t * t / (2 * sigma * sigma));
    std::vector<std::vector<float>> src(sources, std::vector<float>((size_t)sw * (h + 2 * pad)));
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const size_t q = (size_t)(y + pad) * sw + x + pad;
            const float m = mask.at(y, x), l = m * pre.at(y, x) / std::max(pw.at(y, x), 1e-6f);
            src[0][q] = m, src[1][q] = l, src[2][q] = l * l;
            for (int f = 0; f < n; f++)
                src[3 + f][q] = m * fields[f].at(y, x);
        }
    auto slope_of = [](int s) { return s ? (s < 0 ? -1.0f : 1.0f) / kDown[std::abs(s)] : 0.0f; };
    Grid low(w, h, 1e18f);
    std::vector<int8_t> best((size_t)w * h);
    const Grid around = box2(mask, 5, 15);
    for (int s = -9; s <= 9; s++) {
        const float slope = slope_of(s);
        std::array<Grid, 3> sum = {Grid(w, h), Grid(w, h), Grid(w, h)};     // (the mask, the lightness, its square)
        for (int t = -reach; t <= reach; t++) {
            const int a = (int)std::floor(t * slope);
            const float part = t * slope - a, rest = 1 - part;
            for (int f = 0; f < 3; f++)
                for (int y = 0; y < h; y++) {
                    const float* p = src[f].data() + (size_t)(y + pad + a) * sw + pad + t;
                    const float* q = p + sw;
                    float* d = sum[f].row(y);
                    const uint8_t* blocks = &want[y / kBlock * bw];
                    for (int b = 0; b < bw;) {
                        const int from = b;
                        while (b < bw && blocks[b])
                            b++;
                        const int end = std::min(w, b * kBlock);
                        for (int x = from * kBlock; x < end; x++)
                            d[x] += p[x] * rest + q[x] * part;
                        b += b == from;
                    }
                }
        }
        Grid change = grid(light, [&](int i) {
            const float c = std::max(sum[0].v[i], 1e-6f), m = sum[1].v[i] / c;
            return std::max(sum[2].v[i] / c - m * m, 0.0f) * mask.v[i];
        });
        change = box2(change, 5, 15);
        for (size_t i = 0; i < low.v.size(); i++) {
            const float cost = change.v[i] / std::max(around.v[i], 1e-6f) + std::fabs(slope) * 0.5f;
            if (mask.v[i] > 0 && cost < low.v[i])
                low.v[i] = cost, best[i] = (int8_t)s;
        }
    }
    // Each pixel's blend along its own.
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            if (mask.at(y, x) <= 0)
                continue;
            const float slope = slope_of(best[(size_t)y * w + x]);
            float total = 0;
            std::array<float, 2> to = {};
            for (int t = -reach; t <= reach; t++) {
                const int a = (int)std::floor(t * slope);
                const float part = t * slope - a, g = weight[t + reach];
                const size_t q = (size_t)(y + pad + a) * sw + x + pad + t;
                auto at = [&](const std::vector<float>& z) { return g * (z[q] * (1 - part) + z[q + sw] * part); };
                total += at(src[0]);
                for (int f = 0; f < n; f++)
                    to[f] += at(src[3 + f]);
            }
            for (int f = 0; f < n; f++)
                fields[f].at(y, x) = to[f] / std::max(total, 1e-6f);
        }
    for (int f = 0; f < n; f++)
        fields[f] = masked(fields[f], mask, mask, down, 0);
    if (misfit)
        *misfit = grid(light, [&](int i) { return mask.v[i] > 0 ? std::sqrt(std::max(low.v[i], 0.0f)) : 0.0f; });
}

// ---- The pictures ----

uint32_t pixel(int index, float tone, float cover, float dark = 0)
{
    auto byte = [](float f) { return (uint32_t)std::lround(std::clamp(f, 0.0f, 1.0f) * 255); };
    return uint32_t(index + 1) | byte(tone) << 8 | byte(cover) << 16 | byte(dark) << 24;
}

Layer layer_of(int x0, int y0, const Map& m)
{
    return Layer{x0, y0, m.w, m.h, std::vector<uint32_t>(m.px.size())};
}

void set_path(Picture& p, std::initializer_list<int> path)
{
    for (int c : path)
        p.path[p.path_length++] = (uint8_t)c;
}

// Stage 3: the clouds (the second map's, and the first's in front of them), the mountains, and
// further on the far jungle's seam (where its two halves meet, map row 256).
void stage3(const Rom& rom, const uint32_t* map, uint32_t art, Picture& out)
{
    set_path(out, {49, 61, 62, 51, 48, 63, 52, 50});    // (the sky's ramp, white to black: even steps)
    out.veil = true;
    constexpr float kEnd = 7, kSky = 5;
    static const float kSigma[5] = {0.8f, 1.05f, 1.4f, 1.9f, 2.6f};
    auto step_of = [](int c) { return c == 49 ? 0 : c == 61 ? 1 : c == 62 ? 2 : c == 51 ? 3 : c == 0 || c == 48 ? 4 : c == 63 ? 5 : c == 52 ? 6 : c == 50 ? 7 : -1; };
    auto cloudy = [](int c) { return c == 49 || c == 51 || c == 61 || c == 62; };
    constexpr int kY = 160, kRows = 264;            // (rows 160 to 423, the clouds' to the trees' last)
    // The front clouds end near X 2816 of their map.
    const Map front = read_map(rom, map[0], art, 0, kY, 3200, kRows);
    out.layer[0] = layer_of(0, kY, front);
    std::vector<float> front_rows(kRows), light(kRows), light_alone(kRows);
    for (int y = 0; y < kRows; y++)
        for (int x = 256; x < 2304; x++)
            front_rows[y] += cloudy(front.at(y, x)) ? 1 / 2048.0f : 0.0f;

    // The far layer: once from its start, and again past the first jungle (the same tiles).
    const struct { int x0, w; } kFar[2] = {{0, 2560}, {3840, 960}};
    Layer& far = out.layer[1];
    far = Layer{0, 128, 8064, 296, std::vector<uint32_t>((size_t)8064 * 296)};
    far.second = 53;                                // (the ground's brown)
    for (int part = 0; part < 2; part++) {
        const int x0 = kFar[part].x0;
        const Map m = read_map(rom, map[1], art, x0, kY, kFar[part].w, kRows);
        const Grid like(m.w, m.h);
        auto is = [&](auto f) { return grid(like, [&](int i) { return f(m.px[i]) ? 1 : 0; }); };
        const Grid step = grid(like, [&](int i) { return std::max(step_of(m.px[i]), 0); });
        // The jungle's edge is left as drawn: it alone has the greens (and what is dark above the
        // mountains, map row 340 on).
        // (52 with no leaf around it is a dot in the sky)
        const Grid leaf = grid(like, [&](int i) {
            const int c = m.px[i];
            return (c >= 57 && c <= 59) || ((c == 50 || (c >= 53 && c <= 60)) && i / m.w < 340 - kY); });
        const Grid some = box2(leaf, 3, 3);
        const Grid dots = grid(like, [&](int i) { return m.px[i] == 52 && i / m.w < 340 - kY && some.v[i] < 0.15f; });
        const Grid leaves = box2(grid(like, [&](int i) {
            return leaf.v[i] > 0 || (m.px[i] == 52 && i / m.w < 340 - kY && dots.v[i] == 0); }), 5, 5);
        constexpr float kLeafy = 0.1f;
        const Grid hill = is([](int c) { return c == 50 || c == 52; });
        Grid air(m.w, m.h);
        for (int x = 0; x < m.w; x++)
            for (int y = 0; y < m.h && (hill.at(y, x) == 0 || y < 340 - kY); y++) {
                const int s = step_of(m.at(y, x));
                air.at(y, x) = s >= 0 && s <= 5 && leaves.at(y, x) < kLeafy ? 1.0f : 0.0f;
            }
        const Grid beside = gauss(grid(like, [&](int i) { return leaves.v[i] >= kLeafy; }), 1.2f, 1.2f);
        if (part == 0) {
            // How cloudy each row is, both layers' clouds together, and the far ones' alone.
            Grid all(1, kRows), alone(1, kRows), sky(1, kRows);
            for (int y = 0; y < kRows; y++) {
                float n = 0, c = 0;
                for (int x = 256; x < 2304; x++)
                    n += air.at(y, x), c += air.at(y, x) * cloudy(m.at(y, x));
                sky.v[y] = n / 2048, alone.v[y] = c / 2048;
                all.v[y] = sky.v[y] * front_rows[y] + (1 - front_rows[y]) * alone.v[y];
            }
            all = gauss(all, 26, 0), alone = gauss(alone, 26, 0), sky = gauss(sky, 26, 0);
            for (int y = 0; y < kRows; y++)
                light[y] = all.v[y] / std::max(sky.v[y], 0.05f), light_alone[y] = alone.v[y] / std::max(sky.v[y], 0.05f);
        }
        // The clouds: the blur widens little by little as the light colours get rarer.
        auto level = [](float share) { return std::clamp((0.75f - share) / (0.75f - 0.12f), 0.0f, 1.0f) * 4; };
        Grid sky(m.w, m.h);
        for (int n = 0; n < 5; n++) {
            const Grid b = masked(step, air, air, kSigma[n], kSigma[n]);
            for (int y = 0; y < m.h; y++)
                for (int x = 0; x < m.w; x++) {
                    // (past X 1400 the front clouds end)
                    const float gone = part ? 1.0f : std::clamp((x - 1400) / 200.0f, 0.0f, 1.0f);
                    const float at = level(light[y] + (light_alone[y] - light[y]) * gone);
                    sky.at(y, x) += b.at(y, x) * std::clamp(1 - std::fabs(at - n), 0.0f, 1.0f);
                }
        }
        // The game scrolls the clouds in bands, each at its own speed. At the second's start (map
        // row 192) the line between them shows: the rows beside it are blended along it.
        if (part == 0) {
            const Grid even = masked(sky, air, air, 5.0f, 14.0f);
            for (int y = 180 - kY; y < 204 - kY; y++) {
                const float t = std::exp(-std::pow((y + kY - 191.5f) / 4.0f, 2.0f));
                for (int x = 0; x < m.w; x++)
                    sky.at(y, x) += (even.at(y, x) - sky.at(y, x)) * t;
            }
        }
        // Beside the jungle the sky is drawn with its shadow's dots, and shows in the gaps between
        // the leaves: there it takes the tone of the open sky nearby.
        const Grid open = grid(like, [&](int i) { return air.v[i] > 0 && beside.v[i] < 0.05f; });
        const Grid near_open = gauss(open, 2, 2);
        const Grid open_sky = gauss(grid(like, [&](int i) { return sky.v[i] * open.v[i]; }), 2, 2);
        for (size_t i = 0; i < sky.v.size(); i++) {
            const int s = step_of(m.px[i]);
            if ((dots.v[i] == 0 && (s < 0 || s > 5)) || (int)i / m.w >= 380 - kY || open.v[i] > 0 || near_open.v[i] < 0.04f)
                continue;
            const float fill = open_sky.v[i] / near_open.v[i];
            const float t = air.v[i] > 0 ? smooth(beside.v[i], 0.05f, 0.3f) : 1.0f;
            sky.v[i] = air.v[i] > 0 ? sky.v[i] + (fill - sky.v[i]) * t : fill;
            air.v[i] = 1;
        }
        // The mountains: how much of each tone is around a pixel, then steepened, so they keep
        // a clear outline and only the speckle goes. The trees before them stay.
        const Grid tree = gauss(is([](int c) { return c >= 53 && c <= 56; }), 1, 1);
        const Grid land = grid(like, [&](int i) {
            const int c = m.px[i];
            return i / m.w >= 340 - kY && (c == 63 || c == 50 || c == 52) && tree.v[i] <= 0.02f && leaves.v[i] < kLeafy; });
        const Grid rock = grid(like, [&](int i) { return hill.v[i] * land.v[i]; });
        const Grid black = grid(like, [&](int i) { return rock.v[i] * (m.px[i] == 50); });
        const Grid l1 = gauss(land, 1.2f, 1.2f), h1 = gauss(rock, 1.2f, 1.2f), h2 = gauss(rock, 1.5f, 1.5f),
                   b2 = gauss(black, 1.5f, 1.5f), close = gauss(hill, 2, 2);
        for (int y = 0; y < m.h; y++)
            for (int x = 0; x < m.w; x++) {
                const int i = y * m.w + x, q = (y + kY - far.y0) * far.w + x0 + x;
                if (land.v[i] > 0 && close.v[i] > 0.01f) {
                    const float in = smooth(h1.v[i] / std::max(l1.v[i], 1e-6f), 0.15f, 0.75f);
                    const float dark = smooth(b2.v[i] / std::max(h2.v[i], 1e-6f), -0.15f, 1.15f);
                    far.px[q] = pixel(m.px[i], (kSky + in * (1 + dark)) / kEnd, 1);
                } else if (air.v[i] > 0) {
                    far.px[q] = pixel(m.px[i], sky.v[i] / kEnd, 1);
                }
            }
        // The ground (brown and black, from map row 408 on) starts in dots over the mountains'
        // foot: blended there, and lower down little by little as drawn.
        const Grid earth = is([](int c) { return c == 50 || c == 52 || c == 53; });
        const Grid brown = is([](int c) { return c == 53; });
        const Grid grey = grid(like, [&](int i) { return earth.v[i] * (1 - brown.v[i]); });
        const Grid plant = gauss(is([](int c) { return c >= 54 && c <= 60; }), 1.5f, 1.5f);
        const Grid tones = grid(like, [&](int i) { return grey.v[i] * step_of(m.px[i]); });
        const Grid e = gauss(earth, 1.6f, 2.2f), br = gauss(brown, 1.6f, 2.2f), g = gauss(grey, 1.6f, 2.2f),
                   gt = gauss(tones, 1.6f, 2.2f);
        for (int y = 400 - kY; y < m.h; y++) {
            const float t = smooth((float)(y + kY), 400, 407) * (1 - smooth((float)(y + kY), 412, 423));
            for (int x = 0; x < m.w; x++) {
                const int i = y * m.w + x, q = (y + kY - far.y0) * far.w + x0 + x, c = m.px[i];
                if (earth.v[i] == 0 || plant.v[i] > 0.02f || t <= 0)
                    continue;
                // (as it is so far: the mountains' blend above, or drawn)
                const uint32_t p = far.px[q];
                const float tone = p ? (p >> 8 & 255) / 255.0f : c == 52 ? 6 / kEnd : 1.0f;
                const float cover = c == 53 ? 0.0f : 1.0f;
                const float to_cover = 1 - br.v[i] / e.v[i];
                const float to_tone = g.v[i] > 0.01f ? gt.v[i] / g.v[i] / kEnd : 1.0f;
                far.px[q] = pixel(c, c == 53 ? to_tone : tone + (to_tone - tone) * t, cover + (to_cover - cover) * t);
            }
        }
    }
    // The front clouds: their tones, and their cover over the far ones.
    {
        const Grid like(front.w, front.h);
        const Grid cloud = grid(like, [&](int i) { return cloudy(front.px[i]); });
        const Grid tone = grid(like, [&](int i) { return cloud.v[i] * std::max(step_of(front.px[i]), 0); });
        Grid cover(front.w, front.h), sum(front.w, front.h);
        for (int n = 0; n < 5; n++) {
            const Grid c = gauss(cloud, kSigma[n], kSigma[n]), t = gauss(tone, kSigma[n], kSigma[n]);
            for (int y = 0; y < front.h; y++) {
                const float at = std::clamp((0.75f - light[y]) / (0.75f - 0.12f), 0.0f, 1.0f) * 4;
                const float share = std::clamp(1 - std::fabs(at - n), 0.0f, 1.0f);
                for (int x = 0; share > 0 && x < front.w; x++)
                    cover.at(y, x) += share * c.at(y, x), sum.at(y, x) += share * t.at(y, x);
            }
        }
        for (size_t i = 0; i < front.px.size(); i++)
            if ((cloud.v[i] > 0 || front.px[i] == 0) && cover.v[i] > 0.004f)
                out.layer[0].px[i] = pixel(front.px[i], sum.v[i] / cover.v[i] / kEnd, cover.v[i]);
    }
    // The far jungle's seam: the trunks cut off there fade to black, the leaves dim a little.
    constexpr int kSeam = 256, kFrom = 0x1915 - 48, kTo = 8064;
    const Map m = read_map(rom, map[1], art, kFrom & ~7, 176, kTo - (kFrom & ~7), 160);
    for (int y = 0; y < m.h; y++) {
        const int d = y + 176 - kSeam;
        const float t = d < 0 ? std::exp(-std::pow(std::max(-d - 3, 0) / 17.0f, 2.0f))
                              : std::exp(-std::pow(std::max(d - 2, 0) / 12.0f, 2.0f));
        for (int x = 0; x < m.w; x++) {
            const int c = m.at(y, x);
            const int s = step_of(c);
            if (!c || t < 0.01f)
                continue;
            const bool wood = (c >= 53 && c <= 56) || c == 60 || (s >= 0 && s <= 4);
            far.px[(size_t)(y + 176 - far.y0) * far.w + (kFrom & ~7) + x] = pixel(c, 1, 0, (wood ? 0.97f : 0.5f) * t);
        }
    }
}

// Stage 2: the clouds at the top of the far map (rows 64 to 175; clear pixels show the sky).
void stage2(const Rom& rom, const uint32_t* map, uint32_t art, Picture& out)
{
    set_path(out, {48, 62, 57, 56});                // (the sky, then the clouds' greys)
    constexpr int kY = 56, kRows = 136;
    static const float kDown[4] = {1.0f, 1.1f, 1.5f, 2.2f}, kAcross[4] = {1.4f, 1.8f, 3.0f, 6.0f};
    const Map m = read_map(rom, map[1], art, 0, kY, rom.w(map[1]) & ~31, kRows);
    Layer& far = out.layer[1];
    far = layer_of(0, kY, m);
    const Grid like(m.w, m.h);
    const Grid air = grid(like, [&](int i) { const int c = m.px[i]; return c == 0 || c == 56 || c == 57 || c == 62; });
    const Grid step = grid(like, [&](int i) { const int c = m.px[i]; return c == 62 ? 1 : c == 57 ? 2 : c == 56 ? 3 : 0; });
    // The blur widens as the clouds thin out into dashes farther down.
    Grid share(1, m.h);
    for (int y = 0; y < m.h; y++)
        for (int x = 0; x < m.w; x++)
            share.v[y] += step.at(y, x) > 0 ? 1.0f / m.w : 0.0f;
    share = gauss(share, 6, 0);
    for (int n = 0; n < 4; n++) {
        const Grid b = masked(step, air, air, kDown[n], kAcross[n]);
        for (int y = 0; y < m.h; y++) {
            const float at = y + kY < 96 ? 0.0f : std::clamp((0.6f - share.v[y]) / 0.5f, 0.0f, 1.0f) * 3;
            const float part = std::clamp(1 - std::fabs(at - n), 0.0f, 1.0f) / 3;
            for (int x = 0; x < m.w && part > 0; x++)
                if (air.at(y, x) > 0) {
                    uint32_t& o = far.px[(size_t)y * m.w + x];
                    const float before = (o >> 8 & 255) / 255.0f;
                    o = pixel(m.at(y, x), before + b.at(y, x) * part, 1);
                }
        }
    }
}

// Stage 4's lava lake: on the second map (its surface at map row 179), and the front rows on the
// first. A pixel holds, besides its colour index + 1, how much of what is around it is dark streaks
// (59, 60) and how much each of the two glowing colours (61, 62); the shader steepens them, so they
// keep clear edges. The dotted rows at the surface become one gradient: Picture::rows.
void stage4(const Rom& rom, const uint32_t* map, uint32_t art, Picture& out)
{
    out.lava = true;
    constexpr int kY = 168, kRows = 48, kSurface = 181;
    const struct { int x0, w; } kLake[2] = {{1872, 656}, {496, 1056}};
    for (int n = 0; n < 2; n++) {
        const Map m = read_map(rom, map[n], art, kLake[n].x0, kY, kLake[n].w, kRows);
        out.layer[n] = layer_of(kLake[n].x0, kY, m);
        const Grid like(m.w, m.h);
        const Grid body = grid(like, [&](int i) { return i / m.w >= kSurface - kY && m.px[i] >= 58 && m.px[i] <= 62; });
        const Grid all_dark = gauss(body, 1.5f, 2.6f), all_hot = gauss(body, 1.25f, 1.7f);
        const Grid dark = gauss(grid(like, [&](int i) { return body.v[i] * (m.px[i] == 59 || m.px[i] == 60); }), 1.5f, 2.6f);
        const Grid hot1 = gauss(grid(like, [&](int i) { return body.v[i] * (m.px[i] == 61); }), 1.25f, 1.7f);
        const Grid hot2 = gauss(grid(like, [&](int i) { return body.v[i] * (m.px[i] == 62); }), 1.25f, 1.7f);
        const auto byte = [](float share, float of) { return (uint32_t)std::lround(std::clamp(share / std::max(of, 0.05f), 0.0f, 1.0f) * 255); };
        for (size_t i = 0; i < m.px.size(); i++) {
            const int y = (int)i / m.w + kY, c = m.px[i];
            const bool surface = n == 1 && y >= 172 && y < kSurface && (c == 0 || (c >= 50 && c <= 53) || c == 59 || c == 60);
            if (body.v[i] > 0)
                out.layer[n].px[i] = uint32_t(c + 1) | byte(dark.v[i], all_dark.v[i]) << 8 | byte(hot1.v[i], all_hot.v[i]) << 16
                                   | byte(hot2.v[i], all_hot.v[i]) << 24;
            else if (surface)
                out.layer[n].px[i] = uint32_t(c + 1);
        }
        if (n == 0)
            continue;
        // Each row's colours, over the lake's whole width, blended a little with the rows beside it.
        for (int r = 0; r < 16; r++) {
            float sum = 0;
            for (int q = std::max(r - 4, 172 - kY); q <= std::min(r + 4, kSurface - 1 - kY); q++) {
                const float k = std::exp(-(q - r) * (q - r) / (2 * 1.4f * 1.4f));
                for (int x = 16; x < 16 + 1024; x++) {
                    const int c = m.at(q, x) ? m.at(q, x) : 48;
                    if ((c >= 48 && c <= 53) || c == 59 || c == 60)
                        out.rows[r][c - 48] += k, sum += k;
                }
            }
            for (float& v : out.rows[r])
                v = sum > 0 ? v / sum : 0;
        }
    }
}

// Stage 6: the destroyer's hull. The dotted shading is blended along its own slope, panel lines
// and seams are kept (evened out along themselves), wreckage and growths are left as drawn.
void hull(const Map& m, Layer& out)
{
    constexpr float kLight[7] = {255, 230.3f, 194.3f, 145, 109, 72, 36};    // (the hull's colours, lightness)
    const Grid like(m.w, m.h);
    auto step_of = [](int c) { return c == 49 ? 0 : c >= 51 && c <= 56 ? c - 50 : -9; };
    const Grid R = grid(like, [&](int i) { return step_of(m.px[i]); });
    const Grid in = grid(like, [&](int i) { return R.v[i] >= 0; });
    const Grid Rm = grid(like, [&](int i) { return std::max(R.v[i], 0.0f); });
    const Grid img = grid(like, [&](int i) { return in.v[i] > 0 ? kLight[(int)R.v[i]] : 0; });
    // What is blended: how much is lavender (colour 52, the one that isn't on a line with the
    // greys, so its share is kept apart), and the lightness the others bring.
    using Mix = std::array<Grid, 2>;
    const Mix raw = {grid(like, [&](int i) { return R.v[i] == 2; }), grid(like, [&](int i) { return R.v[i] == 2 ? 0 : img.v[i]; })};
    auto blend = [&](const Grid& from, const Grid& to, float down, float across) {
        return Mix{masked(raw[0], from, to, down, across), masked(raw[1], from, to, down, across)};
    };
    auto test = [&](auto f) {
        Grid g(m.w, m.h);
        for (int y = 0; y < m.h; y++)
            for (int x = 0; x < m.w; x++)
                g.at(y, x) = f(y, x, y * m.w + x) ? 1.0f : 0.0f;
        return g;
    };
    // The dither: pixels darker (or lighter) than all four neighbours, most corners on their side.
    Grid cell = test([&](int y, int x, int i) {
        const float o[4] = {R.near(y, x - 1), R.near(y, x + 1), R.near(y - 1, x), R.near(y + 1, x)};
        const float d[4] = {R.near(y - 1, x - 1), R.near(y - 1, x + 1), R.near(y + 1, x - 1), R.near(y + 1, x + 1)};
        const float lo = *std::min_element(o, o + 4), hi = *std::max_element(o, o + 4), r = R.v[i];
        if (r < 0 || lo < 0)
            return false;
        int under = 0, over = 0;
        for (float c : d)
            under += c < hi ? 1 : 0, over += c > lo ? 1 : 0;
        if ((r < lo && under >= 3) || (r > hi && over >= 3))
            return true;
        return (r == 2 && lo == 1 && hi == 1) || (r == 1 && lo == 2 && hi == 2);    // (the light top edge's sparse dots)
    });
    const Grid many = box2(cell, 5, 5);
    cell = grid(like, [&](int i) { return cell.v[i] > 0 && many.v[i] * 25 > 1.5f; });
    Grid core = test([&](int y, int x, int i) {
        return cell.v[i] > 0 || (y > 0 && cell.at(y - 1, x) > 0) || (y + 1 < m.h && cell.at(y + 1, x) > 0)
               || (x > 0 && cell.at(y, x - 1) > 0) || (x + 1 < m.w && cell.at(y, x + 1) > 0); });
    const Grid flat7 = box2(grid(like, [&](int i) { return m.px[i] == 53; }), 7, 7);
    drop_small(core, 90, &flat7);
    const Grid near_core = box2(core, 7, 7);
    // Seams: thin lines darker or lighter than both sides along their length.
    auto mean = [&](bool across) {
        const Grid w = box(in, 9, across), s = box(Rm, 9, across);
        return grid(like, [&](int i) { return s.v[i] / std::max(w.v[i], 1e-6f); });
    };
    const Grid V = mean(false), H = mean(true);
    auto ridge = [](const Grid& z, int y, int x, int dy, int dx, float th) {
        const float c = z.at(y, x), a = c - z.near(y + 2 * dy, x + 2 * dx), b = c - z.near(y - 2 * dy, x - 2 * dx),
                    a1 = c - z.near(y + dy, x + dx), b1 = c - z.near(y - dy, x - dx);
        return (std::min(a, b) > th && std::max(a1, b1) > th) || (std::max(a, b) < -th && std::min(a1, b1) < -th);
    };
    const Grid upright = test([&](int y, int x, int i) { return in.v[i] > 0 && ridge(V, y, x, 0, 1, 0.45f); });
    const Grid line = test([&](int y, int x, int i) {
        return upright.v[i] > 0 || (in.v[i] > 0 && R.v[i] > 1 && core.v[i] == 0 && ridge(H, y, x, 1, 0, 0.6f)); });
    const Grid inner = grid(like, [&](int i) { return core.v[i] > 0 && line.v[i] == 0; });
    const Grid iw = gauss(inner, 1.8f, 1.8f), is = gauss(grid(like, [&](int i) { return inner.v[i] * Rm.v[i]; }), 1.8f, 1.8f);
    const Grid area = grid(like, [&](int i) {
        return in.v[i] > 0 && near_core.v[i] > 1e-4f && line.v[i] == 0 && R.v[i] > 0
               && (core.v[i] > 0 || std::fabs(R.v[i] - is.v[i] / std::max(iw.v[i], 1e-6f)) <= 1.35f); });
    Mix base = blend(area, area, 1.15f, 1.6f);
    const Grid near_upright = grid(like, [&](int i) { return upright.v[i] > 0 && near_core.v[i] > 1e-4f; });
    const Mix evened = blend(near_upright, near_upright, 1.6f, 0);
    for (int k = 0; k < 2; k++)
        base[k] = grid(like, [&](int i) { return near_upright.v[i] > 0 ? evened[k].v[i] : base[k].v[i]; });

    // Along the slope, in the highlight, the shadow and the dither.
    const Grid alien = box2(grid(like, [&](int i) { return in.v[i] == 0 && m.px[i] != 0 && m.px[i] != 48; }), 5, 5);
    const Grid light5 = box2(grid(like, [&](int i) { return in.v[i] > 0 && R.v[i] <= 2; }), 5, 5);
    Grid band = grid(like, [&](int i) { return light5.v[i] > 0.6f; });
    drop_small(band, 0, nullptr);
    const Grid near_band = box2(band, 7, 3);
    const Grid dark7 = box2(grid(like, [&](int i) { return R.v[i] >= 4; }), 7, 7);
    Grid dark = grid(like, [&](int i) { return in.v[i] > 0 && dark7.v[i] > 0.5f; });
    drop_small(dark, 0, nullptr);
    const Grid under = box2(dark, 5, 3);
    Grid seam = test([&](int y, int x, int i) { return in.v[i] > 0 && ridge(V, y, x, 0, 1, 0.4f); });
    const Grid zone = grid(like, [&](int i) {
        return in.v[i] > 0 && alien.v[i] <= 0.12f && (near_band.v[i] > 1e-4f || under.v[i] > 1e-4f || area.v[i] > 0); });
    drop_small(seam, 7, nullptr);
    const Grid src = grid(like, [&](int i) { return zone.v[i] > 0 && seam.v[i] == 0; });
    std::vector<Grid> blended = {raw[0], raw[1]};
    Grid misfit;
    along(img, src, blended, 12, 5, 0.55f, &misfit);
    const Grid bad = gauss(grid(like, [&](int i) { return std::clamp((misfit.v[i] - 17) / 7, 0.0f, 1.0f); }), 1.2f, 1.2f);
    const Grid kept = grid(like, [&](int i) { return seam.v[i] * zone.v[i]; });
    const Mix seams = blend(kept, kept, 1.6f, 0);
    // Panels on the flat grey: dotted rows and columns evened out along themselves.
    const Grid flat = grid(like, [&](int i) { return in.v[i] > 0 && zone.v[i] == 0 && alien.v[i] <= 0.12f; });
    const Grid odd = grid(like, [&](int i) { return flat.v[i] > 0 && R.v[i] != 3; });
    const Grid fh = box(odd, 9, true), fv = box(odd, 9, false), far15 = box(odd, 15, true);
    const Grid tone = grid(like, [&](int i) { return flat.v[i] > 0 ? R.v[i] : 3; });
    const Grid square = grid(like, [&](int i) { return tone.v[i] * tone.v[i]; });
    auto mixed = [&](bool across) {
        const Grid a = box(square, 9, across), b = box(tone, 9, across);
        return grid(like, [&](int i) { return a.v[i] - b.v[i] * b.v[i] > 0.04f; });
    };
    const Grid mh = mixed(true), mv = mixed(false);
    const Grid h = grid(like, [&](int i) {
        return flat.v[i] > 0 && fh.v[i] > (fv.v[i] < 0.3f ? 0.3f : 0.4f) && far15.v[i] > 0.32f && mh.v[i] > 0 && fh.v[i] > fv.v[i] + 1e-5f; });
    const Grid v = grid(like, [&](int i) { return flat.v[i] > 0 && fv.v[i] > 0.4f && mv.v[i] > 0 && fv.v[i] >= fh.v[i] - 1e-5f; });
    const Grid h3 = box(h, 3, true), v3 = box(v, 3, false);
    const Grid hr = grid(like, [&](int i) { return h.v[i] > 0 || (flat.v[i] > 0 && h3.v[i] > 1e-4f && fv.v[i] < 0.5f); });
    const Grid vr = grid(like, [&](int i) { return v.v[i] > 0 || (flat.v[i] > 0 && v3.v[i] > 1e-4f && fh.v[i] < 0.5f); });
    const Mix rows = blend(hr, h, 0.2f, 1.6f), columns = blend(vr, v, 1.6f, 0), single = blend(flat, odd, 1, 1);
    for (size_t i = 0; i < m.px.size(); i++) {
        if (in.v[i] == 0)
            continue;
        float to[2];
        for (int k = 0; k < 2; k++)
            to[k] = v.v[i] > 0 ? columns[k].v[i] : h.v[i] > 0 ? rows[k].v[i]
                  : odd.v[i] > 0 && R.v[i] < 3 ? 0.5f * raw[k].v[i] + 0.5f * single[k].v[i]
                  : kept.v[i] > 0 ? seams[k].v[i]
                  : src.v[i] > 0 ? blended[k].v[i] * (1 - bad.v[i]) + base[k].v[i] * bad.v[i] : raw[k].v[i];
        if (std::fabs(to[0] - raw[0].v[i]) < 0.004f && std::fabs(to[1] - raw[1].v[i]) < 0.5f)
            continue;                               // (as drawn)
        constexpr float kRest[6] = {255, 230.3f, 145, 109, 72, 36};
        const float l = to[0] < 0.996f ? to[1] / (1 - to[0]) : kRest[0];
        int s = 0;
        while (s < 4 && l < kRest[s + 1])
            s++;
        out.px[i] = pixel(m.px[i], (s + (kRest[s] - l) / (kRest[s] - kRest[s + 1])) / 5, 1 - to[0]);
    }
}

void stage6(const Rom& rom, const uint32_t* map, uint32_t art, const uint8_t* fixed, Picture& out)
{
    set_path(out, {49, 51, 53, 54, 55, 56});
    auto make = [&](int i) {
        const int x0 = i ? 528 : 256, y0 = 104;
        const Map m = read_map(rom, map[i], art, x0, y0, 1552 - x0, 328, fixed);
        out.layer[i] = layer_of(x0, y0, m);
        hull(m, out.layer[i]);
        out.layer[i].second = 52;
    };
    std::thread other(make, 1);
    make(0);
    other.join();
}

// Stage 7: the far layer's clouds, blended along their streaks, and the sunset under them, one
// tone a row. The sky is what matches its first 128 pixels (it repeats), also where the game moves
// it by whole tiles behind the machinery.
void stage7(const Rom& rom, const uint32_t* map, uint32_t art, Picture& out)
{
    set_path(out, {62, 61, 53, 60, 54, 55});
    out.repeat = 128;
    constexpr float kEnd = 5;
    constexpr int kTop = 32, kRepeat = 128;         // (the clouds' first row on screen, map row 288)
    const Map m = read_map(rom, map[1], art, 0, 256, 1792, 256);
    out.layer[1] = layer_of(0, 256, m);
    const Grid like(m.w, m.h);
    Grid sky(m.w, m.h);
    for (int shift = 0; shift < kRepeat; shift += 8) {
        const Grid eq = grid(like, [&](int i) { return m.px[i] == m.at(i / m.w, (i % m.w + shift) % kRepeat) ? 1 : 0; });
        const Grid full = box2(eq, 7, 7);
        const Grid near = box2(grid(like, [&](int i) { return eq.v[i] > 0 && full.v[i] > 0.97f; }), 7, 7);
        for (size_t i = 0; i < sky.v.size(); i++)
            if (eq.v[i] > 0 && near.v[i] > 1e-4f)
                sky.v[i] = 1;
    }
    const Grid top = grid(like, [&](int i) { return sky.v[i] > 0 && i / m.w < kTop + 96; });
    const Grid light = grid(like, [&](int i) { return m.px[i] == 62 ? 133.0f : m.px[i] == 61 ? 84.7f : 60.3f; });
    std::vector<Grid> cloud = {grid(like, [&](int i) { return m.px[i] == 61 || m.px[i] == 62; }),
                               grid(like, [&](int i) { return m.px[i] == 61; })};
    along(light, top, cloud, 8, 2.2f, 0.5f, nullptr);
    // The sunset's rows: how much isn't the backdrop, and its tone.
    Grid share(1, m.h), tone(1, m.h);
    for (int y = kTop + 74; y < m.h; y++)
        for (int x = 0; x < kRepeat; x++) {
            const int c = m.at(y, x), t = c == 53 ? 2 : c == 60 ? 3 : c == 54 ? 4 : c == 55 ? 5 : 0;
            share.v[y] += t > 0 ? 1 / float(kRepeat) : 0.0f, tone.v[y] += t / float(kRepeat);
        }
    share = gauss(share, 2.6f, 0), tone = gauss(tone, 2.6f, 0);
    for (int y = 0; y < m.h; y++) {
        const float t = std::clamp((y - kTop - 74) / 20.0f, 0.0f, 1.0f);
        for (int x = 0; x < m.w; x++) {
            const int i = y * m.w + x;
            if (sky.v[i] == 0)
                continue;
            const float c = cloud[0].v[i] * (1 - t) + share.v[y] * t, s = cloud[1].v[i] * (1 - t) + tone.v[y] * t;
            out.layer[1].px[i] = pixel(m.px[i], c > 1e-3f ? s / c / kEnd : 0, c);
        }
    }
}

// ---- Making them ----

struct Job {
    std::vector<uint8_t> rom, fixed;        // (its own copies: the game goes on, or may close)
    Picture picture;
    std::atomic<bool> ready{false};
    std::thread thread;
    ~Job() { if (thread.joinable()) thread.join(); }
};

// Each stage's, the newest last. (The one before it is kept while the newest is being made, and
// one more, which the frame being shown may still use.)
struct Stage {
    std::vector<std::unique_ptr<Job>> jobs;
    std::vector<uint8_t> seen;              // the fixed tiles at the last call, and for how many they've been so
    int same = 0;
};
Stage g_stages[8];
int g_serial = 0;

}  // namespace

bool has(int stage) { return stage == 1 || stage == 2 || stage == 3 || stage == 5 || stage == 6; }

const Picture* get(int stage, const uint8_t* rom, size_t rom_size, const uint32_t map[2], uint32_t art,
                   const uint8_t* vram, bool wait)
{
    if (!has(stage) || map[0] >= rom_size || map[1] >= rom_size || art >= rom_size || !map[0] || !map[1] || !art)
        return nullptr;
    Stage& s = g_stages[stage];
    bool make = s.jobs.empty();
    // The destroyer's engines and front are tiles the stage loads as it goes: once they've
    // changed and stayed so for a third of a second, the hull around them is made again.
    constexpr int kSettled = 20;
    if (stage == 5) {
        const uint8_t* tiles = vram + kFixed * 32;
        s.same = s.seen.size() && std::equal(s.seen.begin(), s.seen.end(), tiles) ? s.same + 1 : 0;
        if (s.same == 0)
            s.seen.assign(tiles, tiles + kFixedTiles * 32);
        make |= s.same >= kSettled && s.jobs.back()->ready.load(std::memory_order_acquire) && s.jobs.back()->fixed != s.seen;
    }
    if (make) {
        s.jobs.push_back(std::make_unique<Job>());
        Job* j = s.jobs.back().get();
        j->picture.stage = stage;
        j->picture.serial = ++g_serial;
        j->rom.assign(rom, rom + rom_size);
        j->fixed = s.seen;
        j->thread = std::thread([j, a = map[0], b = map[1], art, stage] {
            const Rom r{j->rom.data(), j->rom.size()};
            const uint32_t maps[2] = {a, b};
            if (stage == 1)
                stage2(r, maps, art, j->picture);
            else if (stage == 2)
                stage3(r, maps, art, j->picture);
            else if (stage == 3)
                stage4(r, maps, art, j->picture);
            else if (stage == 5)
                stage6(r, maps, art, j->fixed.data(), j->picture);
            else
                stage7(r, maps, art, j->picture);
            j->ready.store(true, std::memory_order_release);
        });
        if (s.jobs.size() > 3)
            s.jobs.erase(s.jobs.begin());
    }
    Job& newest = *s.jobs.back();
    if (wait && newest.thread.joinable())
        newest.thread.join();
    for (auto j = s.jobs.rbegin(); j != s.jobs.rend(); ++j)
        if ((*j)->ready.load(std::memory_order_acquire))
            return &(*j)->picture;
    return nullptr;
}

}  // namespace backdrop
