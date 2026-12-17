// The finned sea serpent (included by smooth_enemies.cpp, inside its unnamed namespace).
//
// Head $008C8A ($2AC, 8 drawings, a whole turn), balls with two fins $008D42 ($2B5, 10 drawings,
// half a turn: the fins are alike) and the tail ($2BF, 4 drawings, a flat paddle). The head turns
// a phase (+$44) down $200 a frame and keeps it in its ring with its place; its own drawing is
// the phase's top 3 bits, a ball's (2 x phase) / $199A, the tail's the phase's next 2 bits,
// reversed. So every part's pose is exact.
//
// Drawn as the approved preview (build/anim/e2/rot.py): a ball is cut into the fin in front, the
// fin behind and the ball itself; the fins' rows are matched between drawings, their tips
// following one smooth path round the whole turn. The head is a solid turning 45 degrees a
// drawing, its surface moving round. The tail is a paddle turning right round: its outline from
// the drawings, its light from the drawings' shading carried over the turning face, with
// markings and soft ridges fixed to the surface.

namespace serpent {

constexpr int N = 128, C = 64;
constexpr int kHead = 0x2AC, kBody = 0x2B5, kTail = 0x2BF;

using Canvas = std::vector<uint8_t>;                // colour indices, N x N, the origin at (C, C)

Canvas canvas(int index)
{
    Canvas c((size_t)N * N, 0);
    const Indexed& d = g_drawings.native(index);
    for (int y = 0; y < d.h; y++)
        for (int x = 0; x < d.w; x++) {
            const int X = x - d.ox + C, Y = y - d.oy + C;
            if (X >= 0 && Y >= 0 && X < N && Y < N)
                c[(size_t)Y * N + X] = d.px[(size_t)y * d.w + x];
        }
    return c;
}

// A picture being made: RGB and coverage (0 or 1, or between for the mixes).
struct Layer {
    std::vector<float> px = std::vector<float>((size_t)N * N * 4, 0.0f);
    float* at(int x, int y) { return &px[((size_t)y * N + x) * 4]; }
    const float* at(int x, int y) const { return &px[((size_t)y * N + x) * 4]; }
};

Layer lay(const Canvas& a, const uint32_t* colors)
{
    Layer L;
    for (size_t i = 0; i < a.size(); i++)
        if (a[i]) {
            const uint32_t c = colors[a[i]];
            L.px[i * 4] = (float)(c >> 16 & 255), L.px[i * 4 + 1] = (float)(c >> 8 & 255), L.px[i * 4 + 2] = (float)(c & 255);
            L.px[i * 4 + 3] = 1;
        }
    return L;
}

// b over a: b's pixels where it has them.
void over(Layer& a, const Layer& b)
{
    for (size_t i = 0; i < (size_t)N * N; i++)
        if (b.px[i * 4 + 3] > 0)
            std::copy_n(&b.px[i * 4], 4, &a.px[i * 4]);
}

// a and b mixed by t, kept where their coverage comes to a half.
Layer mix(const Layer& a, const Layer& b, float t)
{
    Layer o;
    for (size_t i = 0; i < (size_t)N * N; i++) {
        const float wa = a.px[i * 4 + 3] * (1 - t), wb = b.px[i * 4 + 3] * t, s = wa + wb;
        if (s < 0.5f)
            continue;
        for (int c = 0; c < 3; c++)
            o.px[i * 4 + c] = (a.px[i * 4 + c] * wa + b.px[i * 4 + c] * wb) / s;
        o.px[i * 4 + 3] = 1;
    }
    return o;
}

// The first and last + 1 rows a layer covers, from the origin.
bool rows(const Canvas& a, int& top, int& bottom)
{
    top = N, bottom = -1;
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++)
            if (a[(size_t)y * N + x]) {
                top = std::min(top, y), bottom = y + 1;
                break;
            }
    if (bottom < 0)
        return false;
    top -= C, bottom -= C;
    return true;
}

