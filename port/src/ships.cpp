#include "ships.h"

#include "smooth_enemies.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <vector>

namespace ships {
namespace {
enum { Orestes, Electra, Hecuba, Polyxena };
constexpr int kFirst[4] = {0xA6, 0xB0, 0xBA, 0xC4};
constexpr int W = 56, H = 36, kOx = 28, kOy = 18;   // the poses' box, and the ship's origin in it
constexpr int kPadX = kLeft - kOx, kPadY = kUp - kOy;
constexpr int C = 9;                                // the colours ships use: 1-8 of their line
constexpr float kPi = 3.14159265f;

using Drawing = std::array<uint8_t, W * H>;
using Plane = std::array<float, W * H>;
using Glow = std::array<float, kWidth * kHeight>;
struct Picture {                                    // how much of each colour each pixel holds
    std::array<float, W * H * C> w{};
    float* at(int y, int x) { return &w[(size_t)(y * W + x) * C]; }
    const float* at(int y, int x) const { return &w[(size_t)(y * W + x) * C]; }
    float cover(int y, int x) const
    {
        const float* p = at(y, x);
        float sum = 0;
        for (int c = 1; c < C; c++)
            sum += p[c];
        return sum;
    }
};

// Roughly the ships' colours, only to tell how alike two pixels are (a fade must not change it).
constexpr uint8_t kLook[4][C][3] = {
    {{0, 0, 0}, {252, 252, 252}, {0, 0, 0}, {252, 144, 108}, {180, 72, 36}, {108, 36, 36}, {180, 216, 252}, {108, 180, 216}, {36, 144, 144}},
    {{0, 0, 0}, {252, 252, 252}, {0, 0, 0}, {144, 216, 180}, {36, 144, 108}, {36, 72, 36}, {216, 180, 144}, {180, 72, 72}, {108, 36, 36}},
    {{0, 0, 0}, {252, 252, 252}, {0, 0, 0}, {180, 216, 144}, {108, 144, 72}, {36, 72, 36}, {216, 144, 108}, {108, 36, 36}, {252, 72, 252}},
    {{0, 0, 0}, {252, 252, 252}, {0, 0, 0}, {216, 216, 108}, {144, 108, 36}, {72, 36, 0}, {216, 144, 180}, {144, 72, 108}, {72, 0, 36}}};

Drawing g_raw[4][10];
bool in_box(int y, int x) { return x >= 0 && y >= 0 && x < W && y < H; }

Picture picture(const Drawing& d)
{
    Picture p;
    for (int i = 0; i < W * H; i++)
        if (d[i])
            p.w[(size_t)i * C + d[i]] = 1.0f;
    return p;
}

// A Gaussian blur, the edges carried on.
template <size_t N>
void blur(std::array<float, N>& a, int w, int h, float down, float across)
{
    std::array<float, N> b;
    for (int pass = 0; pass < 2; pass++) {
        const float s = pass ? across : down;
        const int r = std::max(1, (int)(3.0f * s + 0.5f));
        std::vector<float> k((size_t)r * 2 + 1);
        float sum = 0;
        for (int i = -r; i <= r; i++)
            sum += k[(size_t)(i + r)] = std::exp(-(float)(i * i) / (2.0f * s * s));
        for (float& v : k)
            v /= sum;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                float v = 0;
                for (int i = -r; i <= r; i++)
                    v += k[(size_t)(i + r)] * (pass ? a[(size_t)(y * w + std::clamp(x + i, 0, w - 1))]
                                                    : a[(size_t)(std::clamp(y + i, 0, h - 1) * w + x)]);
                b[(size_t)(y * w + x)] = v;
            }
        a = b;
    }
}

// The groups of touching pixels (corners too).
using Group = std::vector<int>;
std::vector<Group> groups(std::array<bool, W * H> m)
{
    std::vector<Group> out;
    for (int i = 0; i < W * H; i++) {
        if (!m[i])
            continue;
        Group g{i};
        m[i] = false;
        for (size_t n = 0; n < g.size(); n++) {
            const int y = g[n] / W, x = g[n] % W;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++)
                    if (in_box(y + dy, x + dx) && m[(y + dy) * W + x + dx]) {
                        m[(y + dy) * W + x + dx] = false;
                        g.push_back((y + dy) * W + x + dx);
                    }
        }
        out.push_back(std::move(g));
    }
    return out;
}

