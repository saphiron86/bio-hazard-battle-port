// Smooth Animations: stage 4's slime and pink columns (included by smooth_enemies.cpp, after
// smooth_flappers.inc, whose outlines it uses).
//
// The dripping slime ($3FE, 8 drawings by the table at $00C084 of its +$4A, 4 frames each, 129
// frames round) lets go a drop as it comes to the last, the empty sac. It is morphed; from there
// the stretched sac ($404 above its neck) springs back over 7 frames, and swells again until it is
// back on the game's timing 17.5 frames after. The part below the neck rounds off into the drop.
//
// The drops ($406): 2 drawings falling, 4 crawling on a slope, 5 on the flat, 4 frames each (word
// +$28, $40 a frame). Between drawings, and over 6 or 8 frames where one kind follows another, the
// outline lies between theirs, and the colours run along the slime's own, as much of each as the
// two drawings have; the body turns with the ground.
//
// The pink columns ($421): two halves of 4 parts, 32 pixels apart, slide in from above and below
// (tips, drawings 5 and 8) and join; the game squeezes each part in and out, 16 frames round. Here
// a wave slides along each side, down the left (64 pixels, 32 frames), up the right (76 pixels,
// 36.6 frames), 3.5 pixels deep, over the straight drawing. The tips touch in drawings the ROM has
// but the game never shows (4 and 7), then a neck ($424 and $427's outline) fills out in 14 frames.
namespace slime {

using turners::Fine;
using turners::rgb_of;

// A drawing, or part of one: how far each half pixel is from its outline (below 0 inside), and its
// colour or, outside, the nearest.
struct Field {
    int x0 = 0, y0 = 0, w = 0, h = 0;               // (from the origin, in pixels; w, h in half pixels)
    std::vector<float> away;
    std::vector<uint8_t> color;
    int count[16] = {};
    float far(float x, float y) const
    {
        const float u = std::clamp((x - (float)x0) * 2 - 0.5f, 0.0f, (float)w - 1.001f);
        const float v = std::clamp((y - (float)y0) * 2 - 0.5f, 0.0f, (float)h - 1.001f);
        const int i = (int)u, j = (int)v;
        const float a = u - (float)i, b = v - (float)j;
        const float* p = &away[(size_t)j * w + i];
        return (p[0] * (1 - a) + p[1] * a) * (1 - b) + (p[w] * (1 - a) + p[w + 1] * a) * b;
    }
    uint8_t at(float x, float y) const
    {
        const int i = std::clamp(turners::down((x - (float)x0) * 2), 0, w - 1), j = std::clamp(turners::down((y - (float)y0) * 2), 0, h - 1);
        return color[(size_t)j * w + i];
    }
};
constexpr int kSac = 0x3FE, kDrop = 0x406, kNeck = 32, kHang = 0x34;
constexpr int kTop = 100, kEmpty = 101, kPart = 102;    // (fields: the stretched sac above its neck, the empty one, the hanging part)
const Field& field(int which)
{
    static std::map<int, Field> kept;
    static const uint8_t* rom = nullptr;
    if (rom != g_drawings.rom)
        kept.clear(), rom = g_drawings.rom;
    Field& f = kept[which];
    if (f.w)
        return f;
    const bool drop = which < kTop || which == kPart;
    const Indexed& d = g_drawings.get(which < kTop ? kDrop + which : kSac + (which == kEmpty ? 7 : 6));
    f.x0 = drop ? -22 : -34, f.y0 = drop ? -22 : -3, f.w = drop ? 88 : 128, f.h = drop ? 88 : 80;
    f.color.assign((size_t)f.w * f.h, 0);
    for (int j = 0; j < f.h; j++)
        for (int i = 0; i < f.w; i++) {
            const float x = (float)f.x0 + ((float)i + 0.5f) / 2, y = (float)f.y0 + ((float)j + 0.5f) / 2 + (which == kPart ? kHang : 0);
            if ((which == kTop && y >= kNeck) || (which == kPart && y < kNeck))
                continue;
            const uint8_t c = d.at(turners::down(x * kBig) + d.ox, turners::down(y * kBig) + d.oy);
            f.color[(size_t)j * f.w + i] = c;
            if (c)
                f.count[c]++;
        }
    f.away = flappers::outline(f.color, f.h, f.w);
    return f;
}

// One of the drawings a shape lies between: its share, turned clockwise, mirrored, stretched down.
struct Look { const Field* f; float share, co = 1, si = 0; bool mirror = false; float stretch = 1; };
Picture between(const Look* looks, int n, int reach, const uint32_t* colors)
{
    // The slime's colours in order of brightness.
    int order[16], many = 0;
    float rank[16] = {}, rgb[16][3], most = 0;
    for (int c = 1; c < 16; c++)
        for (int i = 0; i < n; i++)
            if (looks[i].f->count[c]) {
                order[many++] = c;
                break;
            }
    for (int c = 0; c < 16; c++)
        rgb_of(colors[c], rgb[c]);
    auto light = [&](int c) { return rgb[c][0] * 0.3f + rgb[c][1] * 0.59f + rgb[c][2] * 0.11f; };
    std::stable_sort(order, order + many, [&](int a, int b) { return light(a) < light(b); });
    for (int i = 0; i < many; i++)
        rank[order[i]] = (float)i;
    for (int i = 0; i < n; i++)
        most = std::max(most, looks[i].share);

    Fine f(reach, 2);
    const int N = f.n;
    std::vector<float> p((size_t)N * N), q;
    std::vector<int> in;
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            const float X = (float)x / 2 + 0.25f - (float)reach, Y = (float)y / 2 + 0.25f - (float)reach;
            float away = 0, v = 0;
            for (int i = 0; i < n; i++) {
                const Look& l = looks[i];
                float sx = X * l.co + Y * l.si, sy = (-X * l.si + Y * l.co) / l.stretch;
                if (l.mirror)
                    sx = -sx;
                away += l.share * l.f->far(sx, sy);
                v += l.share * rank[l.f->at(sx, sy)];
            }
            p[(size_t)y * N + x] = v;
            if (away <= 0)
                in.push_back(y * N + x);
        }
    // Softened a little, so two highlights read as one moving, then given back its light: as much
    // of each colour as the drawings have, brightest where it was brightest.
    const float mid = std::min(2 - 2 * most, 1.0f), sigma = (1.2f + 2.4f * mid) / 4, a = std::min(sigma * sigma / 2, 0.4f);
    for (const int step : {1, N}) {
        q = p;
        for (int i = N; i < N * (N - 1); i++)
            p[(size_t)i] = q[(size_t)i] * (1 - 2 * a) + (q[(size_t)(i - step)] + q[(size_t)(i + step)]) * a;
    }
    std::stable_sort(in.begin(), in.end(), [&](int i, int j) { return p[(size_t)i] < p[(size_t)j]; });
    int at[8] = {}, sum[8] = {}, whole[8] = {};
    for (int i = 0; i < n; i++) {
        for (const int c : looks[i].f->count)
            whole[i] += c;
        sum[i] = looks[i].f->count[order[0]];
    }
    for (size_t k = 0; k < in.size(); k++) {
        float v = 0;
        for (int i = 0; i < n; i++) {
            const float want = ((float)k + 0.5f) / (float)in.size() * (float)whole[i];
            while (at[i] + 1 < many && (float)sum[i] <= want)
                sum[i] += looks[i].f->count[order[++at[i]]];
            v += looks[i].share * (float)at[i];
        }
        const int low = std::clamp((int)v, 0, std::max(many - 2, 0));
        const float t = std::clamp(v - (float)low, 0.0f, 1.0f);
        const float *A = rgb[order[low]], *B = rgb[order[std::min(low + 1, many - 1)]];
        const float c[3] = {A[0] + (B[0] - A[0]) * t, A[1] + (B[1] - A[1]) * t, A[2] + (B[2] - A[2]) * t};
        f.over(in[k] % N, in[k] / N, c, 1);
    }
    return f.picture();
}