float catmull_rom(const float p[4], float t)
{
    return 0.5f * (2 * p[1] + (p[2] - p[0]) * t + (2 * p[0] - 5 * p[1] + 4 * p[2] - p[3]) * t * t +
                   (3 * p[1] - p[0] - 3 * p[2] + p[3]) * t * t * t);
}

// The balls cut into layers (as colour indices; 0 where a layer has nothing).
struct Parts {
    Canvas b[10], front[10], back[10], ball[10];
    Canvas E;                                       // the ball's outline: in every drawing
    float turn[20];                                 // the front fin's tip round the whole turn
    const uint8_t* rom = nullptr;
};

const Parts& parts()
{
    static Parts P;
    if (P.rom == g_drawings.rom)
        return P;
    P.rom = g_drawings.rom;
    auto Y = [](size_t i) { return (int)(i / N); };
    auto X = [](size_t i) { return (int)(i % N); };
    auto green = [](uint8_t v) { return v == 9 || v == 10 || v == 11; };
    for (int k = 0; k < 10; k++)
        P.b[k] = canvas(kBody + k);
    P.E.assign((size_t)N * N, 0);
    for (size_t i = 0; i < P.E.size(); i++) {
        bool all = std::abs(Y(i) - C) <= 6;
        for (int k = 0; k < 10 && all; k++)
            all = P.b[k][i] > 0;
        P.E[i] = all;
    }
    // Clean balls: the fins' green roots filled in.
    Canvas base[2] = {P.b[0], P.b[9]};
    for (int q = 0; q < 2; q++) {
        Canvas& z = base[q];
        for (size_t i = 0; i < z.size(); i++) {
            const bool bad = P.E[i] && (green(z[i]) || (z[i] == 1 && Y(i) >= C));
            if (bad)
                z[i] = Y(i) > C ? 15 : 13;
        }
        if (q == 0)
            for (size_t i = 0; i < z.size(); i++) {
                if (P.E[i] && Y(i) >= C + 3)
                    z[i] = P.b[9][i];
                if (P.E[i] && green(z[i]))
                    z[i] = 2;
            }
    }
    for (int k = 0; k < 10; k++) {
        const Canvas& a = P.b[k];
        Canvas& fr = P.front[k] = Canvas((size_t)N * N, 0);
        Canvas& bk = P.back[k] = Canvas((size_t)N * N, 0);
        Canvas& ball = P.ball[k] = Canvas((size_t)N * N, 0);
        for (size_t i = 0; i < a.size(); i++) {
            const int y = Y(i), x = X(i);
            const bool on = a[i] > 0 && !P.E[i], up = on && y < C, lo = on && y >= C;
            bool inn, f, b;
            if (k <= 4) {
                inn = P.E[i] && y >= C - 1 && (green(a[i]) || a[i] == 1);
                f = lo || inn, b = up;
            } else {
                inn = P.E[i] && y <= C + 1 &&
                      (green(a[i]) || (a[i] == 1 && y <= C - 4) || (a[i] == 2 && y <= C + 1 && std::abs(x - C) < 8 && x > C - 7));
                f = up || inn, b = lo;
            }
            const bool edge = b && y >= C - 6 && y <= C + 5;     // (the ball's own outline)
            b = b && !edge;
            if (f)
                fr[i] = a[i];
            if (b)
                bk[i] = a[i];
            if (P.E[i] || edge)
                ball[i] = inn ? base[k <= 4 ? 0 : 1][i] : a[i];
        }
    }
    for (int k = 0; k < 10; k++) {
        int t = 0, b = 0;
        rows(P.front[k], t, b);
        P.turn[k] = (float)(k <= 4 ? b : t);
        rows(P.back[k], t, b);
        P.turn[10 + k] = k <= 3 ? (float)t : k == 4 ? -5.0f : k == 5 ? 5.0f : (float)b;
    }
    return P;
}