// Electra's fins and Hecuba's wings: where two greens (or the darkest and black) alternate like a
// chessboard, or along one row, their blend.
Picture undithered(int ship, const Drawing& d)
{
    Picture p = picture(d);
    auto pair = [&](int a, int b) {
        if (a > b)
            std::swap(a, b);
        if (a == b || !a)
            return false;
        if (ship == Electra && a == 2 && b == 5)
            return true;
        const bool greens = b <= 5 && b >= 3 && (a >= 3 || (a == 1 && ship == Electra));
        return greens && !(a == 1 && b == 5);
    };
    std::array<bool, W * H> m{};
    for (int y = 0; y < H - 1; y++)
        for (int x = 0; x < W - 1; x++) {
            const int i = y * W + x;
            if (pair(d[i], d[i + 1]) && d[i + W] == d[i + 1] && d[i + W + 1] == d[i])
                m[i] = m[i + 1] = m[i + W] = m[i + W + 1] = true;
        }
    const int body = ship == Electra ? kOx - 12 : 0;        // (not her tail)
    for (int i = 0; i < W * H; i++)
        if (i % W < body)
            m[i] = false;
    for (const Group& g : groups(m))
        if (g.size() < 7)                                   // (nor a lone square of four)
            for (int i : g)
                m[i] = false;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W - 1;) {
            const uint8_t* r = &d[(size_t)(y * W)];
            int n = x + 1;
            if (pair(r[x], r[x + 1])) {
                while (n + 1 < W && r[n + 1] == r[x + ((n + 1 - x) & 1)])
                    n++;
                if (n - x >= 4 && x >= body)
                    for (int i = x; i <= n; i++)
                        m[(size_t)(y * W + i)] = true;
            }
            x = n;
        }
    const Picture from = p;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            if (!m[(size_t)(y * W + x)])
                continue;
            float sum[2][C] = {}, all[2] = {};
            for (int dy = -2; dy <= 2; dy++)
                for (int dx = -2; dx <= 2; dx++) {
                    if (!in_box(y + dy, x + dx) || !m[(size_t)((y + dy) * W + x + dx)])
                        continue;
                    const float k = std::exp(-(float)(dy * dy + dx * dx) / 2.4f);
                    const int side = (dy + dx) & 1;         // (each colour of the pattern as much)
                    all[side] += k;
                    for (int c = 0; c < C; c++)
                        sum[side][c] += k * from.at(y + dy, x + dx)[c];
                }
            for (int c = 0; c < C; c++)
                p.at(y, x)[c] = (sum[0][c] / all[0] + sum[1][c] / all[1]) / 2.0f;
        }
    return p;
}

// From one picture to another. A ship rolls about its length, so its pixels only go up and down:
// each column of one is lined up with the same column of the other (by the colours, the columns
// near it too), and pixels with no partner grow from nothing or shrink away between the rest.
enum : uint8_t { Both, First, Second };
struct Match {
    std::array<std::array<uint8_t, 2 * H>, W> step;
    std::array<uint8_t, W> steps;
};

