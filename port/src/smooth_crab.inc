// The crab-walker (included by smooth_enemies.cpp, inside its unnamed namespace).
//
// Its pieces are objects with animations $3BE-$3D1: shell and face pieces, arms ($3C2, 6
// drawings; the one swinging has code $00AD9C), leg bones ($3C8, 9 drawings of a rod turning
// about its centre) and feet ($3D1). Unlike the other enemies the game moves a whole piece,
// drawing and place, only every 2-4 frames: there is no pose in between to read. So, as the
// approved preview (build/anim/e8/crab.py): each piece follows one path through the game's steps
// shown kDelay frames late, holding each step and gliding into the next over the kDelay frames
// before it, in level coordinates so the scroll stays smooth. Leg bones turn to the angle in
// between; a lower leg (shin) is turned to reach from its foot to the knee at the end of the
// thigh above it, and drawn under it; the swinging arm's forearm turns about its elbow (pivots
// and angles fitted between its drawings); the other pieces glide with the drawing the game
// showed kDelay frames ago.

namespace crab {

constexpr int kDelay = 4;
constexpr int kLeg = 0x3C8, kArm = 0x3C2, kFoot = 0x3D1;
const float kLegAngle[9] = {0, 12, 22, 34, 44, 56, 68, 80, 92};   // each leg drawing, degrees clockwise
// The arm's steps (drawing k to k + 1, going round): the elbow from the origin and the turn.
const float kElbow[6][3] = {{-32, 4, 2.14675498f}, {-30, -6, 0.89011792f}, {-24, 2, 0.62831853f},
                            {-38, -22, 1.57079633f}, {-60, -16, 0.36651914f}, {20, -12, -0.26179939f}};
const float kBall[2] = {1.5f, 24}, kEnd[2] = {0, -24};           // leg drawing 0: its ends from the pivot

bool part(int base) { return base >= 0x3BE && base <= 0x3D1; }

struct State {
    int x = 0, y = 0;                               // in the level
    int drawing = 0;                                // animation index
    uint16_t flips = 0;                             // the object word's & $7800 (flips, palette)
    int base = 0;
    uint32_t code = 0;
    bool same_place(const State& o) const { return x == o.x && y == o.y; }
    bool operator==(const State& o) const
    {
        return same_place(o) && drawing == o.drawing && flips == o.flips && base == o.base && code == o.code;
    }
};

struct Track {
    std::vector<std::pair<int, State>> keys, place_keys;   // where the state (or the place) changed
    std::vector<std::pair<int, State>> recent;
    int seen = 0;
};
std::map<uint16_t, Track> g_tracks;
int g_frame = 0;

void record(uint16_t obj, const State& s)
{
    Track& t = g_tracks[obj];
    if (!t.keys.empty() && t.seen < g_frame - 1) // (gone a while: a new piece in its slot)
        t = Track{};
    t.seen = g_frame;
    if (t.keys.empty() || !(t.keys.back().second == s))
        t.keys.emplace_back(g_frame, s);
    if (t.place_keys.empty() || !t.place_keys.back().second.same_place(s))
        t.place_keys.emplace_back(g_frame, s);
    t.recent.emplace_back(g_frame, s);
    const int g = g_frame - kDelay;
    for (auto* v : {&t.keys, &t.place_keys, &t.recent})
        while (v->size() > 1 && (*v)[1].first <= g)
            v->erase(v->begin());
}

void forget_old()
{
    for (auto it = g_tracks.begin(); it != g_tracks.end();)
        it = it->second.seen < g_frame - 60 ? g_tracks.erase(it) : std::next(it);
}

// Where a piece is shown: the step before, the step after and how far between.
struct Glide {
    State a, b;
    float t = 1;
    float x() const { return (float)a.x + (float)(b.x - a.x) * t; }
    float y() const { return (float)a.y + (float)(b.y - a.y) * t; }
};

Glide glide(const std::vector<std::pair<int, State>>& keys)
{
    Glide r;
    const int g = g_frame - kDelay;
    size_t k = 0;
    for (size_t j = 0; j < keys.size(); j++)
        if (keys[j].first <= g)
            k = j;
    r.a = r.b = keys[k].second;
    if (k + 1 >= keys.size())
        return r;
    const int u0 = keys[k].first, u1 = keys[k + 1].first, w0 = std::max(u0, u1 - kDelay);
    const State& b = keys[k + 1].second;
    if (std::abs(r.a.x - b.x) > 24 || std::abs(r.a.y - b.y) > 24)
        return r;                                   // (a jump: no glide)
    r.b = b;
    r.t = std::clamp((float)(g - w0) / (float)(u1 - w0), 0.0f, 1.0f);
    return r;
}

Glide shown(const Track& t)
{
    // Leg bones and the swinging arm glide through every step of their own (the arm changes its
    // drawing every 3 frames, apart from its moves).
    const State& c = t.recent.front().second;       // (the state kDelay frames ago)
    if (t.keys.back().second.base == kLeg || c.code == 0x00AD9C)
        return glide(t.keys);
    Glide r = glide(t.place_keys);
    for (State* s : {&r.a, &r.b})
        s->drawing = c.drawing, s->flips = c.flips, s->base = c.base, s->code = c.code;
    return r;
}

// v (from a leg drawing's pivot) turned `deg` and flipped as the piece is.
void leg_vector(const float v[2], float deg, uint16_t flips, float out[2])
{
    const float r = deg * 3.14159265f / 180, c = std::cos(r), s = std::sin(r);
    out[0] = v[0] * c - v[1] * s, out[1] = v[0] * s + v[1] * c;
    if (flips & 0x0800)
        out[0] = -out[0];
    if (flips & 0x1000)
        out[1] = -out[1];
}

float leg_angle(const Glide& g)
{
    auto angle = [](int d) { return kLegAngle[std::clamp(d - kLeg, 0, 8)]; };
    return angle(g.a.drawing) + (angle(g.b.drawing) - angle(g.a.drawing)) * g.t;
}

// The leg drawing nearest `deg`, turned the rest of the way about its pivot (unflipped).
Picture bone(float deg, const uint32_t* colors)
{
    int k = 0;
    for (int j = 1; j < 9; j++)
        if (std::fabs(kLegAngle[j] - deg) < std::fabs(kLegAngle[k] - deg))
            k = j;
    const Indexed& d = g_drawings.get(kLeg + k);
    Picture pic;
    if (!d.w)
        return pic;
    const float rx = (float)std::max(d.ox, d.w - d.ox), ry = (float)std::max(d.oy, d.h - d.oy);
    const int r = (int)std::ceil(std::sqrt(rx * rx + ry * ry) / kBig) + 1;
    pic.w = pic.h = 2 * r, pic.ox = pic.oy = r;
    pic.argb.assign((size_t)pic.w * pic.h, 0);
    const float a = (deg - kLegAngle[k]) * 3.14159265f / 180, c = std::cos(a), s = std::sin(a);
    for (int y = 0; y < pic.h; y++)
        for (int x = 0; x < pic.w; x++)
            if (const uint8_t v = turned(d, c, s, x, y, pic.ox, pic.oy))
                pic.argb[(size_t)y * pic.w + x] = 0xFF000000u | colors[v];
    return pic;
}

// The swinging arm at pose p (0-6, going round): the shoulder as it is, the forearm turned about
// the elbow from one drawing towards the next, switching drawings halfway (unflipped).
Picture arm(float p, const uint32_t* colors)
{
    p = std::fmod(std::fmod(p, 6.0f) + 6.0f, 6.0f);
    const int k = std::min((int)p, 5), n = (k + 1) % 6;
    const float t = p - (float)k;
    const Indexed& a = g_drawings.native(kArm + k);
    const Indexed& b = g_drawings.native(kArm + n);
    const Indexed& A = g_drawings.get(kArm + k);
    const Indexed& B = g_drawings.get(kArm + n);
    Picture pic;
    if (!a.w || !b.w || !A.w || !B.w)
        return pic;
    constexpr int R = 96;                           // (arms reach up to 95 pixels)
    pic.w = pic.h = 2 * R, pic.ox = pic.oy = R;
    pic.argb.assign((size_t)pic.w * pic.h, 0);
    auto native = [](const Indexed& d, int x, int y) { return d.at(x + d.ox, y + d.oy); };
    const float px = kElbow[k][0], py = kElbow[k][1];
    // Drawn from the drawing before halfway, the one after from then on.
    const bool late = t >= 0.5f;
    const Indexed& from = late ? b : a;
    const Indexed& other = late ? a : b;
    const Indexed& big = late ? B : A;
    const float th = late ? -kElbow[k][2] * (1 - t) : kElbow[k][2] * t;
    const float c = std::cos(-th), s = std::sin(-th);
    for (int y = 0; y < pic.h; y++)
        for (int x = 0; x < pic.w; x++) {
            const int X = x - R, Y = y - R;
            uint32_t out = 0;
            // The moving part (pixels unlike the other drawing), turned.
            const float dx = (float)X + 0.5f - px, dy = (float)Y + 0.5f - py;
            const float xs = dx * c - dy * s + px, ys = dx * s + dy * c + py;
            const int nx = (int)std::floor(xs), ny = (int)std::floor(ys);
            const uint8_t m = native(from, nx, ny);
            if (m && m != native(other, nx, ny))
                if (const uint8_t v = big.at((int)std::floor(xs * kBig) + big.ox, (int)std::floor(ys * kBig) + big.oy))
                    out = 0xFF000000u | colors[v];
            // The part both drawings share stays, under the moving part.
            if (!out) {
                const uint8_t v = native(a, X, Y);
                if (v && v == native(b, X, Y))
                    out = 0xFF000000u | colors[v];
            }
            pic.argb[(size_t)y * pic.w + x] = out;
        }
    return pic;
}

}  // namespace crab