// A fin between two drawings: e (from the origin) its rows; ea and eb the rows it has in each
// drawing. Row by row, its edges in between; colours mixed.
Layer morph(const Layer& A, const int ea[2], const Layer& B, const int eb[2], float t, const float e[2])
{
    Layer out;
    auto span = [](const Layer& L, int r, int& lo, int& hi) {
        lo = hi = 0;
        for (int x = 0; x < N; x++)
            if (L.at(x, r)[3] > 0) {
                lo = x;
                break;
            }
        for (int x = N - 1; x >= 0; x--)
            if (L.at(x, r)[3] > 0) {
                hi = x + 1;
                break;
            }
    };
    for (int j = 0; j < N; j++) {
        const float y = (float)j + 0.5f - C;
        if (!(y >= e[0] && y < e[1]))
            continue;
        const float v = (y - e[0]) / (e[1] - e[0]);
        int ra = std::min((int)std::floor(ea[0] + v * (ea[1] - ea[0]) + C), ea[1] + C - 1);
        int rb = (int)std::floor(eb[0] + v * (eb[1] - eb[0]) + C);
        ra = std::clamp(ra, 0, N - 1), rb = std::clamp(rb, 0, N - 1);
        int la, ha, lb, hb;
        span(A, ra, la, ha);
        span(B, rb, lb, hb);
        if (ha <= la && hb <= lb)
            continue;
        if (ha <= la)
            la = lb, ha = hb;
        if (hb <= lb)
            lb = la, hb = ha;
        const float l = la * (1 - t) + lb * t, h = ha * (1 - t) + hb * t;
        for (int i = 0; i < N; i++) {
            const float x = (float)i + 0.5f;
            if (!(x >= l && x < h))
                continue;
            const float u = (x - l) / (h - l);
            const float* ca = A.at(std::clamp((int)(la + u * (ha - la)), 0, N - 1), ra);
            const float* cb = B.at(std::clamp((int)(lb + u * (hb - lb)), 0, N - 1), rb);
            const float wa = ca[3] * (1 - t), wb = cb[3] * t, s = wa + wb;
            if (!(t > 0 && t < 1 ? s >= 0.5f : s > 0))
                continue;
            float* o = out.at(i, j);
            for (int c = 0; c < 3; c++)
                o[c] = (ca[c] * wa + cb[c] * wb) / s;
            o[3] = 1;
        }
    }
    return out;
}

// A ball at pose p (0-10, going round).
Layer body(float p, const uint32_t* colors)
{
    const Parts& P = parts();
    p = std::fmod(std::fmod(p, 10.0f) + 10.0f, 10.0f);
    const int k = std::min((int)p, 9), n = (k + 1) % 10;
    const float t = p - (float)k;
    if (t < 1e-6f)
        return lay(P.b[k], colors);
    auto T = [&](int o) {
        float q[4];
        for (int j = -1; j <= 2; j++)
            q[j + 1] = P.turn[((o + j) % 20 + 20) % 20];
        return catmull_rom(q, t);
    };
    auto masked = [](const Canvas& a, auto keep) {
        Canvas o((size_t)N * N, 0);
        for (size_t i = 0; i < a.size(); i++)
            if (keep((int)(i / N)))
                o[i] = a[i];
        return o;
    };
    if (k == 9) {                                   // upright: the fins swap front and back
        auto up = [](int y) { return y < C - 6; };
        auto dn = [](int y) { return y > C + 5; };
        Canvas e9((size_t)N * N, 0), e0((size_t)N * N, 0);
        for (size_t i = 0; i < e9.size(); i++)
            if (P.E[i])
                e9[i] = P.b[9][i], e0[i] = P.b[0][i];
        Layer o = mix(lay(e9, colors), lay(e0, colors), t);
        const Canvas pairs[2][2] = {{masked(P.front[9], up), masked(P.back[0], up)}, {masked(P.back[9], dn), masked(P.front[0], dn)}};
        for (int q = 0; q < 2; q++) {
            int ea[2], eb[2];
            if (!rows(pairs[q][0], ea[0], ea[1]) || !rows(pairs[q][1], eb[0], eb[1]))
                continue;
            const float tp = T(q ? 19 : 9);
            float e[2] = {ea[0] * (1 - t) + eb[0] * t, ea[1] * (1 - t) + eb[1] * t};
            e[tp < 0 ? 0 : 1] = tp;
            over(o, morph(lay(pairs[q][0], colors), ea, lay(pairs[q][1], colors), eb, t, e));
        }
        return o;
    }
    Layer o;
    int ea[2], eb[2];
    bool ha = rows(P.back[k], ea[0], ea[1]), hb = rows(P.back[n], eb[0], eb[1]);
    if (k == 4)
        ha = hb = false;
    if (ha || hb) {                                 // behind the ball
        const int s = k >= 5 ? 1 : -1;
        const Canvas& A = ha ? P.back[k] : P.back[n];
        const Canvas& B = hb ? P.back[n] : P.back[k];
        const int none[2] = {std::min(2 * s, 4 * s), std::max(2 * s, 4 * s)};
        int ga[2], gb[2];
        for (int q = 0; q < 2; q++)
            ga[q] = ha ? ea[q] : eb[q], gb[q] = hb ? eb[q] : ea[q];
        float e[2];
        for (int q = 0; q < 2; q++)
            e[q] = (float)(ha ? ea[q] : none[q]) * (1 - t) + (float)(hb ? eb[q] : none[q]) * t;
        const int root = s > 0 ? 0 : 1;
        if (ha && hb)
            e[1 - root] = T(10 + k);
        o = morph(lay(A, colors), ga, lay(B, colors), gb, t, e);
    }
    over(o, mix(lay(P.ball[k], colors), lay(P.ball[n], colors), t));
    if (rows(P.front[k], ea[0], ea[1]) && rows(P.front[n], eb[0], eb[1])) {
        float e[2] = {ea[0] * (1 - t) + eb[0] * t, ea[1] * (1 - t) + eb[1] * t};
        if (k != 4)
            e[k < 4 ? 1 : 0] = T(k);
        over(o, morph(lay(P.front[k], colors), ea, lay(P.front[n], colors), eb, t, e));
    }
    return o;
}