void line_up(const Picture& a, const Picture& b, int ship, float spread, float share, Match& out)
{
    static std::vector<float> la, lb, cost, shared, gap_a, gap_b;
    auto look = [&](const Picture& p, std::vector<float>& l) {
        l.assign((size_t)W * H * 4, 0.0f);                  // by column: red, green, blue, cover
        for (int x = 0; x < W; x++)
            for (int y = 0; y < H; y++) {
                float* q = &l[(size_t)(x * H + y) * 4];
                const float* w = p.at(y, x);
                for (int c = 1; c < C; c++) {
                    if (w[c] == 0)
                        continue;
                    for (int i = 0; i < 3; i++)
                        q[i] += w[c] * kLook[ship][c][i] / 255.0f;
                    q[3] += w[c];
                }
            }
    };
    look(a, la), look(b, lb);
    // The rows that anything is in, and how far down each column is the same in both.
    int lo = H, hi = 0;
    std::array<int, W> same;
    bool any = false;
    for (int x = 0; x < W; x++) {
        same[x] = H;
        for (int y = 0; y < H; y++) {
            const float *p = &la[(size_t)(x * H + y) * 4], *q = &lb[(size_t)(x * H + y) * 4];
            if (p[3] > 0 || q[3] > 0)
                lo = std::min(lo, y), hi = std::max(hi, y + 1);
            if (same[x] == H
                && std::max({std::abs(p[0] - q[0]), std::abs(p[1] - q[1]), std::abs(p[2] - q[2]), std::abs(p[3] - q[3])}) >= 1e-5f)
                same[x] = y, any = true;
        }
    }
    out.steps.fill(H);
    for (auto& s : out.step)
        s.fill(Both);
    if (!any)
        return;
    lo = std::max(0, lo - 1), hi = std::min(H, hi + 1);
    const int n = hi - lo, cells = n * n;
    constexpr float kOpaque = 0.5f, kEmpty = 0.012f, kTear = 0.6f;
    cost.resize((size_t)W * cells), gap_a.resize((size_t)W * n), gap_b.resize((size_t)W * n);
    for (int x = 0; x < W; x++)
        for (int i = 0; i < n; i++) {
            const float* p = &la[(size_t)(x * H + lo + i) * 4];
            gap_a[(size_t)(x * n + i)] = kEmpty + (kOpaque - kEmpty) * p[3];
            gap_b[(size_t)(x * n + i)] = kEmpty + (kOpaque - kEmpty) * lb[(size_t)(x * H + lo + i) * 4 + 3];
            for (int j = 0; j < n; j++) {
                const float* q = &lb[(size_t)(x * H + lo + j) * 4];
                cost[(size_t)(x * cells + i * n + j)] = (std::abs(p[0] - q[0]) + std::abs(p[1] - q[1]) + std::abs(p[2] - q[2])) * 0.55f
                                                        + std::abs(p[3] - q[3]) * 2.5f;
            }
        }
    const int r = std::max(1, (int)(3.0f * spread + 0.5f));
    float k[33], sum = 0;
    for (int i = -r; i <= r; i++)
        sum += k[i + r] = std::exp(-(float)(i * i) / (2.0f * spread * spread));
    auto across = [&](const std::vector<float>& v, int x, int size, float* to) {
        std::fill(to, to + size, 0.0f);
        for (int i = -r; i <= r; i++) {
            const float* from = &v[(size_t)std::clamp(x + i, 0, W - 1) * size];
            const float f = k[i + r] / sum;
            for (int c = 0; c < size; c++)
                to[c] += f * from[c];
        }
    };
    shared.resize((size_t)cells);
    float ga[H], gb[H], best[H + 1][H + 1];
    uint8_t from[H + 1][H + 1] = {};
    for (int x = 0; x < W; x++) {
        if (same[x] == H)
            continue;
        const int top = same[x] - lo;
        across(cost, x, cells, shared.data());
        across(gap_a, x, n, ga), across(gap_b, x, n, gb);
        auto cover = [&](const std::vector<float>& l, int i) { return l[(size_t)(x * H + lo + i) * 4 + 3]; };
        // (Inside a run of opaque pixels: none of the other's empty ones, they would tear it.)
        auto inside = [&](const std::vector<float>& l, int i) {
            return i > 0 && i < n ? std::min(cover(l, i - 1), cover(l, i)) * kTear : 0.0f;
        };
        constexpr float kNo = 1e9f;
        for (int i = 0; i <= n; i++)
            for (int j = 0; j <= n; j++) {
                if (!i && !j) {
                    best[0][0] = 0;
                    continue;
                }
                float v[3] = {kNo, kNo, kNo};
                const bool pinned = i == j ? top >= i : top > std::min(i, j);
                if (i && j && !(pinned && i != j)) {
                    const size_t at = (size_t)((i - 1) * n + j - 1);
                    v[Both] = best[i - 1][j - 1] + shared[at] * share + cost[(size_t)(x * cells) + at] * (1.0f - share)
                              + (float)std::abs(i - j) * 0.004f;
                }
                if (i && !pinned)
                    v[First] = best[i - 1][j] + ga[i - 1] + inside(lb, j) * (1.0f - cover(la, i - 1));
                if (j && !pinned)
                    v[Second] = best[i][j - 1] + gb[j - 1] + inside(la, i) * (1.0f - cover(lb, j - 1));
                int s = Both;
                if (v[First] < v[s])
                    s = First;
                if (v[Second] < v[s])
                    s = Second;
                best[i][j] = std::min(v[s], kNo), from[i][j] = (uint8_t)s;
            }
        uint8_t back[2 * H];
        int count = 0;
        for (int i = n, j = n; i || j;) {
            const uint8_t s = i == j && i <= top ? (uint8_t)Both : !i ? (uint8_t)Second : !j ? (uint8_t)First : from[i][j];
            back[count++] = s;
            i -= s != Second, j -= s != First;
        }
        auto& step = out.step[x];
        int at = lo;                                        // (the rows above: as they are)
        while (count)
            step[(size_t)at++] = back[--count];
        for (int y = hi; y < H; y++)
            step[(size_t)at++] = Both;
        out.steps[x] = (uint8_t)at;
    }
}

// The picture t of the way from a to b.
Picture between(const Picture& a, const Picture& b, const Match& m, float t)
{
    Picture o;
    for (int x = 0; x < W; x++) {
        float y = 0;
        for (int s = 0, i = 0, j = 0; s < m.steps[x]; s++) {
            const uint8_t k = m.step[x][s];
            const float tall = k == Both ? 1.0f : k == First ? 1.0f - t : t;
            const float* p = k != Second ? a.at(i, x) : nullptr;
            const float* q = k != First ? b.at(j, x) : nullptr;
            float color[C] = {}, any = 0;
            for (int c = 1; c < C; c++)
                any += color[c] = p && q ? p[c] * (1.0f - t) + q[c] * t : p ? p[c] : q[c];
            const float end = y + tall;
            if (any > 0)
                for (int r = (int)y; r < H && r < end; r++) {
                    const float part = std::min(end, r + 1.0f) - std::max(y, (float)r);
                    if (part < 1e-4f)
                        continue;
                    float* to = o.at(r, x);
                    for (int c = 1; c < C; c++)
                        to[c] += color[c] * part;
                }
            y = end;
            i += k != Second, j += k != First;
        }
    }
    return o;
}