// ---- The dripping slime
constexpr uint32_t kSacCode = 0x00C0B4;
// What it shows on frame f of its 129: springing back, frame `back` of 7, or else a pose, 0-8 (8
// being 0 again).
struct Drip { int back = -1; float pose = 0; };
Drip drip(const uint8_t* table, int f)
{
    int g = -1;                                     // (frames since it let go)
    for (const int from : {56, 88, 120})
        if (f >= from && f < from + 18)
            g = f - from;
    const float late = f < 10 ? 1.0f : 0.0f;        // (the round's last frame is one longer)
    if (f < 10)
        g = f + 9;
    if (g >= 0 && g < 7)
        return {g, 0};
    if (g >= 0) {
        const float keys[5][2] = {{7, 7}, {10.5f + late, 8}, {13.5f + late, 9}, {15.5f + late, 10}, {17.5f + late, 11}};
        const float v = crawlers::knots(keys, 5, (float)g);
        return {-1, v >= 8 ? v - 8 : v};
    }
    const float u = ((float)f - 1.5f) / 4;
    const int i = (int)u, from = table[i], to = table[i + 1];
    if (to == 7)                                    // (held until it lets go)
        return {-1, 6};
    return {-1, (float)from + (float)(to - from) * (u - (float)i)};
}
Picture recoil(int back, const uint32_t* colors)
{
    const float p = (float)back / 7, e = p * p * (3 - 2 * p), high = kNeck - (kNeck - 23) * e;
    const Look looks[2] = {{&field(kTop), 1 - e, 1, 0, false, high / kNeck}, {&field(kEmpty), e, 1, 0, false, high / 23}};
    return between(looks, 2, 36, colors);
}