// Each column's first row and last + 1 (C where it has none).
void columns(const Canvas& a, int top[N], int bottom[N], int& first, int& last, bool* has = nullptr)
{
    first = N, last = -1;
    for (int x = 0; x < N; x++) {
        top[x] = bottom[x] = C;
        bool any = false;
        for (int y = 0; y < N; y++)
            if (a[(size_t)y * N + x]) {
                if (!any)
                    top[x] = y;
                any = true;
                bottom[x] = y + 1;
            }
        if (any)
            first = std::min(first, x), last = x;
        if (has)
            has[x] = any;
    }
}

// The head: a solid lying along X, its surface turned `step` degrees from drawing a to c.
Layer turned(const Canvas& a, const Canvas& c, float t, float step, const uint32_t* colors)
{
    if (t < 1e-6f)
        return lay(a, colors);
    int ta[N], ba[N], tc[N], bc[N], xa0, xa1, xc0, xc1;
    columns(a, ta, ba, xa0, xa1);
    columns(c, tc, bc, xc0, xc1);
    Layer out;
    if (xa1 < 0 || xc1 < 0)
        return out;
    const Layer A = lay(a, colors), B = lay(c, colors);
    const float l = xa0 * (1 - t) + xc0 * t, h = (xa1 + 1) * (1 - t) + (xc1 + 1) * t;
    constexpr float kDeg = 3.14159265f / 180;
    for (int i = 0; i < N; i++) {
        const float x = (float)i + 0.5f;
        if (!(x >= l && x < h))
            continue;
        const float u = (x - l) / (h - l);
        const int ia = (int)(xa0 + u * (xa1 + 1 - xa0)), ic = (int)(xc0 + u * (xc1 + 1 - xc0));
        const float top = ta[ia] * (1 - t) + tc[ic] * t, bot = ba[ia] * (1 - t) + bc[ic] * t;
        if (bot <= top)
            continue;
        for (int j = 0; j < N; j++) {
            const float y = (float)j + 0.5f;
            if (!(y >= top && y < bot))
                continue;
            const float v = std::clamp((y - top) / (bot - top) * 2 - 1, -0.999f, 0.999f);
            const float ph = std::asin(v) / kDeg, pa = ph + step * t, pc = ph - step * (1 - t);
            const float va = std::sin(std::clamp(pa, -89.0f, 89.0f) * kDeg), vc = std::sin(std::clamp(pc, -89.0f, 89.0f) * kDeg);
            float wa = (1 - t) * std::clamp((90 - std::fabs(pa)) / 25, 0.0f, 1.0f) + 1e-4f * (1 - t);
            float wc = t * std::clamp((90 - std::fabs(pc)) / 25, 0.0f, 1.0f) + 1e-4f * t;
            const int ja = std::clamp((int)(ta[ia] + (va + 1) / 2 * (ba[ia] - ta[ia])), ta[ia], ba[ia] - 1);
            const int jc = std::clamp((int)(tc[ic] + (vc + 1) / 2 * (bc[ic] - tc[ic])), tc[ic], bc[ic] - 1);
            const float* ca = A.at(ia, ja);
            const float* cc = B.at(ic, jc);
            wa *= ca[3], wc *= cc[3];
            const float s = wa + wc;
            if (s <= 0)
                continue;
            float* o = out.at(i, j);
            for (int q = 0; q < 3; q++)
                o[q] = (ca[q] * wa + cc[q] * wc) / s;
            o[3] = 1;
        }
    }
    return out;
}