// Matches are kept: by ship, which of its pictures, the tilt below and the idle's frame.
std::map<int, std::unique_ptr<Match>> g_matches;
Picture morph(const Picture& a, const Picture& b, float t, int ship, int layer, int tilt, int frame, bool wide = false)
{
    if (t <= 0 || t >= 1)
        return t <= 0 ? a : b;
    std::unique_ptr<Match>& m = g_matches[(ship * 4 + layer) << 16 | tilt << 8 | frame];
    if (!m) {
        m = std::make_unique<Match>();
        line_up(a, b, ship, wide ? 2.5f : 1.0f, wide ? 1.0f : 0.75f, *m);
    }
    return between(a, b, *m, t);
}

void lay_over(const Picture& top, Picture& under, float part)
{
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const float a = top.cover(y, x) * part;
            if (a <= 0)
                continue;
            const float* p = top.at(y, x);
            float* q = under.at(y, x);
            for (int c = 1; c < C; c++)
                q[c] = p[c] * part + q[c] * (1.0f - a);
        }
}

// Which drawings, and how far between: an idle of n drawings of `step` frames each, exact in the
// middle of its frames.
int idle(int clock, int n, int step, float& t)
{
    float p = ((clock % (n * step)) + 0.5f) / step - 0.5f;
    if (p < 0)
        p += n;
    const int i = std::min((int)p, n - 1);
    t = p - i;
    return i;
}

// Orestes: the sails (drawn every other frame) at the cover that looks as bright to the eye as
// half the time does, over the ship.
constexpr float kHalfLit = 0.73f;
Picture g_orestes[5];
constexpr int kSailColors[4] = {1, 6, 7, 8};
Glow g_sail_glow[5][4];

// Hecuba: the ship without its vent's dots, the vent, the plume and its glow.
Picture g_hull[5], g_vent[5];
Plane g_plume[5];
Glow g_vent_glow[5];
float g_vent_y[5], g_vent_x[5];

// Electra, dithering blended; Polyxena without her tail.
Picture g_electra[10], g_shell[10];

// Polyxena's tail, by column: top, bottom, cover and its colours down it.
struct Tail {
    bool there = false;
    float top = 0, bottom = 0, cover = 0;
    std::array<std::array<float, C>, 8> color{};
};
using Tails = std::array<Tail, W>;
Tails g_tail[10];

Glow glow(const Plane& p, float near_part, float far_part)
{
    Glow a{}, b;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            a[(size_t)((y + kPadY) * kWidth + x + kPadX)] = p[(size_t)(y * W + x)];
    b = a;
    blur(a, kWidth, kHeight, 2.2f, 2.2f);
    blur(b, kWidth, kHeight, 4.5f, 4.5f);
    for (size_t i = 0; i < a.size(); i++)
        a[i] = a[i] * near_part + b[i] * far_part;
    return a;
}

void make_orestes(int t)
{
    const Drawing &lit = g_raw[Orestes][2 * t], &bare = g_raw[Orestes][2 * t + 1];
    Plane sail{};
    for (int i = 0; i < W * H; i++)
        sail[i] = lit[i] != bare[i] && (lit[i] >= 6 || (lit[i] == 1 && !bare[i])) ? 1.0f : 0.0f;
    Plane cover = sail;
    blur(cover, W, H, 0.75f, 0.75f);
    Picture sails;
    for (int n = 0; n < 4; n++) {                           // (their own dithering blended)
        const int c = kSailColors[n];
        Plane part{};
        for (int i = 0; i < W * H; i++)
            part[i] = lit[i] == c ? sail[i] : 0.0f;
        blur(part, W, H, 0.75f, 0.75f);
        for (int i = 0; i < W * H; i++) {
            part[i] = sail[i] > 0 ? part[i] / cover[i] : 0.0f;
            sails.w[(size_t)i * C + c] = part[i];
        }
        g_sail_glow[t][n] = glow(part, 0.36f, 0.40f);
    }
    g_orestes[t] = picture(bare);
    lay_over(sails, g_orestes[t], kHalfLit);
}