// ---- The drops
enum Way { Fall, Slope, Flat, Round };              // (Round: the part that hung from the sac)
constexpr int kFrames[4] = {8, 16, 20, 1}, kFirst[4] = {0, 2, 6, 0};
struct Drop {
    int way = Fall, frame = 0, was = -1, was_frame = 0; // (was: what it changes from, -1 nothing)
    bool flip = false, was_flip = false;
    int done = 0, over = 1;                         // (frames of the change, of how many)
    int word = -1;
    uint32_t seen = 0;
};
std::map<uint16_t, Drop> g_drops;                   // (by RAM address)
uint32_t g_tables = 0;
void clear() { g_drops.clear(); }
void next_table()
{
    g_tables++;
    std::erase_if(g_drops, [](const auto& e) { return e.second.seen + 2 < g_tables; });
}
const Drop& track(uint16_t obj, int word, bool flip, bool let_go)
{
    const bool known = g_drops.count(obj) != 0;
    Drop& d = g_drops[obj];
    d.seen = g_tables;
    if (d.word == word)
        return d;
    d.word = word;
    const int drawing = word >> 8, way = drawing < 2 ? Fall : drawing < 6 ? Slope : Flat;
    const int frame = (word - (kFirst[way] << 8)) >> 6;
    if (!known) {
        if (let_go)
            d.was = Round, d.over = 5, d.was_flip = flip;
    } else if (way != d.way) {
        if (d.was == way && d.done < d.over)        // (back again before it was done)
            d.done = std::max(d.over - d.done - 1, 0);
        else
            d.over = way == Fall || d.way == Fall ? 6 : 8, d.done = 0;
        d.was = d.way, d.was_frame = (d.frame + 1) % kFrames[d.way], d.was_flip = d.flip;
    } else if (d.was >= 0) {
        if (++d.done >= d.over)
            d.was = -1;
        else
            d.was_frame = (d.was_frame + 1) % kFrames[d.was];
    }
    d.way = way, d.frame = frame, d.flip = flip;
    return d;
}
// A drop as a number: what it changes from and to, their frames, and whether they face apart.
int packed(const Drop& d)
{
    const bool changing = d.was >= 0;
    return d.way | d.frame << 2 | (changing ? d.was : d.way) << 7 | (changing ? d.was_frame : d.frame) << 9 |
           (changing && d.was_flip != d.flip ? 1 << 14 : 0);
}
float share(const Drop& d)
{
    if (d.was < 0)
        return 1;
    const float t = ((float)d.done + 0.5f) / (float)d.over;
    return d.was == Round ? t : t * t * (3 - 2 * t);
}
// Drawn the way the drop faces now, `e` of the way from what it was.
Picture drop(int packed, float e, const uint32_t* colors)
{
    constexpr float kTilt = 0.555f;                 // (the slope's drawings lie 32 degrees down to the right)
    Look looks[4];
    int n = 0;
    const int ways[2] = {packed >> 7 & 3, packed & 3}, frames[2] = {packed >> 9 & 31, packed >> 2 & 31};
    const bool apart = packed & 1 << 14, turns = ways[0] + ways[1] == Slope + Flat && ways[0] != ways[1] && ways[0] != Fall && ways[1] != Fall;
    const float sloped = ways[1] == Slope ? e : 1 - e;
    for (int k = 0; k < 2; k++) {
        const float part = k ? e : 1 - e;
        if (part <= 0)
            continue;
        if (ways[k] == Round) {
            looks[n++] = {&field(kPart), part};
            continue;
        }
        const int m = kFrames[ways[k]] / 4;
        const float u = ((float)frames[k] - 1.5f) / 4 + (float)m;
        const int i = (int)u;
        float turn = turns ? kTilt * (ways[k] == Slope ? sloped - 1 : sloped) : 0;
        if (apart && ways[1] != Slope)              // (it faces as the flat one does; the slope is mirrored)
            turn = -turn;
        for (int j = 0; j < 2; j++)
            looks[n++] = {&field(kFirst[ways[k]] + (i + j) % m), part * (j ? u - (float)i : 1 - u + (float)i), std::cos(turn), std::sin(turn),
                          apart && !k};
    }
    return between(looks, n, 22, colors);
}