Layer head(float p, const uint32_t* colors)
{
    p = std::fmod(std::fmod(p, 8.0f) + 8.0f, 8.0f);
    const int k = std::min((int)p, 7);
    return turned(canvas(kHead + k), canvas(kHead + (k + 1) % 8), p - (float)k, 45, colors);
}

// The tail's drawings, their columns, and their shading as smooth light levels.
struct TailParts {
    Canvas d[4];
    int top[4][N], bottom[4][N], first[4], last[4];
    std::vector<float> shade[4];                    // 24 rows x its columns from the stalk's end
    int shade_w[4];
    const uint8_t* rom = nullptr;
};

const TailParts& tail_parts()
{
    static TailParts T;
    if (T.rom == g_drawings.rom)
        return T;
    T.rom = g_drawings.rom;
    float level[16] = {};
    level[1] = 4, level[9] = 3, level[10] = 2, level[11] = 1, level[2] = 0;
    for (int q = 0; q < 4; q++) {
        T.d[q] = canvas(kTail + q);
        bool has[N];
        columns(T.d[q], T.top[q], T.bottom[q], T.first[q], T.last[q], has);
        std::vector<int> xs;
        for (int x = std::max(T.first[q], C - 1); x <= T.last[q]; x++)
            if (has[x])
                xs.push_back(x);
        const int W = (int)xs.size();
        T.shade_w[q] = W;
        std::vector<float> g((size_t)24 * W);
        for (int j = 0; j < W; j++) {
            const int x = xs[(size_t)j], a = T.top[q][x], b = T.bottom[q][x];
            for (int r = 0; r < 24; r++)
                g[(size_t)r * W + j] = level[T.d[q][(size_t)std::min((int)(a + (r + 0.5f) / 24 * (b - a)), b - 1) * N + x]];
        }
        // Smoothed down each column, then along each row (edges held).
        auto smooth = [&](bool down, int reach, float spread) {
            std::vector<float> k((size_t)2 * reach + 1);
            float sum = 0;
            for (int i = -reach; i <= reach; i++)
                sum += k[(size_t)(i + reach)] = std::exp(-(float)(i * i) / spread);
            for (float& v : k)
                v /= sum;
            std::vector<float> o(g.size(), 0.0f);
            for (int r = 0; r < 24; r++)
                for (int j = 0; j < W; j++)
                    for (int i = -reach; i <= reach; i++) {
                        const int rr = down ? std::clamp(r + i, 0, 23) : r, jj = down ? j : std::clamp(j + i, 0, W - 1);
                        o[(size_t)r * W + j] += k[(size_t)(i + reach)] * g[(size_t)rr * W + jj];
                    }
            g = o;
        };
        if (W) {
            smooth(true, 9, 10);
            smooth(false, 3, 3);
        }
        T.shade[q] = g;
    }
    return T;
}