void make_hecuba(int t)
{
    const Drawing &e = g_raw[Hecuba][2 * t], &o = g_raw[Hecuba][2 * t + 1];
    auto lit = [](uint8_t a, uint8_t b) { return a == 8 || (a == 1 && b != 1); };
    std::array<bool, W * H> dots{}, odd{};
    for (int i = 0; i < W * H; i++)
        dots[i] = lit(e[i], o[i]), odd[i] = lit(o[i], e[i]);
    Plane core{};
    for (const Group& g : groups(dots))
        if (g.size() >= 6)
            for (int i : g)
                core[i] = 1.0f;
    Drawing hull = o;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const int i = y * W + x;
            if (!odd[i])
                continue;
            if (!dots[i] && e[i]) {
                hull[i] = e[i];
                continue;
            }
            int count[16] = {}, best = 0;                   // (what most of its neighbours are)
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++)
                    if ((dy || dx) && in_box(y + dy, x + dx) && !odd[i + dy * W + dx])
                        count[o[i + dy * W + dx] & 15]++;
            for (int c = 1; c < 16; c++)
                if (count[c] > count[best])
                    best = c;
            hull[i] = (uint8_t)best;
        }
    g_hull[t] = undithered(Hecuba, hull);

    Plane white{}, pink{}, spray{}, near_core = core, edge = core, behind = core, light{};
    for (int i = 0; i < W * H; i++) {
        if (core[i] > 0)
            (e[i] == 8 ? pink : white)[i] = 1.0f;
        spray[i] = ((dots[i] && core[i] == 0 ? 1.0f : 0.0f) + (odd[i] ? 1.0f : 0.0f)) / 2.0f;
    }
    blur(white, W, H, 0.9f, 0.9f), blur(pink, W, H, 0.9f, 0.9f), blur(near_core, W, H, 0.9f, 0.9f);
    blur(edge, W, H, 0.55f, 0.55f), blur(behind, W, H, 1.2f, 3.2f), blur(spray, W, H, 1.5f, 3.0f);
    g_vent[t] = Picture();
    float sum = 0, rows = 0;
    int left = W;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const int i = y * W + x;
            float a = std::max(std::min(edge[i] * 1.15f, 1.0f), core[i] * 0.75f);
            if (a < 0.06f)
                a = 0;
            const float all = std::max(near_core[i], 1e-6f);
            g_vent[t].at(y, x)[1] = white[i] / all * a, g_vent[t].at(y, x)[8] = pink[i] / all * a;
            if (a > 0.5f)
                sum += 1, rows += (float)y, left = std::min(left, x);
            g_plume[t][i] = std::clamp(spray[i] * 3.1f + (x + 4 < W ? behind[i + 4] : 0.0f) * 0.35f, 0.0f, 0.75f);
            light[i] = a * 0.8f + g_plume[t][i] * 0.7f;
        }
    g_vent_y[t] = sum > 0 ? rows / sum : (float)kOy, g_vent_x[t] = (float)left + 1;
    g_vent_glow[t] = glow(light, 0.28f, 0.30f);
}

void make_tail(int i)
{
    Drawing d = g_raw[Polyxena][i], shell = d;
    auto mine = [&](int y, int x, uint8_t c) {              // (from the ship's origin)
        switch (i) {
        case 3: return x < -3 && y >= -2;
        case 4: return x < -12 || (x < -3 && y < 0);        // (the claw trails under it)
        case 5: return x < -3 && y < 0;
        case 6: return x < -3 && y < 3;
        }
        return x <= -5 && (c < 3 || c > 5);
    };
    for (int x = 0; x < W; x++) {
        Tail t;
        int top = H, bottom = 0;
        for (int y = 0; y < H; y++) {
            uint8_t& c = d[(size_t)(y * W + x)];
            if (!c)
                continue;
            if (mine(y - kOy, x - kOx, c))
                shell[(size_t)(y * W + x)] = 0, top = std::min(top, y), bottom = y + 1;
            else
                c = 0;
        }
        if (bottom > top) {
            t.there = true, t.top = (float)top, t.bottom = (float)bottom, t.cover = 1.0f;
            for (int n = 0; n < 8; n++) {
                const uint8_t c = d[(size_t)(std::min((int)(top + (n + 0.5f) / 8.0f * (bottom - top)), bottom - 1) * W + x)];
                t.color[n][c ? c : d[(size_t)(top * W + x)]] = 1.0f;
            }
        }
        g_tail[i][x] = t;
    }
    g_shell[i] = picture(shell);
}

float curve(float a, float b, float c, float d, float t)    // (Catmull-Rom, from b to c)
{
    return 0.5f * (2 * b + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t * t + (3 * b - a - 3 * c + d) * t * t * t);
}

// The tail between two, on a curve through the ones before and after them if given.
Tails tail_between(const Tails& a, const Tails& b, float t, const Tails* before = nullptr, const Tails* after = nullptr)
{
    auto tip = [](const Tails& s, int x) {                  // (past its end: from its tip)
        for (int away = 0; away < W; away++)
            for (int at : {x - away, x + away})
                if (at >= 0 && at < W && s[at].there && s[at].cover > 0) {
                    Tail e = s[at];
                    const float middle = (e.top + e.bottom) / 2;
                    e.top = middle - 0.4f, e.bottom = middle + 0.4f, e.cover = 0;
                    return e;
                }
        return Tail();
    };
    Tails o;
    for (int x = 0; x < W; x++) {
        if (!a[x].there && !b[x].there)
            continue;
        const Tail p = a[x].there ? a[x] : tip(a, x), q = b[x].there ? b[x] : tip(b, x);
        float p0 = 2 * p.top - q.top, p1 = 2 * p.bottom - q.bottom, q0 = 2 * q.top - p.top, q1 = 2 * q.bottom - p.bottom;
        if (before && (*before)[x].there)
            p0 = (*before)[x].top, p1 = (*before)[x].bottom;
        if (after && (*after)[x].there)
            q0 = (*after)[x].top, q1 = (*after)[x].bottom;
        Tail& r = o[x];
        r.there = true;
        r.top = curve(p0, p.top, q.top, q0, t), r.bottom = curve(p1, p.bottom, q.bottom, q1, t);
        r.cover = p.cover * (1 - t) + q.cover * t;
        for (int n = 0; n < 8; n++)
            for (int c = 0; c < C; c++)
                r.color[n][c] = p.color[n][c] * (1 - t) + q.color[n][c] * t;
    }
    return o;
}