// ---- The pink columns
constexpr int kColumn = 0x421;
// A part `y` below where the halves join, showing `drawing`; the tips `gap` from there, or joined
// for `age` frames (0: not yet); `clock` counts frames.
Picture column(int drawing, float y, float gap, int age, int clock, const uint32_t* colors)
{
    // How far in the neck's sides lie, from 16 above where they join to 16 below.
    static float neck[2][32];
    static const uint8_t* rom = nullptr;
    if (rom != g_drawings.rom) {
        rom = g_drawings.rom;
        float raw[2][32] = {};
        for (int r = 0; r < 32; r++) {
            int from = 13, to = -14;
            for (int s = 0; s < 2; s++) {
                const Indexed& d = g_drawings.native(kColumn + (s ? 6 : 3));
                for (int x = -13; x < 13; x++)
                    if (d.at(x + d.ox, r - 16 + (s ? -8 : 8) + d.oy))
                        from = std::min(from, x), to = std::max(to, x);
            }
            if (to >= from)
                raw[0][r] = (float)(from + 13), raw[1][r] = (float)(12 - to);
        }
        for (int s = 0; s < 2; s++)
            for (int r = 0; r < 32; r++)
                neck[s][r] = raw[s][r] / 2 + (raw[s][std::max(r - 1, 0)] + raw[s][std::min(r + 1, 31)]) / 4;
    }
    const Indexed& d = g_drawings.native(drawing);
    Picture pic;
    pic.w = 28, pic.h = d.h, pic.ox = 14, pic.oy = d.oy;
    pic.argb.assign((size_t)pic.w * pic.h, 0);
    const bool joined = age >= 3;
    auto smooth = [](float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3 - 2 * t); };
    for (int j = 0; j < d.h; j++) {
        const float Y = y + (float)(j - d.oy) + 0.5f;
        float z = smooth(((joined ? std::fabs(Y) : std::min(std::fabs(Y + gap - 4), std::fabs(Y - gap + 4))) - 6) / 26);
        if (joined)
            z += (1 - z) * smooth((float)(age - 3) / 24);
        auto wave = [&](float turns) { return 1.75f * z * (1 - std::cos(6.2831853f * turns)); };
        float in[2] = {wave(Y / 64 - (float)clock / 32), wave(Y / 76 + (float)clock * 3.5f / 128 + 0.35f)};
        const int r = turners::down(Y) + 16;
        if (joined && age < 17 && r >= 0 && r < 32) {
            const float left = 1 - (float)(age - 3) / 14, e = 1.25f * (1 - left * left) - 0.25f;
            in[0] += neck[0][r] * (1 - e), in[1] += neck[1][r] * (1 - e);
        }
        const float L = -13 + in[0], scale = 26 / std::max(26 - in[0] - in[1], 1.0f);
        for (int x = 0; x < pic.w; x++) {
            float sum[3] = {};
            int n = 0;
            for (int s = 0; s < 4; s++) {
                const int X = turners::down(-13 + ((float)(x - 14) + 0.125f + (float)s / 4 - L) * scale);
                const uint8_t c = X >= -13 && X < 13 ? d.at(X + d.ox, j) : 0;
                if (!c)
                    continue;
                float o[3];
                rgb_of(colors[c], o);
                for (int k = 0; k < 3; k++)
                    sum[k] += o[k];
                n++;
            }
            if (!n)
                continue;
            for (float& v : sum)
                v /= (float)n;
            pic.argb[(size_t)j * pic.w + x] = argb_of(sum, (float)n / 4);
        }
    }
    return pic;
}

}  // namespace slime