// The tail at pose p (0-4, going round): a flat paddle turning, its front going down, 45 degrees a
// drawing; its upper edge comes across the front, the bright face above it, the dark one below.
Layer tail(float p, const uint32_t* colors)
{
    const TailParts& T = tail_parts();
    p = std::fmod(std::fmod(p, 4.0f) + 4.0f, 4.0f);
    const int k = std::min((int)p, 3), n = (k + 1) % 4;
    const float t = p - (float)k;
    constexpr float kRad = 3.14159265f / 180;
    Layer o;
    Layer L[4];
    for (int q = 0; q < 4; q++)
        L[q] = lay(T.d[q], colors);
    for (int q = 0; q < 4; q++)
        if (T.last[q] < 0)
            return o;
    if (t < 1e-6f) {
        o = L[k];
    } else {
        auto H = [](float f) { return std::hypot(6 * std::cos(f), 2.5f * std::sin(f)); };
        const float f = 45 * p * kRad, f0 = 45.0f * k * kRad, f1 = (45.0f * k + 45) * kRad;
        const float g = (H(f) - H(f0)) / (H(f1) - H(f0));
        const float rim = -6 * std::cos(f) / H(f);
        const float l = T.first[k] * (1 - t) + T.first[n] * t, h = (T.last[k] + 1) * (1 - t) + (T.last[n] + 1) * t;
        for (int i = 0; i < N; i++) {
            const float x = (float)i + 0.5f;
            if (!(x >= l && x < h))
                continue;
            const float u = (x - l) / (h - l);
            int c[4];
            for (int q = 0; q < 4; q++)
                c[q] = (int)(T.first[q] + u * (T.last[q] + 1 - T.first[q]));
            const float top = T.top[k][c[k]] * (1 - g) + T.top[n][c[n]] * g;
            const float bot = T.bottom[k][c[k]] * (1 - g) + T.bottom[n][c[n]] * g;
            auto tex = [&](int d, float v, float rgb[3]) {
                const int a = T.top[d][c[d]], b = T.bottom[d][c[d]];
                const int y = std::clamp((int)(a + (v + 1) / 2 * (b - a)), a, std::max(a, b - 1));
                std::copy_n(L[d].at(c[d], y), 3, rgb);
            };
            for (int j = 0; j < N; j++) {
                const float y = (float)j + 0.5f;
                if (!(y >= top && y < bot))
                    continue;
                const float v = (y - top) / (bot - top) * 2 - 1;
                float z[3], A[3], B[3];
                if (x < C - 1) {                        // (the round stalk)
                    tex(k, v, A);
                    tex(n, v, B);
                    for (int q = 0; q < 3; q++)
                        z[q] = A[q] * (1 - t) + B[q] * t;
                } else {
                    const float dn = std::clamp((v - rim) / std::max(1 - rim, 1e-6f) * 2 - 1, -1.0f, 1.0f);
                    const float up = std::clamp((v + 1) / std::max(rim + 1, 1e-6f) * 2 - 1, -1.0f, 1.0f);
                    const float a = std::min(p, 1.0f), b = std::max(p - 3, 0.0f);
                    float A0[3], A1[3], B3[3], B0[3], M[3];
                    tex(0, dn, A0), tex(1, dn, A1), tex(3, up, B3), tex(0, up, B0), tex(2, v, M);
                    const float w = std::max(0.0f, 1 - std::fabs(p - 2) / 0.6f);
                    for (int q = 0; q < 3; q++) {
                        A[q] = A0[q] * (1 - a) + A1[q] * a;
                        B[q] = B3[q] * (1 - b) + B0[q] * b;
                        z[q] = (v < rim ? B[q] : A[q]) * (1 - w) + M[q] * w;
                    }
                }
                float* out = o.at(i, j);
                std::copy_n(z, 3, out);
                out[3] = 1;
            }
        }
    }
    // The paddle again: light and shade from the drawings, the markings fixed to its surface.
    int x0 = N, x1 = -1;
    for (int x = 0; x < N; x++)
        for (int y = 0; y < N; y++)
            if (o.at(x, y)[3] > 0) {
                x0 = std::min(x0, x), x1 = x;
                break;
            }
    if (x1 < 0)
        return o;
    const float h = (float)(x1 + 1), ph = 45 * p, rim = -std::cos(ph * kRad);
    const uint8_t shades[5] = {2, 11, 10, 9, 1};
    for (int i = C - 1; i <= x1; i++) {
        int y0 = -1, count = 0;
        for (int y = 0; y < N; y++)
            if (o.at(i, y)[3] > 0) {
                if (y0 < 0)
                    y0 = y;
                count++;
            }
        if (!count)
            continue;
        const float x = (float)i + 0.5f - (C - 1), u = x / (h - (C - 1));
        auto s = [&](int q, float v) {
            const int W = T.shade_w[q];
            if (!W)
                return 0.0f;
            return T.shade[q][(size_t)std::clamp((int)((v + 1) * 12), 0, 23) * W + std::min((int)(u * W), W - 1)];
        };
        for (int y = 0; y < N; y++) {
            float* out = o.at(i, y);
            if (out[3] <= 0)
                continue;
            const float v = ((float)(y - y0) + 0.5f) / (float)count * 2 - 1;
            const float dn = std::clamp((v - rim) / std::max(1 - rim, 1e-6f) * 2 - 1, -1.0f, 1.0f);
            const float up = std::clamp((v + 1) / std::max(rim + 1, 1e-6f) * 2 - 1, -1.0f, 1.0f);
            const float a = std::min(p, 1.0f), b = std::max(p - 3, 0.0f);
            float z = v < rim ? s(3, up) * (1 - b) + s(0, up) * b : s(0, dn) * (1 - a) + s(1, dn) * a;
            const float deg = std::asin(std::clamp(v, -0.999f, 0.999f)) / kRad;
            // 12 rows of markings to the half turn, moving down with it: the dotted shading, lighter.
            const int ri = (int)(std::fmod(std::fmod(deg - ph, 180.0f) + 180.0f, 180.0f) / 15), xi = (int)x;
            z += (ri + xi) % 2 ? 0.27f : -0.27f;
            // Ridges along the tail, 45 degrees apart, bending a little ("Softest ridges").
            const float d = std::fmod(std::fmod(deg - ph + 10 * std::sin(u * 3.14159265f) - 5, 45.0f) + 45.0f, 45.0f);
            z += 0.15f * (d < 13 ? -1.3f : d > 35 ? 0.8f : 0.0f) * std::min(1.0f, u * 5 + 0.2f);
            const uint32_t col = colors[shades[std::clamp((int)std::nearbyint(z), 0, 4)]];
            out[0] = (float)(col >> 16 & 255), out[1] = (float)(col >> 8 & 255), out[2] = (float)(col & 255);
        }
    }
    return o;
}

// A layer as a picture, cropped to what it covers.
Picture picture(const Layer& L)
{
    int x0 = N, y0 = N, x1 = 0, y1 = 0;
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++)
            if (L.at(x, y)[3] > 0)
                x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x + 1), y1 = std::max(y1, y + 1);
    Picture pic;
    if (x1 <= x0)
        return pic;
    pic.w = x1 - x0, pic.h = y1 - y0, pic.ox = C - x0, pic.oy = C - y0;
    pic.argb.resize((size_t)pic.w * pic.h);
    for (int y = 0; y < pic.h; y++)
        for (int x = 0; x < pic.w; x++) {
            const float* c = L.at(x + x0, y + y0);
            pic.argb[(size_t)y * pic.w + x] =
                c[3] > 0 ? (uint32_t)std::lround(std::min(c[3], 1.0f) * 255) << 24 | (uint32_t)std::lround(c[0]) << 16 |
                               (uint32_t)std::lround(c[1]) << 8 | (uint32_t)std::lround(c[2])
                         : 0;
        }
    return pic;
}

}  // namespace serpent