void draw_tail(const Tails& s, Picture& ship)               // (under the rest)
{
    Picture o;
    for (int x = 0; x < W; x++) {
        if (!s[x].there)
            continue;
        const float top = s[x].top, bottom = std::max(s[x].bottom, top + 0.8f);
        for (int k = std::max(0, (int)std::floor(top * 8)); k < H * 8 && k < (int)std::ceil(bottom * 8); k++) {
            const float y = (k + 0.5f) / 8;
            if (y < top || y >= bottom)
                continue;
            const auto& color = s[x].color[(size_t)std::min((int)((y - top) / (bottom - top) * 8), 7)];
            for (int c = 1; c < C; c++)
                o.at(k / 8, x)[c] += color[c] * s[x].cover / 8;
        }
    }
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const float a = 1.0f - ship.cover(y, x);
            if (a > 0)
                for (int c = 1; c < C; c++)
                    ship.at(y, x)[c] += o.at(y, x)[c] * a;
        }
}

// Electra's and Polyxena's drawings at each tilt: the first, how many, and the frames each lasts.
struct Idle {
    int first, n, step;
};
constexpr Idle kIdle[5] = {{0, 2, 16}, {2, 1, 32}, {3, 4, 8}, {7, 1, 32}, {8, 2, 16}};

Picture idle_picture(int ship, const Picture* from, int tilt, int clock)
{
    const Idle& s = kIdle[tilt];
    if (s.n == 1)
        return from[s.first];
    float t = 0;
    const int i = idle(clock, s.n, s.step, t);
    return morph(from[s.first + i], from[s.first + (i + 1) % s.n], t, ship, 1, tilt, i, ship == Electra);
}

Tails idle_tail(int tilt, int clock)
{
    const Idle& s = kIdle[tilt];
    if (s.n == 1)
        return g_tail[s.first];
    float t = 0;
    const int i = idle(clock, s.n, s.step, t);
    auto at = [&](int d) -> const Tails& { return g_tail[s.first + (i + d + s.n) % s.n]; };
    return s.n == 4 ? tail_between(at(0), at(1), t, &at(-1), &at(2)) : tail_between(at(0), at(1), t);
}

// Faint specks apart from the ship left out, fading as they come and go.
void tidy(Picture& p)
{
    std::array<bool, W * H> m;
    for (int i = 0; i < W * H; i++)
        m[i] = p.cover(i / W, i % W) > 0.05f;
    const std::vector<Group> all = groups(m);
    size_t big = 0;
    for (const Group& g : all)
        big = std::max(big, g.size());
    for (const Group& g : all) {
        if (g.size() == big || g.size() > 8)
            continue;
        float most = 0;
        for (int i : g)
            most = std::max(most, p.cover(i / W, i % W));
        const float t = std::clamp((most - 0.45f) / 0.45f, 0.0f, 1.0f), keep = t * t * (3 - 2 * t);
        for (int i : g)
            for (int c = 1; c < C; c++)
                p.at(i / W, i % W)[c] *= keep;
    }
}

// Hecuba's motes: soft dots drifting back from the vent in her plume. Where each starts in its
// life, its lane and its size; every other one is twice as fast. A loop of 64 frames.
constexpr float kMotes[16][3] = {
    {.2220f, .8707f, .2067f}, {.9186f, .4884f, .6117f}, {.7659f, .5184f, .2968f}, {.1877f, .0807f, .7384f},
    {.4413f, .1583f, .8799f}, {.2741f, .4142f, .2961f}, {.6288f, .5798f, .5999f}, {.2658f, .2847f, .2536f},
    {.3276f, .1442f, .1656f}, {.9639f, .9602f, .1884f}, {.0243f, .2046f, .6998f}, {.7795f, .0229f, .5777f},
    {.0016f, .5155f, .6398f}, {.9856f, .2591f, .8025f}, {.8705f, .9227f, .0022f}, {.4695f, .9815f, .3989f}};
Plane motes(float vent_y, float vent_x, int clock)
{
    Plane a{};
    for (int i = 0; i < 16; i++) {
        const float u = std::fmod(kMotes[i][0] + (float)((clock & 63) * (1 + (i & 1))) / 64.0f, 1.0f);
        const float x = vent_x + 1 - u * 19;
        const float y = vent_y + (kMotes[i][1] - 0.5f) * (4 + 9 * u) - 1 + 1.2f * std::sin(2 * kPi * (u + kMotes[i][0]));
        const float bright = std::min(1.0f, u * 6) * std::pow(1 - u, 0.8f), size = 0.7f + 0.5f * kMotes[i][2];
        for (int py = std::max(0, (int)y - 3); py < H && py <= (int)y + 4; py++)
            for (int px = std::max(0, (int)x - 4); px < W && px <= (int)x + 5; px++) {
                const float dx = px - x, dy = py - y;
                float& to = a[(size_t)(py * W + px)];
                to = std::max(to, bright * std::exp(-(dx * dx / 1.1f + dy * dy / 0.55f) / size));
            }
    }
    return a;
}

