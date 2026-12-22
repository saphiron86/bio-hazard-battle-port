// Smooth Animations: small enemies that turn (included by smooth_enemies.cpp). Each picture is
// worked out on a grid finer than the game's pixels and averaged down, so edges and one-pixel legs
// move evenly. The samples lie nearer their pixel's middle than its edges (kInner): spread over
// all of it, the drawings' own pixels blur.
//
// Stage 2's homing missile ($30E, 12 drawings, 30 degrees apart): its heading +$44 turns $100 a
// frame, always one way or the other, so on a straight course it wobbles; the mean of two frames
// doesn't. Drawn as the rail gunner's barrel.
//
// Stage 5's small jellyfish ($4EF) and stage 8's flying virus ($674): heading +$44 (0 up,
// clockwise, by its screen angle less 90 degrees), shown in 16 directions by 5 drawings and flips
// (the table at $011198), plus 5 for each pose of a counter (+$4A). Here turned to the heading
// itself. The jellyfish's pulse is stretched row by row between landmarks of its 5 drawings, so
// its rim stays flat; the virus's legs are lines traced from its 3, bent from one to the next.
//
// Stage 8's standing virus ($683: 0-3 walking, 4-5 in the air): its legs as lines likewise. Into
// and out of a hop it eases over 5 frames, from what it did in the last 5 (so 2 frames late).
namespace turners {

constexpr float kInner = 0.6f;
inline int down(float v) { return (int)(v + 4096.0f) - 4096; }   // (floor, quicker; for small numbers)
struct Fine {
    int r, s, n;                                    // (reach in pixels, samples a pixel, samples across)
    std::vector<float> px;                          // premultiplied RGBA
    Fine(int reach, int samples) : r(reach), s(samples), n(2 * reach * samples), px((size_t)n * n * 4, 0.0f) {}
    float place(int i) const
    {
        return (float)(i / s) + 0.5f + (((float)(i % s) + 0.5f) / (float)s - 0.5f) * kInner - (float)r;
    }
    void over(int x, int y, const float* c, float a)
    {
        float* o = &px[((size_t)y * n + x) * 4];
        for (int k = 0; k < 3; k++)
            o[k] = o[k] * (1 - a) + c[k] * a;
        o[3] = o[3] * (1 - a) + a;
    }
    Picture picture() const
    {
        Picture p;
        p.w = p.h = 2 * r, p.ox = p.oy = r;
        p.argb.assign((size_t)p.w * p.h, 0);
        for (int y = 0; y < p.h; y++)
            for (int x = 0; x < p.w; x++) {
                float sum[4] = {};
                for (int j = 0; j < s; j++) {
                    const float* q = &px[((size_t)(y * s + j) * n + x * s) * 4];
                    for (int i = 0; i < s * 4; i++)
                        sum[i & 3] += q[i];
                }
                if (sum[3] <= 0)
                    continue;
                const float c[3] = {sum[0] / sum[3], sum[1] / sum[3], sum[2] / sum[3]};
                p.argb[(size_t)y * p.w + x] = argb_of(c, sum[3] / (float)(s * s));
            }
        return p;
    }
};

void rgb_of(uint32_t c, float* o) { o[0] = (float)(c >> 16 & 255), o[1] = (float)(c >> 8 & 255), o[2] = (float)(c & 255); }

// ---- The missile
constexpr int kMissile = 0x30E;
Picture missile(float p, const uint32_t* colors)
{
    p = std::fmod(std::fmod(p, 12.0f) + 12.0f, 12.0f);
    const int k = down(p + 0.5f), o = down(p);
    const float t = p - (float)o;
    const int other = k == o ? o + 1 : o;
    const float w = std::clamp((0.2f - std::fabs(t - 0.5f)) / 0.4f, 0.0f, 0.5f);
    const Indexed &a = g_drawings.get(kMissile + k % 12), &b = g_drawings.get(kMissile + other % 12);
    if (!a.w || !b.w)
        return {};
    Fine f(22, 3);
    const float d = 30.0f * 3.14159265f / 180;
    const float ca = std::cos((p - k) * d), sa = std::sin((p - k) * d), cb = std::cos((p - other) * d), sb = std::sin((p - other) * d);
    for (int y = 0; y < f.n; y++)
        for (int x = 0; x < f.n; x++) {
            const float X = f.place(x), Y = f.place(y);
            auto at = [&](const Indexed& q, float c, float s) {
                return q.at(down((X * c + Y * s) * kBig) + q.ox, down((-X * s + Y * c) * kBig) + q.oy);
            };
            const uint8_t va = at(a, ca, sa), vb = w > 0 ? at(b, cb, sb) : 0;
            const float wa = va ? 1 - w : 0, wb = vb ? w : 0;
            if (wa + wb < 0.5f)
                continue;
            float A[3], B[3], c[3];
            rgb_of(colors[va], A), rgb_of(colors[vb], B);
            for (int i = 0; i < 3; i++)
                c[i] = (A[i] * wa + B[i] * wb) / (wa + wb);
            f.over(x, y, c, 1);
        }
    return f.picture();
}

// ---- Headings (table $011198): the direction shown, its drawing and flips
struct Direction { int sector, drawing; bool fx, fy; };
Direction direction(int heading)
{
    const int s = ((heading + 0x800) >> 12) & 15;
    const uint8_t* e = g_drawings.rom + 0x11198 + 2 * s;
    return {s, e[0], (e[1] & 8) != 0, (e[1] & 16) != 0};
}
float radians(float heading) { return (heading / 65536 * 360 - 90) * 3.14159265f / 180; }

struct Pt { float x = 0, y = 0; };
// The middle of a drawing's pixels (those `in` takes), from its origin.
template <typename F> Pt middle(const Indexed& d, F in)
{
    double sx = 0, sy = 0;
    int n = 0;
    for (int y = 0; y < d.h; y++)
        for (int x = 0; x < d.w; x++)
            if (const uint8_t v = d.px[(size_t)y * d.w + x]; v && in(v))
                sx += x + 0.5 - d.ox, sy += y + 0.5 - d.oy, n++;
    return n ? Pt{(float)(sx / n), (float)(sy / n)} : Pt{};
}
bool any(uint8_t) { return true; }

// ---- The small jellyfish
constexpr int kJelly = 0x4EF, kPulse = 41;
// Its rows by pulse drawing, upright: top, rim from, rim to, shoulder dots, lower dots, bottom.
const float kRows[5][6] = {{-13, -13, -9, -2, 9, 16}, {-14, -12, -8, -2, 8, 15}, {-15, -11, -7, -3, 7, 14},
                           {-16, -11, -7, -4, 6, 13}, {-16, -10, -6, -5, 5, 12}};
// The pulse (0-5, 5 being 0 again) at counter c (+$4A, 0-40): each drawing at the middle of its run.
float pulse(int c)
{
    static const float mid[7] = {-4.5f, 4, 12.5f, 20.5f, 28.5f, 36.5f, 45};
    for (int i = 0; i < 6; i++)
        if ((float)c < mid[i + 1])
            return std::fmod((float)(i + 4) + ((float)c - mid[i]) / (mid[i + 1] - mid[i]), 5.0f);
    return 0;
}
int pulse_drawing(int c) { return c ? std::min((c - 1) / 8, 4) : 0; }

float between(float v, const float* from, const float* to, int n)
{
    if (v <= from[0])
        return to[0];
    for (int i = 1; i < n; i++)
        if (v <= from[i])
            return from[i] > from[i - 1] ? to[i - 1] + (to[i] - to[i - 1]) * (v - from[i - 1]) / (from[i] - from[i - 1]) : to[i];
    return to[n - 1];
}

// The pixel nearest to (x, y) in a drawing (its own, or beside its edge the closest one).
uint8_t near(const Indexed& d, int x, int y)
{
    if (const uint8_t v = d.at(x, y))
        return v;
    for (int r = 1; r < 6; r++) {
        int best = 1 << 20;
        uint8_t found = 0;
        for (int j = -r; j <= r; j++)
            for (int i = -r; i <= r; i++)
                if (const uint8_t v = d.at(x + i, y + j); v && i * i + j * j < best)
                    best = i * i + j * j, found = v;
        if (found)
            return found;
    }
    return 0;
}

// What the drawings give, worked out once: each upright one's half width by row (from -32), and how
// far each slanted one sits off its axis, against the upright one.
struct JellyShape {
    const uint8_t* rom = nullptr;
    float half[5][64] = {};
    Pt off[5][5];
    void read()
    {
        rom = g_drawings.rom;
        for (int pose = 0; pose < 5; pose++) {
            const Indexed& up = g_drawings.native(kJelly + 4 + 5 * pose);
            for (int y = 0; y < 64; y++) {
                int n = 0;
                for (int x = 0; x < up.w; x++)
                    n += up.at(x, y - 32 + up.oy) != 0;
                half[pose][y] = (float)n / 2;
            }
            const float along = -middle(up, any).y;
            for (int d = 0; d < 5; d++) {
                const float q = (float)d * 22.5f * 3.14159265f / 180;
                const Pt m = middle(g_drawings.native(kJelly + d + 5 * pose), any);
                off[d][pose] = {m.x + std::cos(q) * along, m.y + std::sin(q) * along};
            }
        }
    }
} g_jelly;

Picture jelly(int heading, float p, const uint32_t* colors)
{
    if (g_jelly.rom != g_drawings.rom)
        g_jelly.read();
    const int pose[2] = {(int)p % 5, ((int)p + 1) % 5};
    const float t = p - std::floor(p);
    const float *from[2] = {kRows[pose[0]], kRows[pose[1]]};
    const Direction dir = direction(heading);
    const Indexed* d[2];
    Pt off[2];
    for (int i = 0; i < 2; i++) {
        d[i] = &g_drawings.native(kJelly + dir.drawing + 5 * pose[i]);
        if (!d[i]->w)
            return {};
        off[i] = g_jelly.off[dir.drawing][pose[i]];
        off[i] = {dir.fx ? -off[i].x : off[i].x, dir.fy ? -off[i].y : off[i].y};
    }
    float rows[6], rgb[16][3];
    for (int i = 0; i < 6; i++)
        rows[i] = from[0][i] * (1 - t) + from[1][i] * t;
    for (int i = 0; i < 16; i++)
        rgb_of(colors[i], rgb[i]);
    const float th = radians((float)heading), c = std::cos(th), s = std::sin(th);
    const float ph = ((float)dir.sector * 22.5f - 90) * 3.14159265f / 180, C = std::cos(ph), D = std::sin(ph);
    Fine f(20, 2);
    std::vector<float> place((size_t)f.n);
    for (int i = 0; i < f.n; i++)
        place[(size_t)i] = f.place(i);
    for (int y = 0; y < f.n; y++)
        for (int x = 0; x < f.n; x++) {
            const float X = place[(size_t)x], Y = place[(size_t)y], ux = c * X + s * Y, uy = -s * X + c * Y;
            if (uy < rows[0] || uy >= rows[5] || std::fabs(ux) > 14)
                continue;
            int row = 0;
            while (row < 4 && uy >= rows[row + 1])
                row++;
            const float gap = rows[row + 1] - rows[row], u = gap > 1e-4f ? (uy - rows[row]) / gap : 0;
            // (above the rim: only the drawing with a stub there)
            const float v = row ? t : from[0][0] == from[0][1] && t > 0 ? 1.0f : from[1][0] == from[1][1] ? 0.0f : t;
            float ys[2], half[2];
            for (int i = 0; i < 2; i++) {
                ys[i] = from[i][row] + (from[i][row + 1] - from[i][row]) * u;
                half[i] = g_jelly.half[pose[i]][std::clamp(down(ys[i]) + 32, 0, 63)];
            }
            const float w = half[0] * (1 - v) + half[1] * v;
            if (std::fabs(ux) >= w)
                continue;
            float col[3] = {};
            for (int i = 0; i < 2; i++) {
                const float m = i ? v : 1 - v;
                if (m <= 0)
                    continue;
                const float px = std::clamp(ux / w, -0.98f, 0.98f) * std::max(half[i] - 0.13f, 0.0f);
                float gx = C * px - D * ys[i] + off[i].x, gy = D * px + C * ys[i] + off[i].y;
                gx = dir.fx ? -gx : gx, gy = dir.fy ? -gy : gy;
                const float* q = rgb[near(*d[i], down(gx) + d[i]->ox, down(gy) + d[i]->oy)];
                for (int k = 0; k < 3; k++)
                    col[k] += q[k] * m;
            }
            f.over(x, y, col, 1);
        }
    return f.picture();
}

// ---- Legs as lines
constexpr int kPoints = 14;
struct Leg {
    Pt p[kPoints];
    uint8_t color[kPoints] = {};
};
struct Drawn { Pt p[kPoints]; float c[kPoints][3]; };

void spread(const std::vector<Pt>& in, Pt* out)     // kPoints evenly along it, a little rounded
{
    std::vector<float> at(in.size(), 0.0f);
    for (size_t i = 1; i < in.size(); i++)
        at[i] = at[i - 1] + std::hypot(in[i].x - in[i - 1].x, in[i].y - in[i - 1].y);
    Pt q[kPoints];
    size_t k = 1;
    for (int i = 0; i < kPoints; i++) {
        const float u = at.back() * (float)i / (kPoints - 1);
        while (k + 1 < in.size() && at[k] < u)
            k++;
        const float t = at[k] > at[k - 1] ? std::min((u - at[k - 1]) / (at[k] - at[k - 1]), 1.0f) : 0;
        q[i] = {in[k - 1].x + (in[k].x - in[k - 1].x) * t, in[k - 1].y + (in[k].y - in[k - 1].y) * t};
    }
    for (int i = 0; i < kPoints; i++)
        out[i] = i == 0 || i == kPoints - 1 ? q[i] : Pt{q[i - 1].x / 4 + q[i].x / 2 + q[i + 1].x / 4, q[i - 1].y / 4 + q[i].y / 2 + q[i + 1].y / 4};
}

bool leg_color(uint8_t v, uint16_t legs) { return legs >> v & 1; }

// The colours of the drawing's leg pixels (and its white ones away from the middle) nearest each point.
void take_colors(const Indexed& d, uint16_t legs, float shift, Leg& leg)
{
    for (int i = 0; i < kPoints; i++) {
        float best = 1e9f;
        for (int y = 0; y < d.h; y++)
            for (int x = 0; x < d.w; x++) {
                const uint8_t v = d.px[(size_t)y * d.w + x];
                const float X = (float)(x - d.ox) + 0.5f, Y = (float)(y - d.oy) + 0.5f;
                if (!v || !(leg_color(v, legs) || (v == 1 && std::fabs(X) > 2.5f)))
                    continue;
                const float dx = X - leg.p[i].x - shift, dy = Y - leg.p[i].y, r = dx * dx + dy * dy;
                if (r < best)
                    best = r, leg.color[i] = v;
            }
    }
}

void line(Fine& f, const Drawn& g)
{
    constexpr float W = 0.55f, kSoft = 0.08f;
    std::vector<float> nearest;                     // (per sample, the distance to the leg, and its colour)
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (const Pt& p : g.p)
        x0 = std::min(x0, p.x), y0 = std::min(y0, p.y), x1 = std::max(x1, p.x), y1 = std::max(y1, p.y);
    auto cell = [&](float v) { return std::clamp(down((v + (float)f.r) * (float)f.s), 0, f.n - 1); };
    const int L = cell(x0 - 1), T = cell(y0 - 1), R = cell(x1 + 1), B = cell(y1 + 1), w = R - L + 1;
    nearest.assign((size_t)w * (B - T + 1) * 4, 1e9f);
    for (int i = 0; i + 1 < kPoints; i++) {
        const Pt a = g.p[i], b = g.p[i + 1];
        const float dx = b.x - a.x, dy = b.y - a.y, len = std::max(dx * dx + dy * dy, 1e-9f);
        const int xa = cell(std::min(a.x, b.x) - 0.8f), xb = cell(std::max(a.x, b.x) + 0.8f);
        const int ya = cell(std::min(a.y, b.y) - 0.8f), yb = cell(std::max(a.y, b.y) + 0.8f);
        for (int y = ya; y <= yb; y++)
            for (int x = xa; x <= xb; x++) {
                const float X = f.place(x) - a.x, Y = f.place(y) - a.y;
                const float t = std::clamp((X * dx + Y * dy) / len, 0.0f, 1.0f);
                const float r = std::hypot(X - t * dx, Y - t * dy);
                float* o = &nearest[((size_t)(y - T) * w + (x - L)) * 4];
                if (r < o[0]) {
                    o[0] = r;
                    for (int k = 0; k < 3; k++)
                        o[1 + k] = g.c[i][k] * (1 - t) + g.c[i + 1][k] * t;
                }
            }
    }
    for (int y = T; y <= B; y++)
        for (int x = L; x <= R; x++) {
            const float* o = &nearest[((size_t)(y - T) * w + (x - L)) * 4];
            if (o[0] < W + kSoft)
                f.over(x, y, o + 1, std::clamp((W + kSoft - o[0]) / (2 * kSoft), 0.0f, 1.0f));
        }
}

// ---- The flying virus
constexpr int kFly = 0x674;
constexpr uint16_t kFlyLegs = 1 << 5 | 1 << 11 | 1 << 15;
// Its four legs in the three upright drawings: the column in each row up from the body.
const std::vector<float> kFlyLeg[3][4] = {
    {{2.5f, 2, 1, 1, 1, 1, 1, 0, 0, 0}, {5, 5, 5, 4, 4, 4, 3, 3, 3, 3, 3, 4}, {7, 7, 8, 8, 8, 9, 9, 9, 9, 9, 9, 9}, {10, 11, 11, 12, 12, 12, 12, 12, 12, 13}},
    {{3, 2, 2, 1, 1, 1, 1, 1, 0, 0}, {5, 5, 5, 5, 4, 3, 3, 3, 3, 3, 4, 4}, {7, 7, 7, 8, 8, 8, 8, 9, 9, 9, 9, 8}, {10, 10, 11, 11, 12, 12, 11, 11, 12, 12}},
    {{2.5f, 1, 1, 1, 1, 0, 0, 1, 1, 1}, {5, 4, 4, 5, 5, 5, 4, 4, 4, 4, 4, 4}, {7, 8, 7, 7, 8, 8, 8, 8, 9, 9, 8, 8}, {10, 10, 10, 11, 12, 12, 13, 13, 13, 12}}};

struct FlyLegs { const uint8_t* rom = nullptr; Leg leg[3][4]; } g_fly;

Picture fly(int heading, float p, const uint32_t* colors)
{
    const int a = (int)p % 3, b = (a + 1) % 3;
    const float t = p - std::floor(p);
    if (g_fly.rom != g_drawings.rom) {
        g_fly.rom = g_drawings.rom;
        for (int d = 0; d < 3; d++)
            for (int l = 0; l < 4; l++) {
                std::vector<Pt> in = {{0, 0.6f}};
                for (size_t y = 0; y < kFlyLeg[d][l].size(); y++)
                    in.push_back({kFlyLeg[d][l][y] - 6, -(float)y - 0.5f});
                spread(in, g_fly.leg[d][l].p);
                take_colors(g_drawings.native(kFly + 4 + 5 * d), kFlyLegs, 0.5f, g_fly.leg[d][l]);
            }
    }
    const Direction dir = direction(heading);
    const Indexed &body = g_drawings.native(kFly + dir.drawing), &up = g_drawings.native(kFly + 4);
    if (!body.w || !up.w)
        return {};
    auto is_body = [](uint8_t v) { return !leg_color(v, kFlyLegs); };
    const float th = radians((float)heading), c = std::cos(th), s = std::sin(th);
    Fine f(14, 3);
    for (int l = 0; l < 4; l++) {
        Drawn g;
        const Leg &A = g_fly.leg[a][l], &B = g_fly.leg[b][l];
        for (int i = 0; i < kPoints; i++) {
            const float x = A.p[i].x * (1 - t) + B.p[i].x * t, y = A.p[i].y * (1 - t) + B.p[i].y * t;
            g.p[i] = {c * x - s * y, s * x + c * y};
            float ca[3], cb[3];
            rgb_of(colors[A.color[i]], ca), rgb_of(colors[B.color[i]], cb);
            for (int k = 0; k < 3; k++)
                g.c[i][k] = ca[k] * (1 - t) + cb[k] * t;
        }
        line(f, g);
    }
    // The body, over the legs: the nearest direction's drawing turned the rest of the way.
    Pt cen = middle(body, is_body);
    cen = {dir.fx ? -cen.x : cen.x, dir.fy ? -cen.y : cen.y};
    const float rb = middle(up, is_body).y, tx = -s * rb, ty = c * rb;
    const float off = th - ((float)dir.sector * 22.5f - 90) * 3.14159265f / 180, C = std::cos(off), D = std::sin(off);
    for (int y = 0; y < f.n; y++)
        for (int x = 0; x < f.n; x++) {
            const float X = f.place(x) - tx, Y = f.place(y) - ty;
            float gx = C * X + D * Y + cen.x, gy = -D * X + C * Y + cen.y;
            gx = dir.fx ? -gx : gx, gy = dir.fy ? -gy : gy;
            const uint8_t v = body.at(down(gx) + body.ox, down(gy) + body.oy);
            if (!v || !is_body(v))
                continue;
            float q[3];
            rgb_of(colors[v], q);
            f.over(x, y, q, 1);
        }
    return f.picture();
}

// ---- The standing virus
constexpr int kWalk = 0x683;
constexpr uint16_t kWalkLegs = 1 << 7 | 1 << 11 | 1 << 15;
// Its legs by drawing, back to front (far left, far right, near left, near right), in pixels.
std::vector<Pt> mirrored(std::vector<Pt> l)
{
    for (Pt& p : l)
        p.x = -1 - p.x;
    return l;
}
const std::vector<Pt> &walk_leg(int d, int leg)
{
    static const std::vector<Pt> o1 = {{-1, 2}, {-3, 1}, {-4, 3}, {-5, 4}, {-7, 5}, {-8, 6}, {-10, 7}, {-11, 8}, {-12, 9}}, i1 = {{-1, 4}, {-4, 4}, {-4, 9}};
    static const std::vector<Pt> o3 = {{-1, 4}, {-3, 3}, {-7, 3}, {-7, 4}, {-8, 6}, {-9, 8}, {-10, 9}}, i3 = {{-1, 4}, {-4, 3}, {-6, 4}, {-6, 6}, {-5, 8}, {-4, 9}};
    static const std::vector<Pt> o4 = {{-1, 2}, {-3, 1}, {-4, 0}, {-5, 0}, {-7, 1}, {-8, 2}, {-8, 8}}, i4 = {{-1, 3}, {-4, 2}, {-5, 3}, {-6, 3}, {-6, 5}, {-5, 6}, {-5, 7}, {-4, 9}};
    static const std::vector<Pt> o5 = {{-1, 1}, {-3, 2}, {-4, 3}, {-5, 4}, {-7, 6}, {-8, 8}, {-9, 11}}, i5 = {{-1, 1}, {-3, 3}, {-3, 5}, {-4, 6}, {-4, 9}, {-3, 11}};
    static const std::vector<Pt> all[6][4] = {
        {{{-1, 2}, {-5, 1}, {-6, 2}, {-6, 5}, {-7, 6}, {-7, 9}},
         {{0, 2}, {2, 1}, {3, 0}, {3, -2}, {4, -3}, {6, -3}, {6, -1}, {5, 0}, {5, 1}},
         {{-1, 2}, {-3, 0}, {-4, -2}, {-5, -3}, {-9, -3}, {-9, -2}, {-10, -1}, {-10, 0}},
         {{0, 3}, {2, 3}, {3, 2}, {4, 1}, {5, 2}, {6, 3}, {6, 5}, {7, 6}, {7, 9}}},
        {i1, mirrored(i1), o1, mirrored(o1)},
        {{{-1, 2}, {-3, 1}, {-4, 0}, {-5, -1}, {-6, -2}, {-7, -1}, {-7, 1}, {-6, 2}, {-6, 4}},
         {{0, 3}, {2, 2}, {4, 1}, {5, 3}, {5, 5}, {6, 6}, {6, 9}},
         {{-1, 3}, {-4, 2}, {-5, 1}, {-7, 1}, {-9, 2}, {-10, 3}, {-10, 4}, {-9, 5}, {-9, 7}, {-8, 8}, {-8, 9}},
         {{0, 2}, {2, 0}, {2, -1}, {3, -2}, {4, -2}, {5, -1}, {5, 2}, {4, 3}, {4, 6}}},
        {o3, mirrored(o3), i3, mirrored(i3)},
        {o4, mirrored(o4), i4, mirrored(i4)},
        {o5, mirrored(o5), i5, mirrored(i5)}};
    return all[d][leg];
}
const float kNeck[6][3] = {{-10, -3, 2.5f}, {-9, -2, 3}, {-10, -3, 3}, {-9, -2, 3}, {-8, -1, 3.5f}, {-12, -5, 1}};  // the head's top, the neck, its end

struct WalkLegs { const uint8_t* rom = nullptr; Leg leg[6][4]; } g_walk;

// What each standing virus did in its last frames.
struct Hop {
    uint32_t seen = 0;                              // (the table it was last in)
    float air[5] = {};                              // in the air, newest first
    float step = 0;                                 // the last place in the walk (0-4) and in the air (0-1)
    float swing = 0;
};
std::map<uint16_t, Hop> g_hops;
struct Course { uint32_t seen = 0; uint16_t heading = 0; };
std::map<uint16_t, Course> g_courses;               // (the missiles')
uint32_t g_tables = 0;

void clear()
{
    g_hops.clear();
    g_courses.clear();
}
void next_table()
{
    g_tables++;
    std::erase_if(g_hops, [](const auto& e) { return e.second.seen + 2 < g_tables; });
    std::erase_if(g_courses, [](const auto& e) { return e.second.seen + 2 < g_tables; });
}

// The missile's place among its drawings, from the mean of its last two headings.
float course(uint16_t obj, uint16_t heading)
{
    Course& c = g_courses[obj];
    int turn = c.seen ? (int16_t)(uint16_t)(c.heading - heading) : 0;
    if (std::abs(turn) > 0x100)
        turn = 0;
    c.seen = g_tables, c.heading = heading;
    return ((float)heading + (float)turn / 2) * 12 / 65536;
}

// The standing virus's place in its walk, how far it is in the air, and in the swing between the
// two drawings there. `word`: its +$28; `swing`: its +$4A.
void hop(uint16_t obj, uint16_t word, uint16_t swing, float& step, float& air, float& up)
{
    Hop& h = g_hops[obj];
    const bool now = word >= 0x400;
    if (!h.seen)
        std::fill(h.air, h.air + 5, now ? 1.0f : 0.0f);
    std::copy_backward(h.air, h.air + 4, h.air + 5);
    h.air[0] = now ? 1.0f : 0.0f;
    if (now)
        h.swing = 0.5f - 0.5f * std::cos(2 * 3.14159265f * ((float)swing - 0x70) / 512);
    else
        h.step = std::fmod((float)word / 256 - 0.375f + 4, 4.0f);
    h.seen = g_tables;
    air = (h.air[0] + 2 * h.air[1] + 3 * h.air[2] + 2 * h.air[3] + h.air[4]) / 9;
    step = std::round(h.step * 16) / 16;
    up = std::round(h.swing * 64) / 64;
}

Picture walk(float step, float air, float up, const uint32_t* colors)
{
    if (g_walk.rom != g_drawings.rom) {
        g_walk.rom = g_drawings.rom;
        for (int d = 0; d < 6; d++)
            for (int l = 0; l < 4; l++) {
                std::vector<Pt> in = walk_leg(d, l);
                for (Pt& p : in)
                    p.x += 0.5f, p.y += 0.5f;
                spread(in, g_walk.leg[d][l].p);
                take_colors(g_drawings.native(kWalk + d), kWalkLegs, 0, g_walk.leg[d][l]);
            }
    }
    float w[6] = {};
    const int n = (int)step % 4;
    const float t = step - std::floor(step);
    w[n] += (1 - air) * (1 - t), w[(n + 1) % 4] += (1 - air) * t, w[4] += air * (1 - up), w[5] += air * up;
    const int most = (int)(std::max_element(w, w + 6) - w);
    float neck[3] = {};
    Drawn legs[4] = {};
    for (int d = 0; d < 6; d++) {
        if (w[d] <= 0)
            continue;
        for (int i = 0; i < 3; i++)
            neck[i] += kNeck[d][i] * w[d];
        for (int l = 0; l < 4; l++)
            for (int i = 0; i < kPoints; i++) {
                const Leg& L = g_walk.leg[d][l];
                legs[l].p[i].x += L.p[i].x * w[d], legs[l].p[i].y += L.p[i].y * w[d];
                float q[3];
                rgb_of(colors[L.color[i]], q);
                for (int k = 0; k < 3; k++)
                    legs[l].c[i][k] += q[k] * w[d];
            }
    }
    const Indexed& body = g_drawings.native(kWalk + most);
    if (!body.w)
        return {};
    Fine f(14, 3);
    line(f, legs[0]), line(f, legs[1]);
    for (int y = 0; y < f.n; y++) {
        const float Y = f.place(y);
        if (Y < neck[0] || Y >= neck[2])
            continue;
        const float ys = between(Y, neck, kNeck[most], 3);
        for (int x = 0; x < f.n; x++) {
            const float X = f.place(x);
            if (std::fabs(X) >= (ys < kNeck[most][1] ? 4.2f : 2.0f))
                continue;
            const uint8_t v = body.at(down(X) + body.ox, down(ys) + body.oy);
            if (!v || leg_color(v, kWalkLegs))
                continue;
            float q[3];
            rgb_of(colors[v], q);
            f.over(x, y, q, 1);
        }
    }
    line(f, legs[2]), line(f, legs[3]);
    return f.picture();
}
}  // namespace turners
