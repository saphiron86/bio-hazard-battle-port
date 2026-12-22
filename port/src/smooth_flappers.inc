// Smooth Animations: thin wings and tails (included by smooth_enemies.cpp, after smooth_turners.inc,
// whose sampling it uses). A morph tears lines a pixel or two wide, so these follow a bone or a line
// traced through the game's drawings.
//
// Stage 4's green bats ($46C: 0-5 a flap seen from the side, 6-11 from the front, 12-13 turning,
// left as they are): the body stands still; each wing is straightened along its bone (5 points in
// each drawing), the shapes of two drawings blended there by their outlines' distances, and the
// result bent to the bone between them.
//
// The last boss's shell flyer ($69D) and stage 2's ($2ED; 5 drawings, 4 frames each, by the count at +$4A): the head is
// the same in all; the tail is redrawn along its line, a smooth curve through the 5 drawings', with
// the glint that runs down it and the dark strand it leaves behind.
namespace flappers {

using turners::Fine;
using turners::Pt;
using turners::rgb_of;

// ---- The green bats
constexpr int kBat = 0x46C;
constexpr int kAcross = 73, kAlong = 120;           // (a straightened wing: samples across and along its bone)
constexpr float kHalf = 9.0f;                       // (pixels either side of the bone)
constexpr int kBone = 5, kCurve = 81;
constexpr float kOx = 17, kOy = 15;                 // (the origin in the bones' coordinates)
// Shoulder to tip, a drawing each. From the front: from the middle line, the right wing.
const Pt kBones[12][kBone] = {
    {{6, 12.5f}, {8.5f, 14}, {11, 15.5f}, {13, 17}, {15.5f, 18.5f}},
    {{7, 14}, {9, 12.2f}, {12.5f, 12.3f}, {16, 13}, {20.5f, 13.3f}},
    {{10, 13}, {11, 11}, {12, 9}, {13.2f, 7.5f}, {14.5f, 6}},
    {{9.5f, 13}, {10.5f, 10.5f}, {11.5f, 8.5f}, {12.5f, 6.5f}, {14, 4.5f}},
    {{7, 14}, {10, 13.3f}, {14, 12.5f}, {17.5f, 12.2f}, {22, 11.6f}},
    {{9, 14.5f}, {11, 17}, {12, 20}, {13.5f, 23}, {16.5f, 25.5f}},
    {{2, 14.5f}, {4, 13.8f}, {6, 13.5f}, {8.5f, 16}, {11.5f, 18.5f}},
    {{2, 15.5f}, {4, 14.5f}, {6, 13.3f}, {8.5f, 13}, {11.5f, 13.5f}},
    {{2, 14.5f}, {2.6f, 12.5f}, {3.4f, 10.3f}, {4.6f, 8.2f}, {6.5f, 6.5f}},
    {{2, 14.8f}, {4.5f, 13.5f}, {6.5f, 10.5f}, {8.5f, 7.2f}, {11.5f, 4.5f}},
    {{2, 15}, {5, 13.8f}, {8.5f, 12.2f}, {12, 12}, {15.5f, 12.8f}},
    {{2, 14.5f}, {4.5f, 15.8f}, {7, 18.5f}, {9.3f, 21.5f}, {11.5f, 25}}};

struct Bone { Pt p[kBone]; };
Bone bone(int d, int side)
{
    Bone b;
    for (int i = 0; i < kBone; i++)
        b.p[i] = d < 6 ? kBones[d][i] : Pt{kOx + kBones[d][i].x * (float)side, kBones[d][i].y};
    return b;
}

struct Curve { Pt p[kCurve]; float length = 0; };
// A smooth curve through n points (32 at most), run straight on at both ends; evenly spaced.
Curve curve_through(const Pt* in, int n)
{
    Pt e[34];
    std::copy_n(in, n, e + 1);
    e[0] = {2 * e[1].x - e[2].x, 2 * e[1].y - e[2].y};
    e[n + 1] = {2 * e[n].x - e[n - 1].x, 2 * e[n].y - e[n - 1].y};
    constexpr int N = 200;
    Pt q[N];
    float at[N] = {};
    for (int i = 0; i < N; i++) {
        const float u = (float)i * (float)(n - 1) / (N - 1);
        const int k = std::min((int)u, n - 2);
        const float f = u - (float)k;
        auto curve = [&](float A, float B, float C, float D) {
            return 0.5f * (2 * B + (C - A) * f + (2 * A - 5 * B + 4 * C - D) * f * f + (3 * B - A - 3 * C + D) * f * f * f);
        };
        q[i] = {curve(e[k].x, e[k + 1].x, e[k + 2].x, e[k + 3].x), curve(e[k].y, e[k + 1].y, e[k + 2].y, e[k + 3].y)};
        if (i)
            at[i] = at[i - 1] + std::hypot(q[i].x - q[i - 1].x, q[i].y - q[i - 1].y);
    }
    Curve c;
    c.length = at[N - 1];
    for (int i = 0, k = 1; i < kCurve; i++) {
        const float u = at[N - 1] * (float)i / (kCurve - 1);
        while (k + 1 < N && at[k] < u)
            k++;
        const float t = at[k] > at[k - 1] ? std::min((u - at[k - 1]) / (at[k] - at[k - 1]), 1.0f) : 0;
        c.p[i] = {q[k - 1].x + (q[k].x - q[k - 1].x) * t, q[k - 1].y + (q[k].y - q[k - 1].y) * t};
    }
    return c;
}

// `count` points along it, from 0.3 of its length before the start to 0.3 past the end, and the
// normals there (taken over `reach` points either side).
void along(const Curve& c, int count, int reach, Pt* p, Pt* n)
{
    Pt g[kCurve];
    for (int i = 0; i < kCurve; i++) {
        const Pt &a = c.p[std::max(i - reach, 0)], &z = c.p[std::min(i + reach, kCurve - 1)];
        const float l = std::max(std::hypot(z.x - a.x, z.y - a.y), 1e-6f);
        g[i] = {(z.x - a.x) / l, (z.y - a.y) / l};
    }
    for (int i = 0; i < count; i++) {
        const float s = -0.3f + 1.6f * (float)i / (float)(count - 1), in = std::clamp(s, 0.0f, 1.0f), k = in * (kCurve - 1);
        const int a = std::min((int)k, kCurve - 2);
        const float f = k - (float)a, past = (s - in) * c.length;
        const Pt T = {g[a].x + (g[a + 1].x - g[a].x) * f, g[a].y + (g[a + 1].y - g[a].y) * f};
        p[i] = {c.p[a].x + (c.p[a + 1].x - c.p[a].x) * f + T.x * past, c.p[a].y + (c.p[a + 1].y - c.p[a].y) * f + T.y * past};
        n[i] = {-T.y, T.x};
    }
}

struct Rail { Pt p[kAlong], n[kAlong]; };
Rail rail(const Bone& b)
{
    Rail r;
    along(curve_through(b.p, kBone), kAlong, 1, r.p, r.n);
    return r;
}

// A shape (colour indices, 0 none, rows x across): how far each place is from its outline (below 0
// inside), by two sweeps; `in` gets, outside it, the nearest colour.
std::vector<float> outline(std::vector<uint8_t>& in, int rows, int across)
{
    const int N = rows * across;
    const std::vector<uint8_t> was = in;
    auto sweep = [&](bool inside, std::vector<uint8_t>* color) {
        std::vector<float> f((size_t)N);
        for (int k = 0; k < N; k++)
            f[(size_t)k] = (was[(size_t)k] != 0) == inside ? 0.0f : 40.0f;
        for (int back = 0; back < 2; back++)
            for (int k = 0; k < N; k++) {
                const int at = back ? N - 1 - k : k, i = at / across, j = at % across, s = back ? 1 : -1;
                const int near[4][2] = {{s, 0}, {0, s}, {s, s}, {s, -s}};
                for (int m = 0; m < 4; m++) {
                    const int I = i + near[m][0], J = j + near[m][1];
                    if (I < 0 || J < 0 || I >= rows || J >= across)
                        continue;
                    const size_t o = (size_t)(I * across + J);
                    if (const float v = f[o] + (m < 2 ? 1.0f : 1.4142f); v < f[(size_t)at]) {
                        f[(size_t)at] = v;
                        if (color)
                            (*color)[(size_t)at] = (*color)[o];
                    }
                }
            }
        return f;
    };
    std::vector<float> away = sweep(true, &in);
    const std::vector<float> deep = sweep(false, nullptr);
    for (size_t k = 0; k < away.size(); k++)
        away[k] -= deep[k];
    return away;
}

// The body: the pixels of drawing 2 (side) or 9 (front) that aren't its wings. In the bones' pixels.
uint8_t body(bool front, int x, int y)
{
    if (front ? !(x >= 14 && x < 20 && y >= 11) || ((x < 15 || x >= 19) && y < 14) : !(y >= 13 || x < 5))
        return 0;
    const Indexed& d = g_drawings.native(kBat + (front ? 9 : 2));
    return d.at(x - (int)kOx + d.ox, y - (int)kOy + d.oy);
}

// A wing straightened along its bone: how far each place is from its outline (below 0 inside), and
// the colour there, outside it the nearest one's.
struct Wing {
    std::vector<float> away;
    std::vector<uint8_t> color;
};
const Wing& wing(int d, int side)
{
    static std::map<std::pair<int, int>, Wing> kept;
    static const uint8_t* rom = nullptr;
    if (rom != g_drawings.rom)
        kept.clear(), rom = g_drawings.rom;
    Wing& w = kept[{d, side}];
    if (!w.away.empty())
        return w;
    const Indexed& a = g_drawings.native(kBat + d);
    const Rail r = rail(bone(d, side));
    constexpr int N = kAlong * kAcross;
    std::vector<uint8_t> in(N, 0);
    for (int i = 0; i < kAlong; i++)
        for (int j = 0; j < kAcross; j++) {
            const float n = (-kHalf + 2 * kHalf * (float)j / (kAcross - 1)) * (d >= 6 ? (float)side : 1.0f);
            const float X = r.p[i].x + r.n[i].x * n, Y = r.p[i].y + r.n[i].y * n;
            const int x = (int)std::floor(X), y = (int)std::floor(Y);
            const uint8_t v = a.at(x - (int)kOx + a.ox, y - (int)kOy + a.oy);
            if (v && v != body(d >= 6, x, y) && (d < 6 || (X - kOx) * (float)side > 0))
                in[(size_t)(i * kAcross + j)] = v;
        }
    w.away = outline(in, kAlong, kAcross);
    w.color = std::move(in);
    return w;
}

// The place in its flap (0-6, going round) of a bat showing `drawing`; -1 if that isn't the one.
// Out of the hive ($00BA0E) it flaps 2 frames a drawing, by half its +$4A, which goes down; then 4
// frames a drawing, by the +$4A of the table before (0-23).
float flap(uint32_t code, int count, int drawing)
{
    if (code == 0x00BA0E) {
        if (count > 30 || 6 + count / 2 % 6 != drawing)
            return -1;
        return std::fmod(((float)count - 0.5f) / 2 + 6, 6.0f);
    }
    const int used = (count + 23) % 24;
    if (count >= 24 || used / 4 != drawing % 6)
        return -1;
    return std::fmod(((float)used - 1.5f) / 4 + 6, 6.0f);
}

Picture bat(int front, float p, const uint32_t* colors)
{
    const int k = std::min((int)p, 5), d = front * 6 + k, e = front * 6 + (k + 1) % 6;
    const float t = p - (float)k;
    const float mixed = std::clamp(2 * t - 0.5f, 0.0f, 1.0f);   // (colours mix only near halfway: the thin veins stay bright)
    Fine f(24, 2);
    for (int y = 0; y < f.n; y++)
        for (int x = 0; x < f.n; x++)
            if (const uint8_t v = body(front != 0, x / f.s - f.r + (int)kOx, y / f.s - f.r + (int)kOy)) {
                float c[3];
                rgb_of(colors[v], c);
                f.over(x, y, c, 1);
            }
    for (int side = front ? -1 : 1; side <= 1; side += 2) {
        const Bone A = bone(d, side), B = bone(e, side);
        // Each piece of the bone turned and stretched part of the way, all the way round as the whole turns.
        auto whole = [](const Bone& b) { return std::atan2(b.p[kBone - 1].y - b.p[0].y, b.p[kBone - 1].x - b.p[0].x); };
        constexpr float kTurn = 6.2831853f;
        const float turn = std::remainder(whole(B) - whole(A), kTurn);
        Bone m;
        m.p[0] = {A.p[0].x + (B.p[0].x - A.p[0].x) * t, A.p[0].y + (B.p[0].y - A.p[0].y) * t};
        for (int i = 1; i < kBone; i++) {
            const float ax = A.p[i].x - A.p[i - 1].x, ay = A.p[i].y - A.p[i - 1].y;
            const float bx = B.p[i].x - B.p[i - 1].x, by = B.p[i].y - B.p[i - 1].y;
            const float a = std::atan2(ay, ax), by_ = turn + std::remainder(std::atan2(by, bx) - a - turn, kTurn);
            const float l = std::hypot(ax, ay) * (1 - t) + std::hypot(bx, by) * t, th = a + by_ * t;
            m.p[i] = {m.p[i - 1].x + std::cos(th) * l, m.p[i - 1].y + std::sin(th) * l};
        }
        const Rail r = rail(m);
        const Wing &wa = wing(d, side), &wb = wing(e, side);
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (const Pt& q : r.p)
            x0 = std::min(x0, q.x), y0 = std::min(y0, q.y), x1 = std::max(x1, q.x), y1 = std::max(y1, q.y);
        for (int y = 0; y < f.n; y++) {
            const float Y = f.place(y) + kOy;
            if (Y < y0 - kHalf || Y > y1 + kHalf)
                continue;
            for (int x = 0; x < f.n; x++) {
                const float X = f.place(x) + kOx;
                if (X < x0 - kHalf || X > x1 + kHalf)
                    continue;
                // The nearest place on the bone: every 6th, then round the best.
                auto far = [&](int i) { const float dx = X - r.p[i].x, dy = Y - r.p[i].y; return dx * dx + dy * dy; };
                int best = 0;
                float least = 1e9f;
                for (int i = 0; i < kAlong; i += 6)
                    if (const float v = far(i); v < least)
                        least = v, best = i;
                for (int i = std::max(best - 5, 0), to = std::min(best + 5, kAlong - 1); i <= to; i++)
                    if (const float v = far(i); v < least)
                        least = v, best = i;
                const float n = ((X - r.p[best].x) * r.n[best].x + (Y - r.p[best].y) * r.n[best].y) * (front ? (float)side : 1.0f);
                const int j = (int)std::lround((n + kHalf) / (2 * kHalf) * (kAcross - 1));
                if (j < 0 || j >= kAcross || std::fabs(std::sqrt(least) - std::fabs(n)) >= 0.6f)
                    continue;
                const size_t at = (size_t)(best * kAcross + j);
                if (wa.away[at] * (1 - t) + wb.away[at] * t > 0)
                    continue;
                float a[3], b[3], c[3];
                rgb_of(colors[wa.color[at]], a), rgb_of(colors[wb.color[at]], b);
                for (int i = 0; i < 3; i++)
                    c[i] = a[i] * (1 - mixed) + b[i] * mixed;
                f.over(x, y, c, 1);
            }
        }
    }
    return f.picture();
}

// ---- The shell flyer
constexpr int kFlyer = 0x69D, kCityFlyer = 0x2ED;    // (stage 2's: another head, the glint all pink)
constexpr int kTail = 30;
constexpr uint8_t kRed = 9, kDark = 10, kPink = 15, kWhite = 1;
// The tail's middle line in the 5 drawings, from the head to its tip (columns and rows of pixels).
const std::vector<Pt> kLines[5] = {
    {{14.5f, -1}, {20, -1}, {24, -2}, {28, -3}, {31, -4}, {34, -5}, {38, -6}, {41, -7}, {45, -7.3f}},
    {{14.5f, -1}, {20, -0.8f}, {31, -0.8f}, {36, -2}, {40, -3}, {46, -4}},
    {{14.5f, -1}, {17, 0}, {20, 1}, {23, 2}, {27, 3}, {31, 4}, {35, 5}, {39, 6}, {42, 5.8f}, {44, 5}, {45.5f, 4}, {46.5f, 3}},
    {{14.5f, -1}, {17, -1.6f}, {20, -2.4f}, {24, -2.5f}, {28, -1.6f}, {31, -0.6f}, {34, 0.6f}, {37, 2}, {40, 3}, {43, 4}, {47, 5.2f}},
    {{14.5f, -1}, {17, -2}, {19, -4}, {21, -5.5f}, {24, -7}, {28, -7.5f}, {32, -7}, {36, -6}, {39, -5}, {42, -4}, {44, -3}, {47, -2}}};
const float kGlint[6] = {0.52f, 0.76f, 0.96f, 1.18f, 1.32f, 1.52f};  // where the glint is along it (one more: the next)

struct Line { Pt p[kTail]; };
const Line& traced(int d)                           // evenly spaced, a little rounded
{
    static const std::vector<Line> all = [] {
        std::vector<Line> v(5);
        for (int n = 0; n < 5; n++) {
            const std::vector<Pt>& in = kLines[n];
            std::vector<float> at(in.size(), 0.0f);
            for (size_t i = 1; i < in.size(); i++)
                at[i] = at[i - 1] + std::hypot(in[i].x - in[i - 1].x, in[i].y - in[i - 1].y);
            Pt q[kTail];
            size_t k = 1;
            for (int i = 0; i < kTail; i++) {
                const float u = at.back() * (float)i / (kTail - 1);
                while (k + 1 < in.size() && at[k] < u)
                    k++;
                const float t = std::min((u - at[k - 1]) / (at[k] - at[k - 1]), 1.0f);
                q[i] = {in[k - 1].x + (in[k].x - in[k - 1].x) * t + 0.5f, in[k - 1].y + (in[k].y - in[k - 1].y) * t + 0.5f};
            }
            for (int i = 0; i < kTail; i++) {
                const Pt &a = q[std::max(i - 1, 0)], &b = q[std::min(i + 1, kTail - 1)];
                v[(size_t)n].p[i] = i == 0 || i == kTail - 1 ? q[i] : Pt{(a.x + b.x) / 4 + q[i].x / 2, (a.y + b.y) / 4 + q[i].y / 2};
            }
        }
        return v;
    }();
    return all[(size_t)(d % 5)];
}
Line tail_line(float p)
{
    p = std::fmod(p + 5, 5.0f);
    const int n = std::min((int)p, 4);
    const float t = p - (float)n;
    const Line &a = traced(n + 4), &b = traced(n), &c = traced(n + 1), &d = traced(n + 2);
    Line o;
    auto curve = [&](float A, float B, float C, float D) {
        return 0.5f * (2 * B + (C - A) * t + (2 * A - 5 * B + 4 * C - D) * t * t + (3 * B - A - 3 * C + D) * t * t * t);
    };
    for (int i = 0; i < kTail; i++)
        o.p[i] = {curve(a.p[i].x, b.p[i].x, c.p[i].x, d.p[i].x), curve(a.p[i].y, b.p[i].y, c.p[i].y, d.p[i].y)};
    return o;
}
// The nearest place on it: how far to its side (above 0 below it), and how far along (0-1).
void nearest(const Line& l, float X, float Y, float& side, float& along)
{
    float least = 1e9f;
    for (int i = 0; i + 1 < kTail; i++) {
        const float dx = l.p[i + 1].x - l.p[i].x, dy = l.p[i + 1].y - l.p[i].y, x = X - l.p[i].x, y = Y - l.p[i].y;
        const float t = std::clamp((x * dx + y * dy) / std::max(dx * dx + dy * dy, 1e-9f), 0.0f, 1.0f);
        const float ex = x - t * dx, ey = y - t * dy, r = ex * ex + ey * ey;
        if (r < least)
            least = r, side = dx * ey - dy * ex > 0 ? 1.0f : -1.0f, along = ((float)i + t) / (kTail - 1);
    }
    side *= std::sqrt(least);
}

Picture flyer(int first, float p, const uint32_t* colors)
{
    constexpr int kMiddle = 31, kReach = 18;        // (the tail's square: its middle's column)
    const Line now = tail_line(p), before = tail_line(p - 0.7f);
    const int gi = std::min((int)p, 4);
    const float glint = kGlint[gi] + (kGlint[gi + 1] - kGlint[gi]) * (p - (float)gi);
    float red[3], dark[3], pink[3], white[3];
    rgb_of(colors[kRed], red), rgb_of(colors[kDark], dark), rgb_of(colors[kPink], pink), rgb_of(colors[first == kFlyer ? kWhite : kPink], white);
    auto edge = [](float e) { return std::clamp(e / 0.25f + 0.5f, 0.0f, 1.0f); };
    auto bump = [](float v, float w) { return std::exp(-(v / w) * (v / w)); };
    Fine f(kReach, 2);
    for (int y = 0; y < f.n; y++) {
        const float Y = f.place(y);
        if (Y < -11 || Y > 10)
            continue;
        for (int x = 0; x < f.n; x++) {
            const float X = f.place(x) + kMiddle;
            float s = 0, u = 0;
            nearest(before, X, Y, s, u);            // the strand left behind
            if (std::fabs(s) < 1)
                f.over(x, y, dark, edge(0.5f - std::fabs(s)) * std::clamp((u - 0.2f) / 0.06f, 0.0f, 1.0f) *
                                       std::clamp((0.74f - u) / 0.06f, 0.0f, 1.0f));
            nearest(now, X, Y, s, u);
            if (std::fabs(s) > 2.5f)
                continue;
            const float up = u < 0.6f ? 1.05f - 0.1f * u / 0.6f : 0.95f - 0.45f * (u - 0.6f) / 0.4f;
            const float low = u < 0.75f ? 2.0f - 0.3f * u / 0.75f : 1.7f - 1.15f * (u - 0.75f) / 0.25f;
            f.over(x, y, dark, edge(low - s) * edge(up + s));
            float shine = 0, core = 0;
            for (int j = 0; j < 3; j++) {
                shine = std::max(shine, bump(u - glint + (float)j, 0.075f));
                core = std::max(core, bump(u - glint + 0.03f + (float)j, 0.022f));
            }
            shine = s < 0.2f ? shine : 0, core = std::fabs(s + 0.3f) < 0.6f ? core : 0;
            float c[3];
            for (int i = 0; i < 3; i++) {
                c[i] = red[i] + (pink[i] - red[i]) * shine;
                c[i] += (white[i] - c[i]) * core;
            }
            f.over(x, y, c, edge(up - 0.15f - s) * edge(up + s));
        }
    }
    const Picture tail = f.picture();
    // The head, the same in all five, over it.
    const Indexed* d[5];
    for (int i = 0; i < 5; i++)
        d[i] = &g_drawings.native(first + i);
    Picture pic;
    pic.ox = d[0]->ox, pic.oy = std::max(d[0]->oy, kReach);
    pic.w = pic.ox + kMiddle + kReach, pic.h = pic.oy + std::max(d[0]->h - d[0]->oy, kReach);
    pic.argb.assign((size_t)pic.w * pic.h, 0);
    for (int y = 0; y < pic.h; y++)
        for (int x = 0; x < pic.w; x++) {
            const int X = x - pic.ox, Y = y - pic.oy;
            const uint8_t v = d[0]->at(X + d[0]->ox, Y + d[0]->oy);
            bool same = v != 0;
            for (int i = 1; i < 5 && same; i++)
                same = d[i]->at(X + d[i]->ox, Y + d[i]->oy) == v;
            const int tx = X - kMiddle + tail.ox, ty = Y + tail.oy;
            uint32_t& o = pic.argb[(size_t)y * pic.w + x];
            if (same)
                o = 0xFF000000u | colors[v];
            else if (tx >= 0 && ty >= 0 && tx < tail.w && ty < tail.h)
                o = tail.argb[(size_t)ty * tail.w + tx];
        }
    return pic;
}

}  // namespace flappers