const uint8_t* g_rom = nullptr;
bool g_good = false;
bool ready(const uint8_t* rom, size_t size)
{
    if (rom == g_rom)
        return g_good;
    g_rom = rom;
    g_good = false;
    g_matches.clear();
    for (int s = 0; s < 4; s++)
        for (int i = 0; i < 10; i++) {
            if (!smooth_enemies::drawing_pixels(rom, size, kFirst[s] + i, kOx, kOy, W, H, g_raw[s][i].data()))
                return false;
            for (uint8_t c : g_raw[s][i])
                if (c >= C)
                    return false;
        }
    // Electra's idle: the last row of her body has pixels that go from black to the darkest green
    // and back: held.
    for (int i = 4; i <= 6; i++)
        std::copy_n(&g_raw[Electra][3][(kOy - 1) * W], W, &g_raw[Electra][i][(kOy - 1) * W]);
    for (int t = 0; t < 5; t++)
        make_orestes(t), make_hecuba(t);
    for (int i = 0; i < 10; i++)
        g_electra[i] = undithered(Electra, g_raw[Electra][i]), make_tail(i);
    g_good = true;
    return true;
}
}  // namespace

bool usable(const uint8_t* rom, size_t rom_size) { return ready(rom, rom_size); }

int which(int first)
{
    for (int s = 0; s < 4; s++)
        if (first == kFirst[s])
            return s;
    return -1;
}

int drawing(int ship, int tilt, int clock)                  // (as $00DCD0)
{
    const int high = std::clamp(tilt >> 8, 0, 4);
    if (ship == Orestes || ship == Hecuba)
        return high * 2 + (clock >> (ship == Hecuba ? 1 : 0) & 1);
    return kIdle[high].first + (clock & 31) / kIdle[high].step;
}

bool draw(const uint8_t* rom, size_t rom_size, int ship, int tilt, int clock, const uint32_t* colors, uint8_t* rgba)
{
    if (ship < 0 || ship > 3 || !ready(rom, rom_size))
        return false;
    // Two of the five tilts and how far between (one is exact in the middle of its range).
    const float p = std::clamp(tilt / 256.0f - 0.5f, 0.0f, 4.0f);
    const int k = std::min((int)p, 3), q = k + 1;
    const float t = p - k;
    float rgb[C][3];
    for (int c = 0; c < C; c++)
        for (int i = 0; i < 3; i++)
            rgb[c][i] = (float)(colors[c] >> (16 - 8 * i) & 255);

    Picture o;
    float pulse = 1.0f;
    if (ship == Orestes) {
        o = morph(g_orestes[k], g_orestes[q], t, ship, 0, k, 0);
    } else if (ship == Hecuba) {
        o = morph(g_hull[k], g_hull[q], t, ship, 0, k, 0);
        const Picture vent = morph(g_vent[k], g_vent[q], t, ship, 1, k, 0);
        pulse = 0.86f + 0.10f * std::sin(clock * 2 * kPi / 32);
        lay_over(vent, o, pulse);
        const Plane drift = motes(g_vent_y[k] * (1 - t) + g_vent_y[q] * t, g_vent_x[k] * (1 - t) + g_vent_x[q] * t, clock);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                const size_t i = (size_t)(y * W + x);
                const float plume = (g_plume[k][i] * (1 - t) + g_plume[q][i] * t) * 0.62f;
                float a = 1 - (1 - plume * 0.8f) * (1 - drift[i] * 0.85f);
                a *= 1 - 0.6f * o.cover(y, x) * (1 - vent.cover(y, x));     // (fainter over the ship)
                if (a <= 0)
                    continue;
                const float white = std::max(a - 0.55f, 0.0f) * 0.8f;
                float* to = o.at(y, x);
                for (int c = 1; c < C; c++)
                    to[c] *= 1 - a;
                to[8] += a * (1 - white), to[1] += a * white;
            }
    } else {
        const Picture* from = ship == Electra ? g_electra : g_shell;
        o = morph(idle_picture(ship, from, k, clock), idle_picture(ship, from, q, clock), t, ship, 0, k, clock & 31, ship == Electra);
        if (ship == Polyxena)
            draw_tail(tail_between(idle_tail(k, clock), idle_tail(q, clock), t), o);
    }
    if (ship != Hecuba)
        tidy(o);

    for (int y = 0; y < kHeight; y++)
        for (int x = 0; x < kWidth; x++, rgba += 4) {
            float sum[3] = {}, cover = 0;
            if (in_box(y - kPadY, x - kPadX)) {
                const float* w = o.at(y - kPadY, x - kPadX);
                for (int c = 1; c < C; c++)
                    if (w[c] > 0) {
                        cover += w[c];
                        for (int i = 0; i < 3; i++)
                            sum[i] += w[c] * rgb[c][i];
                    }
            }
            const size_t at = (size_t)(y * kWidth + x);
            const float through = 1 - 0.35f * std::min(cover, 1.0f);
            if (ship == Orestes) {
                static const float kTint[3] = {0.45f, 0.92f, 1.0f};
                for (int n = 0; n < 4; n++) {
                    const float g = (g_sail_glow[k][n][at] * (1 - t) + g_sail_glow[q][n][at] * t) * through;
                    for (int i = 0; i < 3; i++)
                        sum[i] += g * kTint[i] * rgb[kSailColors[n]][i];
                }
            } else if (ship == Hecuba) {
                const float g = (g_vent_glow[k][at] * (1 - t) + g_vent_glow[q][at] * t) * through * pulse * 0.96f;
                for (int i = 0; i < 3; i++)
                    sum[i] += g * rgb[8][i];
            }
            for (int i = 0; i < 3; i++)
                rgba[i] = (uint8_t)std::min(sum[i] + 0.5f, 255.0f);
            rgba[3] = (uint8_t)std::min(cover * 255.0f + 0.5f, 255.0f);
        }
    return true;
}

