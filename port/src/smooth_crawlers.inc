// Smooth Animations: the squids, the large jellyfish, the worms and the blue drip creature (included
// by smooth_enemies.cpp, after smooth_flappers.inc, whose curves and outlines it uses).
//
// Stage 1's squids: the diving one ($2CE, four drawings of a stroke for each of 6 tilts) has its tilt
// in +$44 ($1000 a drawing, 22.5 degrees; $8000 level, $B000 the steepest it goes) and its stroke by
// +$4A, 16 frames; drawn as the nearest tilt's drawings morphed and turned the rest of the way. Made
// between $7000 and $7FFF it shows a drawing past its own, a cloud's, for its first frames; here the
// squid. The level one ($2E2, the last tilt's drawings, 32 frames a stroke) is morphed.
//
// Stage 5's large jellyfish ($4E6): the ROM has 8 drawings of its bell pulsing and the places of its
// skirt for each ($011B46), but the game never moves on from the first. Here they play, 8 frames
// each, by its bob (+$4A, $100 a frame), row by row between the bells' landmarks. The game shows the
// bell and the skirt ($4EE) in turns, every other frame, and still does.
//
// The worms ($44B) of stage 4 and the last boss: on the mounds a wave (code $00BFBE, 4 frames a
// drawing, by +$4A), falling a curl (2 frames a drawing). Bent along their middle line, as the bats'
// wings.
//
// Stage 4's blue drip ($47A, 0-7 its stretch, by the table at $00BD28 of its +$4A) is morphed, the
// long holds still; the spiked creature at its tip (8-14, the table at $00BDC8 of the drip's +$4A)
// gets a shape half-way between two drawings in the first frame of each.
namespace crawlers {

using flappers::Curve;
using flappers::kCurve;
using turners::Fine;
using turners::Pt;
using turners::rgb_of;

// Where v is between knots (place, value), straight from one to the next.
float knots(const float (*k)[2], int n, float v)
{
    for (int i = 0; i + 1 < n; i++)
        if (v < k[i + 1][0])
            return v <= k[i][0] ? k[i][1] : k[i][1] + (k[i + 1][1] - k[i][1]) * (v - k[i][0]) / (k[i + 1][0] - k[i][0]);
    return k[n - 1][1];
}

// ---- The squids
constexpr int kDiver = 0x2CE, kLevel = 0x2E2, kTilts = 0x2D6;
// The diving stroke at its +$4A: 0-4, 4 being 0 again; -1 if it doesn't show `drawing`.
float dive_stroke(int count, int heading, int drawing)
{
    static const uint8_t shown[8] = {0, 0, 0, 0, 1, 2, 3, 3};
    static const float k[6][2] = {{-2.5f, 3}, {3.5f, 4}, {8.5f, 5}, {10.5f, 6}, {13.5f, 7}, {19.5f, 8}};
    count &= 15;
    if ((((~heading & 0xF000) - 0x2000) >> 12 & 15) * 4 + shown[count >> 1] != drawing)
        return -1;
    return std::fmod(knots(k, 6, (float)count), 4.0f);
}
float level_stroke(int count, int drawing)
{
    static const uint8_t shown[8] = {0, 0, 0, 1, 1, 2, 3, 2};
    static const float k[7][2] = {{-2.5f, 2}, {5.5f, 0}, {15.5f, 1}, {21.5f, 2}, {25.5f, 3}, {29.5f, 2}, {37.5f, 0}};
    count &= 31;
    return shown[count >> 2] == drawing ? knots(k, 7, (float)count) : -1;
}
// Drawings first + floor(p) and the next moved towards each other (as morph), turned `degrees` clockwise.
Picture squid(int first, float p, float degrees, const uint32_t* colors)
{
    const int i = std::min((int)p, 3);
    const auto found = motions().find(first + i);
    if (found == motions().end() || std::fabs(degrees) < 0.01f)
        return morph(first, 4, p, colors);
    const float t = p - (float)i, th = degrees * 3.14159265f / 180, co = std::cos(th), si = std::sin(th);
    const Motion& m = found->second;
    const Indexed &a = g_drawings.get(first + i), &b = g_drawings.get(m.to);
    Fine f(36, 2);
    for (int y = 0; y < f.n; y++)
        for (int x = 0; x < f.n; x++) {
            const float sx = f.place(x), sy = f.place(y), X = sx * co + sy * si, Y = -sx * si + sy * co;
            const int mx = turners::down(X) - m.left, my = turners::down(Y) - m.top;
            if (mx < 0 || my < 0 || mx >= m.w || my >= m.h)
                continue;
            const int8_t* q = m.moves + ((size_t)my * m.w + mx) * 2;
            const float dy = q[0] * m.unit, dx = q[1] * m.unit;
            const uint8_t va = a.at(turners::down((X - t * dx) * kBig) + a.ox, turners::down((Y - t * dy) * kBig) + a.oy);
            const uint8_t vb = b.at(turners::down((X + (1 - t) * dx) * kBig) + b.ox, turners::down((Y + (1 - t) * dy) * kBig) + b.oy);
            const float wa = va ? 1 - t : 0, wb = vb ? t : 0;
            if (wa + wb < 0.5f)
                continue;
            float A[3], B[3], c[3];
            rgb_of(colors[va], A), rgb_of(colors[vb], B);
            for (int k = 0; k < 3; k++)
                c[k] = (A[k] * wa + B[k] * wb) / (wa + wb);
            f.over(x, y, c, 1);
        }
    return f.picture();
}

// ---- The large jellyfish
constexpr int kBell = 0x4E6, kSkirt = 0x4EE;
// The bell's landmarks in each drawing (rows from the origin): its top, white collar, the rim's
// start and end, dots, the band's end, its bottom.
const float kMarks[8][7] = {{-26, -19, 1, 6, 12, 18, 27}, {-24, -17, 0, 5, 13, 19, 29}, {-23, -16, -1, 3, 14, 20, 31},
                            {-23, -16, 0, 3, 13, 19, 29}, {-25, -18, 3, 7, 11, 17, 26}, {-27, -21, 7, 10, 10.5f, 16, 25},
                            {-29, -23, 9, 12, 12.5f, 14, 22}, {-27, -20, 5, 9, 10, 16, 24}};
const float kSkirts[8] = {0x1B, 0x1D, 0x1F, 0x1D, 0x1A, 0x19, 0x16, 0x18};
constexpr int kSkirtNow = 0x16;                     // (where the game puts it, always)
float bell_pulse(uint16_t bob) { return std::fmod(((float)(bob >> 8 & 63) - 3.5f) / 8 + 8, 8.0f); }
int skirt_move(float p)
{
    const int k = std::min((int)p, 7);
    return (int)std::lround(kSkirts[k] + (kSkirts[(k + 1) % 8] - kSkirts[k]) * (p - (float)k)) - kSkirtNow;
}
// Half the width of a row (from the origin) of a drawing.
float half_width(const Indexed& d, int row)
{
    const int y = row + d.oy;
    if (y < 0 || y >= d.h)
        return 0;
    int from = -1, to = 0;
    for (int x = 0; x < d.w; x++)
        if (d.px[(size_t)y * d.w + x]) {
            if (from < 0)
                from = x;
            to = x + 1;
        }
    return from < 0 ? 0 : (float)(to - from) / 2;
}
Picture bell(float p, const uint32_t* colors)
{
    const int k = std::min((int)p, 7), n = (k + 1) % 8;
    const float t = p - (float)k;
    const Indexed* d[2] = {&g_drawings.native(kBell + k), &g_drawings.native(kBell + n)};
    float marks[7];
    for (int i = 0; i < 7; i++)
        marks[i] = kMarks[k][i] + (kMarks[n][i] - kMarks[k][i]) * t;
    Fine f(40, 2);
    for (int y = 0; y < f.n; y++) {
        const float Y = f.place(y);
        if (Y < marks[0] || Y >= marks[6])
            continue;
        int i = 0;
        while (i < 5 && Y >= marks[i + 1])
            i++;
        const float u = (Y - marks[i]) / std::max(marks[i + 1] - marks[i], 1e-3f);
        int row[2];
        float half[2];
        for (int s = 0; s < 2; s++) {
            const float* m = kMarks[s ? n : k];
            row[s] = turners::down(m[i] + (m[i + 1] - m[i]) * u);
            half[s] = half_width(*d[s], row[s]);
        }
        const float w = half[0] * (1 - t) + half[1] * t;
        if (w <= 0)
            continue;
        for (int x = 0; x < f.n; x++) {
            const float X = f.place(x);
            if (std::fabs(X) >= w)
                continue;
            float c[2][3], o[3];
            uint8_t v[2];
            for (int s = 0; s < 2; s++) {
                v[s] = d[s]->at(turners::down(X * half[s] / w) + d[s]->ox, row[s] + d[s]->oy);
                rgb_of(colors[v[s]], c[s]);
            }
            const float wa = v[0] ? 1 - t : 0, wb = v[1] ? t : 0;
            if (wa + wb <= 0)
                continue;
            for (int s = 0; s < 3; s++)
                o[s] = (c[0][s] * wa + c[1][s] * wb) / (wa + wb);
            f.over(x, y, o, 1);
        }
    }
    return f.picture();
}

// ---- The worms
constexpr int kWorm = 0x44B, kPoints = 11, kLong = 90, kWide = 41;
constexpr float kThick = 5;                         // (pixels either side of the line)
// The middle line of each drawing, its left end first, from the origin.
const Pt kWormLines[30][kPoints] = {
    {{-7.51f, -0.49f}, {-7.09f, -0.38f}, {-5.71f, -0.03f}, {-3.82f, 0.02f}, {-1.96f, -0.01f}, {-0.14f, 0.02f}, {1.7f, -0.01f}, {3.54f, -0.01f}, {5.36f, 0.02f}, {6.95f, 0.26f}, {7.42f, 0.34f}},   // 0
    {},
    {},
    {},
    {},
    {},
    {},
    {},
    {{-7.51f, -0.49f}, {-7.09f, -0.38f}, {-5.71f, -0.03f}, {-3.88f, 0.11f}, {-2.28f, 1.03f}, {-0.42f, 1}, {1.42f, 1}, {3.36f, 0.54f}, {5.27f, 0.16f}, {6.95f, 0.26f}, {7.45f, 0.29f}},   // 8
    {{-6.55f, -0.5f}, {-6.19f, -0.42f}, {-5, -0.12f}, {-3.63f, 0.68f}, {-2.28f, 1.71f}, {-0.81f, 2.03f}, {0.84f, 2.01f}, {2.56f, 1.75f}, {4.3f, 0.8f}, {5.88f, 0.1f}, {6.36f, -0.1f}},
    {{-2.59f, -2.43f}, {-2.63f, -2.02f}, {-2.77f, -0.66f}, {-3.48f, 1.02f}, {-3.06f, 2.75f}, {-1.86f, 4.08f}, {0.7f, 4.39f}, {2.88f, 3.02f}, {3.52f, 0.83f}, {2.95f, -1.57f}, {2.78f, -2.3f}},
    {{-7.51f, -0.49f}, {-7.09f, -0.38f}, {-5.71f, -0.03f}, {-3.79f, -0.26f}, {-1.94f, -0.87f}, {-0.06f, -1.01f}, {1.78f, -0.99f}, {3.59f, -0.66f}, {5.36f, 0.02f}, {6.95f, 0.26f}, {7.42f, 0.34f}},
    {{-5.59f, 0.47f}, {-5.25f, 0.42f}, {-4.14f, 0.23f}, {-3.03f, -0.92f}, {-1.74f, -1.69f}, {-0.3f, -2.03f}, {1.23f, -2}, {2.85f, -1.66f}, {4.51f, -0.66f}, {5.97f, -0.07f}, {6.4f, 0.11f}},
    {{-2.59f, 2.43f}, {-2.63f, 2.02f}, {-2.77f, 0.66f}, {-3.48f, -1.02f}, {-3.06f, -2.75f}, {-1.91f, -4.15f}, {0.53f, -4.46f}, {2.83f, -3.29f}, {3.52f, -0.83f}, {2.95f, 1.57f}, {2.78f, 2.3f}},
    {{-7.5f, 0.49f}, {-7.05f, 0.38f}, {-5.56f, -0.01f}, {-3.56f, 0.01f}, {-1.65f, -0.01f}, {0.3f, 0.02f}, {2.08f, -0.44f}, {3.76f, -1.11f}, {5.4f, -1.95f}, {6.91f, -2.46f}, {7.37f, -2.61f}},
    {{-7.53f, 0.49f}, {-7.12f, 0.38f}, {-5.76f, 0.03f}, {-3.89f, -0.01f}, {-2.14f, -0.25f}, {-0.59f, -0.73f}, {1, -1.5f}, {2.27f, -2.72f}, {3.55f, -3.92f}, {5, -4.47f}, {5.43f, -4.63f}},
    {{-7.55f, 0.5f}, {-7.19f, 0.42f}, {-6, 0.12f}, {-4.41f, -0.09f}, {-2.71f, 0.01f}, {-1.23f, -0.5f}, {0, -1.53f}, {1.13f, -2.71f}, {1.98f, -4.2f}, {2.98f, -5.34f}, {3.28f, -5.68f}},
    {{-7.61f, 0.48f}, {-7.3f, 0.43f}, {-6.24f, 0.25f}, {-4.91f, -0.13f}, {-3.43f, -0.32f}, {-2.27f, -1.23f}, {-1.42f, -2.54f}, {-0.45f, -3.59f}, {0.17f, -5.16f}, {0.88f, -6.41f}, {1.1f, -6.79f}},
    {{-7.5f, -0.49f}, {-7.05f, -0.38f}, {-5.56f, 0.01f}, {-3.56f, -0.01f}, {-1.65f, 0.01f}, {0.3f, -0.02f}, {2.12f, 0.36f}, {3.83f, 0.82f}, {5.42f, 1.78f}, {7.02f, 2.12f}, {7.49f, 2.22f}},
    {{-7.53f, -0.49f}, {-7.12f, -0.38f}, {-5.76f, -0.03f}, {-3.89f, 0.01f}, {-2.09f, 0}, {-0.55f, 0.68f}, {1, 1.5f}, {2.42f, 2.46f}, {3.67f, 3.62f}, {5.09f, 4.12f}, {5.52f, 4.26f}},
    {{-7.55f, -0.5f}, {-7.19f, -0.42f}, {-6, -0.12f}, {-4.41f, 0.09f}, {-2.71f, -0.01f}, {-1.14f, 0.24f}, {0.11f, 1.33f}, {1.3f, 2.33f}, {2.09f, 4.02f}, {3.03f, 5.15f}, {3.31f, 5.49f}},
    {{-6.55f, -1.56f}, {-6.43f, -1.3f}, {-6.02f, -0.42f}, {-4.71f, 0.25f}, {-3.49f, 1.01f}, {-2.18f, 1.81f}, {-1.16f, 2.85f}, {-0.52f, 4.14f}, {0.28f, 5.5f}, {0.36f, 7.05f}, {0.38f, 7.52f}},
    {{-7.5f, -2.49f}, {-7.05f, -2.38f}, {-5.56f, -1.99f}, {-3.74f, -1.47f}, {-1.93f, -0.98f}, {-0.4f, -0.12f}, {1.51f, 0}, {3.43f, -0.01f}, {5.35f, 0.01f}, {6.91f, 0.46f}, {7.38f, 0.6f}},
    {{-5.46f, -4.55f}, {-5.12f, -4.38f}, {-3.97f, -3.82f}, {-2.59f, -2.74f}, {-1.24f, -1.49f}, {0.43f, -0.8f}, {1.92f, 0.04f}, {3.75f, 0.02f}, {5.54f, 0.02f}, {7, 0.47f}, {7.43f, 0.6f}},
    {{-4.52f, -5.52f}, {-4.14f, -5.41f}, {-2.87f, -5.04f}, {-1.69f, -3.9f}, {-0.67f, -2.17f}, {0.52f, -0.89f}, {2.13f, -0.09f}, {3.84f, 0.06f}, {5.61f, 0.04f}, {7.02f, 0.47f}, {7.44f, 0.6f}},
    {{-0.55f, -7.56f}, {-0.43f, -7.3f}, {-0.02f, -6.42f}, {0.19f, -4.95f}, {0.49f, -3.5f}, {1.04f, -2.24f}, {2.54f, -1.42f}, {3.59f, -0.45f}, {5.26f, 0.09f}, {6.55f, 0.64f}, {6.93f, 0.8f}},
    {{-7.52f, 2.49f}, {-7.09f, 2.38f}, {-5.68f, 2.02f}, {-3.9f, 1.56f}, {-2.45f, 0.44f}, {-0.77f, 0.02f}, {1.06f, 0}, {2.9f, 0}, {4.75f, 0}, {6.42f, -0.27f}, {6.92f, -0.35f}},
    {{-5.52f, 4.51f}, {-5.14f, 4.41f}, {-3.87f, 4.08f}, {-2.47f, 3.17f}, {-1.27f, 1.79f}, {-0.09f, 0.56f}, {1.38f, -0.12f}, {3.22f, -0.01f}, {4.93f, -0.01f}, {6.49f, -0.28f}, {6.95f, -0.36f}},
    {{-3.58f, 6.5f}, {-3.42f, 6.19f}, {-2.88f, 5.19f}, {-1.77f, 3.83f}, {-0.73f, 2.62f}, {0.27f, 1.23f}, {1.67f, 0.23f}, {3.32f, -0.35f}, {5.58f, -0.16f}, {7.05f, -0.49f}, {7.49f, -0.59f}},
    {{-0.55f, 7.56f}, {-0.43f, 7.3f}, {-0.02f, 6.42f}, {0.32f, 4.99f}, {0.68f, 3.65f}, {1.42f, 2.41f}, {2.6f, 1.4f}, {3.81f, 0.47f}, {5.53f, -0.07f}, {6.29f, -1.07f}, {6.51f, -1.37f}},
};
// What a worm shows: from one drawing to the next, and how far on.
struct Bend { int from = -1, to = 0; float t = 0; };
Bend bend(bool mound, int count, int second, int drawing)
{
    // The mound swells 1-4 and back to 0 (flat), then 5-8 and back.
    auto wave = [](int i) { const int k = i & 7, up = k < 4 ? k + 1 : 7 - k; return up && (i & 8) ? up + 4 : up; };
    static const uint8_t curl[11] = {0, 8, 9, 10, 9, 8, 0, 11, 12, 13, 12};
    if (mound) {
        if (second != 13 && second != 21)
            return {};
        auto at = [&](int i) { return wave(i) ? wave(i) + second : 0; };
        const int i = count >> 2 & 15;
        if (at(i) != drawing)
            return {};
        const float t = ((float)(count & 3) - 1.5f) / 4;
        return t < 0 ? Bend{at(i - 1), at(i), 1 + t} : Bend{at(i), at(i + 1), t};
    }
    if (count >= 22 || curl[count / 2] != drawing)
        return {};
    return count & 1 ? Bend{drawing, drawing, 0} : Bend{curl[(count / 2 + 10) % 11], drawing, 0.5f};
}
struct Straight {                                   // (see flappers::Wing)
    Curve line;
    std::vector<float> away;
    std::vector<uint8_t> color;
};
const Straight& straight(int d)
{
    static std::map<int, Straight> kept;
    static const uint8_t* rom = nullptr;
    if (rom != g_drawings.rom)
        kept.clear(), rom = g_drawings.rom;
    Straight& w = kept[d];
    if (!w.away.empty())
        return w;
    w.line = flappers::curve_through(kWormLines[d], kPoints);
    Pt p[kLong], n[kLong];
    flappers::along(w.line, kLong, 4, p, n);
    const Indexed& a = g_drawings.native(kWorm + d);
    w.color.assign(kLong * kWide, 0);
    for (int i = 0; i < kLong; i++)
        for (int j = 0; j < kWide; j++) {
            const float s = -kThick + 2 * kThick * (float)j / (kWide - 1);
            w.color[(size_t)(i * kWide + j)] = a.at((int)std::floor(p[i].x + n[i].x * s) + a.ox, (int)std::floor(p[i].y + n[i].y * s) + a.oy);
        }
    w.away = flappers::outline(w.color, kLong, kWide);
    return w;
}
Picture worm(int from, int to, float t, const uint32_t* colors)
{
    if (from == to || t <= 0 || t >= 1)
        return morph(kWorm + (t >= 1 ? to : from), 0, 0, colors);
    const Straight &A = straight(from), &B = straight(to);
    // Each piece of the line turned and stretched part of the way, about the line's middle.
    constexpr float kTurn = 6.2831853f;
    float a[kCurve - 1], b[kCurve - 1], mean = 0;
    auto angles = [&](const Curve& c, float* o) {
        for (int i = 0; i + 1 < kCurve; i++) {
            o[i] = std::atan2(c.p[i + 1].y - c.p[i].y, c.p[i + 1].x - c.p[i].x);
            if (i)
                o[i] = o[i - 1] + std::remainder(o[i] - o[i - 1], kTurn);
        }
    };
    angles(A.line, a), angles(B.line, b);
    for (int i = 0; i + 1 < kCurve; i++)
        mean += (b[i] - a[i]) / (kCurve - 1);
    const float round = kTurn * std::round(mean / kTurn), l = (A.line.length * (1 - t) + B.line.length * t) / (kCurve - 1);
    Curve c;
    c.length = l * (kCurve - 1);
    Pt at, off;
    for (int i = 0; i < kCurve; i++) {
        if (i) {
            const float th = a[i - 1] + (b[i - 1] - a[i - 1] - round) * t;
            at.x += std::cos(th) * l, at.y += std::sin(th) * l;
        }
        c.p[i] = at;
        off.x += (A.line.p[i].x * (1 - t) + B.line.p[i].x * t - at.x) / kCurve;
        off.y += (A.line.p[i].y * (1 - t) + B.line.p[i].y * t - at.y) / kCurve;
    }
    for (Pt& q : c.p)
        q.x += off.x, q.y += off.y;
    Pt p[kLong], n[kLong];
    flappers::along(c, kLong, 4, p, n);
    Fine f(12, 2);
    for (int y = 0; y < f.n; y++)
        for (int x = 0; x < f.n; x++) {
            const float X = f.place(x), Y = f.place(y);
            auto far = [&](int i) { const float dx = X - p[i].x, dy = Y - p[i].y; return dx * dx + dy * dy; };
            int best = 0;
            float least = 1e9f;
            for (int i = 0; i < kLong; i++)
                if (const float v = far(i); v < least)
                    least = v, best = i;
            const float s = (X - p[best].x) * n[best].x + (Y - p[best].y) * n[best].y;
            const int j = (int)std::lround((s + kThick) / (2 * kThick) * (kWide - 1));
            if (j < 0 || j >= kWide || std::sqrt(least) - std::fabs(s) >= 0.4f)
                continue;
            const size_t k = (size_t)(best * kWide + j);
            if (A.away[k] * (1 - t) + B.away[k] * t > 0)
                continue;
            float o[3];
            rgb_of(colors[(t < 0.5f ? A : B).color[k]], o);
            f.over(x, y, o, 1);
        }
    return f.picture();
}

// ---- The blue drip and its creature
constexpr int kDrip = 0x47A;
constexpr uint32_t kDripCode = 0x00BCA0;
// The frame of its 119 (86 of its table, then 33 at rest) that the drip shows, its +$4A after it.
int drip_frame(uint16_t count)
{
    const int c = (int16_t)count;
    return c >= 1 && c <= 0x56 ? c - 1 : c <= 0 && c >= -32 ? 0x56 + 32 + c : -1;
}
float drip(int frame)
{
    static const float k[17][2] = {{1, 0}, {5.5f, 1}, {9.5f, 2}, {13.5f, 3}, {17, 4}, {20, 5}, {23, 6}, {27, 7}, {61, 7},
                                   {65, 6}, {68, 5}, {71, 4}, {74.5f, 3}, {79, 2}, {83.5f, 1}, {88, 0}, {119, 0}};
    return knots(k, 17, (float)frame);
}
// The creature half-way between two drawings: its outline between theirs, in the second's colours
// (mixed, its highlights went dull every other frame).
Picture splash(int from, int to, const uint32_t* colors)
{
    constexpr int K = 2, R = 24, N = 2 * R * K;     // (texels a pixel, reach)
    std::vector<uint8_t> in[2];
    std::vector<float> away[2];
    for (int s = 0; s < 2; s++) {
        const Indexed& d = g_drawings.native(kDrip + (s ? to : from));
        in[s].resize((size_t)N * N);
        for (int y = 0; y < N; y++)
            for (int x = 0; x < N; x++)
                in[s][(size_t)y * N + x] = d.at(x / K - R + d.ox, y / K - R + d.oy);
        away[s] = flappers::outline(in[s], N, N);
    }
    Fine f(R, K);
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            const size_t k = (size_t)y * N + x;
            if (away[0][k] + away[1][k] > 0)
                continue;
            float c[3];
            rgb_of(colors[in[1][k]], c);
            f.over(x, y, c, 1);
        }
    return f.picture();
}

}  // namespace crawlers