namespace {

constexpr int kTilts = 17;                                  // (kept: a quarter of a drawing's tilt apart)
Underside g_under[4][kTilts];
bool g_under_made[4][kTilts] = {};

const Underside& underside_at(int ship, int step)
{
    Underside& o = g_under[ship][step];
    if (g_under_made[ship][step])
        return o;
    g_under_made[ship][step] = true;
    std::fill(o.reach, o.reach + kUnder, 0.0f);
    o.nose = o.tail = 0;
    static const uint32_t kNone[C] = {};
    constexpr int kClocks = 4;                              // (the middle of the idle's drawings)
    std::vector<uint8_t> px((size_t)kWidth * kHeight * 4);
    for (int n = 0; n < kClocks; n++) {
        std::fill(px.begin(), px.end(), (uint8_t)0);
        draw(g_rom, 0, ship, 0x80 + step * 64, n * 8, kNone, px.data());
        float reach[kUnder], nose = 99, tail = -99;
        std::fill(reach, reach + kUnder, -99.0f);
        for (int y = 0; y < kHeight; y++)
            for (int x = 0; x < kWidth; x++) {
                if (px[(size_t)(y * kWidth + x) * 4 + 3] < 128)
                    continue;
                const float dx = (float)(x - kLeft), dy = (float)(y - kUp);
                const float along = dx * kFallX + dy * kFallY, across = dy * kFallX - dx * kFallY;
                nose = std::min(nose, across), tail = std::max(tail, across);
                for (int i = 0; i < kUnder; i++) {          // (the air rounds what sticks out)
                    const float d = (i - (kUnder - 1) * 0.5f) * kUnderStep - across;
                    reach[i] = std::max(reach[i], along - d * d / 20.0f);
                }
            }
        for (int i = 0; i < kUnder; i++) {
            float sum = 0, all = 0;
            for (int j = std::max(0, i - 3); j <= std::min(kUnder - 1, i + 3); j++) {
                const float w = std::exp(-(j - i) * (j - i) / 3.0f);
                sum += std::max(reach[j], -60.0f) * w, all += w;
            }
            o.reach[i] += sum / all / kClocks;
        }
        o.nose += nose / kClocks, o.tail += tail / kClocks;
    }
    const float half = std::max((o.tail - o.nose) * 0.5f, 1.0f), mid = (o.tail + o.nose) * 0.5f;
    const float top = *std::max_element(o.reach, o.reach + kUnder);
    o.most = -99;
    for (int i = 0; i < kUnder; i++) {
        const float q = ((i - (kUnder - 1) * 0.5f) * kUnderStep - mid) / half;
        o.reach[i] += (top + 1.0f - 13.0f * q * q - o.reach[i]) * 0.45f;
        o.most = std::max(o.most, o.reach[i]);
    }
    return o;
}

}  // namespace

bool underside(int ship, int tilt, Underside& out)
{
    if (ship < 0 || ship > 3 || !g_good)
        return false;
    const float p = std::clamp((tilt - 0x80) / 64.0f, 0.0f, kTilts - 1.0f);
    const int k = std::min((int)p, kTilts - 2);
    const float t = p - k;
    const Underside &a = underside_at(ship, k), &b = underside_at(ship, k + 1);
    for (int i = 0; i < kUnder; i++)
        out.reach[i] = a.reach[i] * (1 - t) + b.reach[i] * t;
    out.nose = a.nose * (1 - t) + b.nose * t, out.tail = a.tail * (1 - t) + b.tail * t;
    out.most = a.most * (1 - t) + b.most * t;
    return true;
}

}  // namespace ships
