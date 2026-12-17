// Lights from the game's objects: see lights.h.

#include "lights.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <unordered_map>

#include "smooth_enemies.h"

namespace lights {
namespace {

bool g_lighting = false, g_dark_cave = false;
std::vector<Light> g_built, g_sent, g_shown;   // (built; sent with the table; in the frame drawn)
PlaneGlow g_glow_built, g_glow_sent, g_glow_shown;
float g_dark_built = 0, g_dark_sent = 0, g_dark_shown = 0;
float g_darkness = 0;                           // the Dark Cave's, fading in and out
uint32_t g_frame = 0;                           // tables built (the sheath's flicker, the sparks' seeds)

uint16_t ram_w(const uint8_t* ram, uint32_t a) { return (uint16_t)(ram[a & 0xFFFF] << 8 | ram[(a + 1) & 0xFFFF]); }
uint32_t ram_l(const uint8_t* ram, uint32_t a) { return (uint32_t)ram_w(ram, a) << 16 | ram_w(ram, a + 2); }

constexpr uint32_t kStageIndex = 0xF1A9;        // 0-7 (stage 1-8)
constexpr uint32_t kPlaying = 0xF1FC;           // set while a stage is played
constexpr uint32_t kShips[2] = {0xF250, 0xF264};    // each player's Bioship object (0: none)
constexpr int kPowerStar = 0x0FE;               // the Power Star's drawings ($00E40E)

// The kinds of light, by the first drawing of an object's set (+$26, as its spawn descriptor
// sets it; +$28 picks the drawing within the set). Found from the objects of every weapon and
// every stage (docs/investigation.md, "Lighting"); colours come from the drawings themselves.
struct KindEntry {
    int first;
    uint16_t kind;
    float strength;     // how bright (1: a shot)
    float reach = 1.0f; // how far the glow spreads (times the radius its size gives)
    float r = -1.0f, g = 0.0f, b = 0.0f;    // a colour of its own (r < 0: the drawing's)
};
const KindEntry kKinds[] = {
    // The Bioship's own shots: the plasma beam ($00DF88, $00E016 its last pose; each Bioship its
    // own drawings: Orestes, Electra, Hecuba, Polyxena) and the charged Plasma Wall ($00E166).
    {0x0CE, PlayerShot, 1.0f},  {0x0D4, PlayerShot, 1.0f},  {0x0DA, PlayerShot, 1.0f},  {0x0E0, PlayerShot, 1.0f},
    {0x253, PlayerShot, 1.1f, 1.5f},     // (the Plasma Wall's orbs: a wider glow)
    {0x25E, Muzzle, 0.8f},      // the Plasma Wall's charge round the ship ($00F87E)
    // The Power Star's weapons (the seed weapons).
    {0x19F, PlayerShot, 0.8f},  // Implosion Pods ($00EB88)
    {0x1A4, Spark, 0.8f},       // an Implosion Pod bursting ($00ECA2)
    {0x1A8, PlayerShot, 1.0f},  // Plasma Ring ($00ECD8, $00ED34)
    // Each weapon's drawings by power (1, 2, 3: the power the weapon fired at picks the set).
    {0x1AD, PlayerShot, 1.0f}, {0x1AF, PlayerShot, 1.0f}, {0x1B1, PlayerShot, 1.0f},  // the Plasma Ring's ring ($00EF60)
    {0x1B7, PlayerShot, 1.0f}, {0x1BC, PlayerShot, 1.0f}, {0x1C1, PlayerShot, 1.0f},  // Spin Laser: a row of tiles ($00EFC6)
    {0x1C6, PlayerShot, 1.0f}, {0x1D3, PlayerShot, 1.0f}, {0x1E0, PlayerShot, 1.0f},  // Seeker Laser ($00F202, $0102FA)
    {0x1ED, PlayerShot, 1.0f}, {0x1F6, PlayerShot, 1.0f}, {0x1FF, PlayerShot, 1.0f},  // Fire Petal ($00F552)
    {0x208, PlayerShot, 1.0f}, {0x217, PlayerShot, 1.0f}, {0x226, PlayerShot, 1.0f},  // Nova ($00F5E8)
    // Bond ($00F68A): its drawings look alike at every power, so its glow grows with the power.
    {0x235, PlayerShot, 0.65f, 0.8f}, {0x23F, PlayerShot, 1.0f, 1.05f}, {0x249, PlayerShot, 1.8f, 1.5f},
    // Made by $00ECA2 (as the Implosion Pod's burst), by power: Fire Petal's burst, and the pieces
    // a Nova breaks into (shots of their own, flying out).
    {0x1F2, Spark, 0.8f}, {0x1FB, Spark, 0.8f}, {0x204, Spark, 0.8f},
    {0x20B, PlayerShot, 0.8f}, {0x20F, PlayerShot, 0.8f}, {0x213, PlayerShot, 0.8f},
    {0x21A, PlayerShot, 0.8f}, {0x21E, PlayerShot, 0.8f}, {0x222, PlayerShot, 0.8f},
    {0x229, PlayerShot, 0.8f}, {0x22D, PlayerShot, 0.8f}, {0x231, PlayerShot, 0.8f},
    // Bond's second object ($00F7C2), by power: a soft glow, no sparks, growing as Bond's.
    {0x239, Muzzle, 0.45f}, {0x243, Muzzle, 0.6f}, {0x24D, Muzzle, 1.0f},
    // The Power Star's flash as each weapon fires ($00EA9E, $00EB00).
    {0x112, Muzzle, 0.6f}, {0x128, Muzzle, 0.6f}, {0x13F, Muzzle, 0.6f},
    {0x162, Muzzle, 0.6f}, {0x174, Muzzle, 0.6f}, {0x18B, Muzzle, 0.6f},
    // Enemy shots: the aimed bullet every stage fires ($00FA7A), then each stage's own.
    {0x27C, EnemyShot, 1.0f},
    {0x32B, EnemyShot, 1.0f, 1.3f},     // stage 2: the rail gunner's fireball ($0097DE)
    {0x44B, EnemyShot, 0.8f},   // stage 4: bolts
    {0x51F, EnemyShot, 0.9f}, {0x568, EnemyShot, 0.9f},  // stage 5 (and its volcanoes' rocks below)
    {0x58F, EnemyShot, 0.9f}, {0x5AD, EnemyShot, 0.9f}, {0x5B1, EnemyShot, 0.9f},   // stage 6
    {0x5C1, EnemyShot, 0.9f},
    {0x5C2, EnemyShot, 0.9f}, {0x5D8, EnemyShot, 0.9f}, {0x5F7, EnemyShot, 0.9f},   // stage 7
    {0x69A, EnemyShot, 0.9f}, {0x2E9, EnemyShot, 0.9f},     // stage 8
    {0x33D, EnemyShot, 0.9f},   // stage 2's plant boss's vines ($01A368, $01A44E): not a shot, but kept glowing green
    // Stage 5's undersea volcanoes' rocks ($0134CA): glowing magma, whatever their drawing's colour.
    {0x56D, EnemyShot, 1.0f, 1.2f, 1.0f, 0.3f, 0.05f},
    // Stage 6's destroyer's great beam ($013D3E, 32-pixel pieces) and its start ($013CAC), in a
    // warm glow that shows on the bright sky (the pieces overlap: each faint).
    {0x5A3, Beam, 0.7f, 2.4f, 1.0f, 0.4f, 0.05f}, {0x59A, Beam, 0.9f, 1.8f, 1.0f, 0.4f, 0.05f},
    // Creatures with a soft glow: stage 5's jellyfish ($011C36; the large ones $011A9A, two
    // objects) and see-through fish ($011DEC, the large one $011FDA); stage 4's great crystals
    // that rise from the crystal caves' floor and ceiling ($00C45E-$00C5A0).
    {0x4EF, Creature, 0.35f, 1.1f}, {0x4E6, Creature, 0.5f, 1.4f},
    {0x508, Creature, 0.3f}, {0x513, Creature, 0.35f, 1.2f},
    {0x411, Creature, 0.55f}, {0x42A, Creature, 0.55f},
    // Stage 4's great worms crawling the cave floor ($00C736 on: head and links), flickering red
    // and blue-white; the glow follows the colour shown.
    {0x489, Creature, 0.5f, 1.2f},
    // Explosions' clouds ($00FCD6, $00FC58, $00FEC2), and a chain's links bursting ($00FD5E: the
    // long snakes of stages 2 and 8).
    {0x283, Explosion, 0.65f}, {0x28D, Explosion, 0.8f}, {0x2A1, Explosion, 0.45f},
    {0x297, Explosion, 0.35f},
};

// The Dark Cave's light on stage 4's boss ($00CED0 on: its head, its tail's links), brighter and
// wider than other enemies'.
struct DarkEntry {
    int first;
    float radius, light;
};
const DarkEntry kDarkKinds[] = {{0x496, 100.0f, 0.6f}, {0x49A, 30.0f, 0.45f}, {0x4BA, 30.0f, 0.45f}};
constexpr uint32_t kSparkRoutine = 0x00F194;    // a player's shot hitting: each weapon's own drawing
constexpr uint32_t kNeverShown = 0x011D0E;      // stage 5's fish generators, past the console's edge

const KindEntry* entry_of(int first)
{
    for (const KindEntry& e : kKinds)
        if (e.first == first)
            return &e;
    return nullptr;
}

// A drawing's colour counts and place, read once.
struct Stats {
    bool ok = false;
    int count[16] = {};
    float cx = 0, cy = 0;
    int w = 0, h = 0;
    float left = 0;     // the drawing's left edge from the object's place (unflipped)
};
std::unordered_map<int, Stats> g_stats;

const Stats& stats_of(const uint8_t* rom, size_t size, int index)
{
    auto found = g_stats.find(index);
    if (found != g_stats.end())
        return found->second;
    Stats s;
    s.ok = smooth_enemies::drawing_stats(rom, size, index, s.count, s.cx, s.cy, s.w, s.h, &s.left);
    return g_stats.emplace(index, s).first->second;
}

// The largest of a set's drawings (an explosion's set: ten, growing then fading), its burst's size.
std::unordered_map<int, int> g_set_sizes;
int set_size(const uint8_t* rom, size_t size, int first)
{
    auto found = g_set_sizes.find(first);
    if (found != g_set_sizes.end())
        return found->second;
    int most = 0;
    for (int i = 0; i < 10; i++) {
        const Stats& s = stats_of(rom, size, first + i);
        if (s.ok)
            most = std::max({most, s.w, s.h});
    }
    return g_set_sizes.emplace(first, most).first->second;
}

// The light's colour from the drawing's pixels in its palette line: bright and coloured pixels
// count most, then the colour is taken to full brightness. Dark drawings (a black ball) get a
// colour by kind.
void color_of(const Stats& s, const uint32_t* colors, int line, unsigned kind, float& r, float& g, float& b)
{
    double sr = 0, sg = 0, sb = 0, sw = 0, brightest = 0;
    for (int i = 1; i < 16; i++) {
        if (!s.count[i])
            continue;
        const uint32_t c = colors[(line * 16 + i) & 63];
        const double cr = ((c >> 16) & 255) / 255.0, cg = ((c >> 8) & 255) / 255.0, cb = (c & 255) / 255.0;
        const double luma = 0.3 * cr + 0.59 * cg + 0.11 * cb;
        const double sat = std::max({cr, cg, cb}) - std::min({cr, cg, cb});
        const double w = s.count[i] * luma * luma * (0.25 + sat);
        sr += cr * w, sg += cg * w, sb += cb * w, sw += w;
        brightest = std::max(brightest, luma);
    }
    if (sw <= 0 || brightest < 0.2) {
        if (kind == Creature) {
            r = 0.6f, g = 0.75f, b = 1.0f;
            return;
        }
        if (kind == EnemyShot)
            r = 1.0f, g = 0.35f, b = 0.15f;
        else
            r = 1.0f, g = 0.85f, b = 0.6f;
        return;
    }
    sr /= sw, sg /= sw, sb /= sw;
    const double top = std::max({sr, sg, sb, 1e-6});
    r = float(sr / top), g = float(sg / top), b = float(sb / top);
}


float smoothstep(float a, float b, float x)
{
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Sparks and embers: the port's own, in level pixels (the picture's place plus the camera,
// $FFF22A/$FFF22E), so they stay where they were thrown as the level scrolls on.
struct Particle {
    float x, y, vx, vy;
    float age, life, size, phase;
    bool ember;
};
std::vector<Particle> g_particles;              // (oldest first)
constexpr size_t kMaxParticles = 1400;          // (past it the oldest make room)
uint32_t g_seed = 1;
// Each lit object's age in tables (by its address and drawing), and the last table it was seen in:
// the game draws busy scenes' objects every other frame, so one not seen for a few tables is new.
struct Seen {
    int age;
    uint32_t last;
};
std::unordered_map<uint32_t, Seen> g_ages;
// Each stage's boss, and how its defeat shows in its object: it turns into an explosion, its hit
// box is cleared ($16-$19), or its routine becomes its death's. (Stage 1 has none; stage 6's is
// the destroyer's last engine; stage 8's the object steering the plane B boss.)
enum class Defeat { Exploded, Disarmed, Routine };
struct BossEnd {
    int first;
    Defeat how;
    uint32_t routine = 0;
    bool unplaced = false;  // its object not where it is drawn (a plane): the finale where it first bursts
};
const BossEnd kBosses[8] = {
    {-1, Defeat::Exploded},     {0x32F, Defeat::Disarmed}, {0x3D8, Defeat::Exploded},
    {0x496, Defeat::Disarmed},  {0x516, Defeat::Disarmed}, {0x571, Defeat::Exploded},
    {0x63A, Defeat::Routine, 0x016170}, {0x007, Defeat::Routine, 0x018E82, true},
};
struct BossSeen {
    int first;
    uint32_t routine;
    bool armed;         // its hit box set
    uint32_t last;
    float x, y, size;   // level pixels
};
std::unordered_map<uint16_t, BossSeen> g_bosses;
// A boss's finale: a great flash swelling out, a ring of sparks and a storm of them and embers, a
// chain of bursts over its body, and the game's own explosions bursting harder while it lasts.
struct Finale {
    bool on = false;
    uint32_t start = 0;
    float x = 0, y = 0, size = 0;   // level pixels
    int waiting = 0;                // (unplaced: the explosions still to come before it starts)
    float sum_x = 0, sum_y = 0;
};
Finale g_finale;
constexpr uint32_t kFinaleTables = 360;

float random01()
{
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 17;
    g_seed ^= g_seed << 5;
    return (g_seed >> 8) / 16777216.0f;
}

// A burst at (x, y) (level pixels): `count` sparks, `speed` the fastest, `embers` the share that
// linger and drift as embers, `life` the sparks' longest; `ring`: all at nearly the one speed (a
// ring swelling out); `ember_life` the embers' shortest.
void burst(float x, float y, int count, float speed, float embers, float life, uint32_t seed, bool ring = false,
           float ember_life = 45.0f)
{
    g_seed = seed * 2654435761u + g_frame * 40503u + 1;
    if (g_particles.size() + count > kMaxParticles)
        g_particles.erase(g_particles.begin(), g_particles.begin() + std::min(g_particles.size(), g_particles.size() + count - kMaxParticles));
    for (int i = 0; i < count; i++) {
        Particle p;
        const float angle = random01() * 6.2831853f;
        const float v = speed * (ring ? 0.92f + 0.08f * random01() : 0.25f + 0.75f * std::pow(random01(), 0.7f));
        p.x = x + (random01() - 0.5f) * 6.0f;
        p.y = y + (random01() - 0.5f) * 6.0f;
        p.vx = std::cos(angle) * v;
        p.vy = std::sin(angle) * v - (ring ? 0.0f : 0.35f * speed * 0.4f);
        p.ember = random01() < embers;
        p.age = 0;
        p.life = p.ember ? ember_life * (1.0f + random01()) : life * (ring ? 0.85f + 0.15f * random01() : 0.45f + 0.55f * random01());
        p.size = p.ember ? 1.7f + random01() * 0.6f : 2.2f + random01() * 1.4f;
        p.phase = random01() * 6.2831853f;
        if (p.ember)
            p.vx *= 0.5f, p.vy *= 0.5f;
        g_particles.push_back(p);
    }
}

// A spark's colour as it cools: white, yellow, orange, deep red (heat 1 to 0).
void heat_color(float heat, float& r, float& g, float& b)
{
    struct C { float r, g, b; };
    const C white{1.0f, 1.0f, 0.9f}, yellow{1.0f, 0.82f, 0.4f}, orange{1.0f, 0.45f, 0.1f}, red{0.55f, 0.07f, 0.03f};
    auto mix = [](C a, C b, float t) { return C{a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; };
    C c = heat > 0.75f ? mix(yellow, white, (heat - 0.75f) / 0.25f)
        : heat > 0.45f ? mix(orange, yellow, (heat - 0.45f) / 0.3f)
        : mix(red, orange, heat / 0.45f);
    r = c.r, g = c.g, b = c.b;
}

// Moves the sparks a frame and gives each a light (`cam_x`, `cam_y`: the camera).
void move_particles(int cam_x, int cam_y, int margin, int bottom)
{
    size_t kept = 0;
    for (Particle& p : g_particles) {
        p.age += 1;
        if (p.age >= p.life)
            continue;
        p.x += p.vx, p.y += p.vy;
        if (p.ember) {
            p.vx *= 0.97f;
            p.vy = p.vy * 0.97f + 0.006f;           // (drifting, barely falling)
        } else {
            p.vx *= 0.93f;
            p.vy = p.vy * 0.93f + 0.045f;           // (slowed, falling)
        }
        g_particles[kept++] = p;
        const float x = p.x - cam_x, y = p.y - cam_y;
        if (x < -margin - 8 || x > 320 + margin + 8 || y < -8 || y > bottom)
            continue;
        const float t = p.age / p.life;
        const float heat = p.ember ? 0.42f * (1.0f - t) : 1.0f - t;
        Light l;
        l.x0 = l.x1 = x;
        l.y0 = l.y1 = y;
        l.radius = p.size * (p.ember ? 1.6f : 1.0f + 0.7f * heat);
        heat_color(heat, l.r, l.g, l.b);
        float bright = (p.ember ? 1.4f * (0.65f + 0.35f * std::sin(p.age * 0.45f + p.phase)) : 2.2f)
                     * std::min(1.0f, (1.0f - t) * 4.0f);
        l.r *= bright, l.g *= bright, l.b *= bright;
        l.light = 0.3f * heat;
        l.kind = p.ember ? Explosion : Spark;
        g_built.push_back(l);
    }
    g_particles.resize(kept);
}

// An object's place as drawn: its drawing's centre, in picture pixels.
bool place_of(const uint8_t* ram, const uint8_t* rom, size_t rom_size, uint16_t obj, const Stats*& stats,
              float& x, float& y)
{
    const int16_t first = (int16_t)ram_w(ram, obj + 0x26);
    if (first < 0)
        return false;
    const Stats& s = stats_of(rom, rom_size, ram[obj + 0x28] + first);
    if (!s.ok)
        return false;
    const uint8_t flags = ram[obj];
    x = (int16_t)ram_w(ram, obj + 0x2C), y = (int16_t)ram_w(ram, obj + 0x30);
    if (flags & 2)
        x -= (int16_t)ram_w(ram, 0xF22A), y -= (int16_t)ram_w(ram, 0xF22E);
    x += flags & 8 ? -s.cx : s.cx;
    y += flags & 0x10 ? -s.cy : s.cy;
    stats = &s;
    return true;
}

// A boss beaten: its finale starts, where it was.
void start_finale(const BossSeen& b, bool unplaced = false)
{
    g_finale = Finale{true, g_frame, b.x, b.y, b.size};
    if (unplaced) {
        g_finale.waiting = 3;
        return;
    }
    const uint32_t seed = (uint32_t)(b.x * 7.0f + b.y * 13.0f);
    burst(b.x, b.y, 80, 7.0f, 0.0f, 34.0f, seed, true);                 // (the ring)
    burst(b.x, b.y, 150, 6.0f, 0.45f, 80.0f, seed + 1, false, 90.0f);   // (the storm)
}

// Watches the stage's boss (`first` its drawing) for its defeat: each object wearing its drawing,
// its routine and hit box, and where it was last.
void watch_boss(const uint8_t* ram, const uint8_t* rom, size_t rom_size, const BossEnd& boss, uint16_t obj,
                int first, uint32_t routine, unsigned kind, int cam_x, int cam_y)
{
    auto it = g_bosses.find(obj);
    const bool known = it != g_bosses.end() && g_frame - it->second.last <= 8 && it->second.first == boss.first;
    if (first != boss.first) {
        if (known && boss.how == Defeat::Exploded && kind == Explosion) {
            start_finale(it->second);
            g_bosses.erase(it);
        }
        return;
    }
    const Stats* sp = nullptr;
    float x, y;
    if (!place_of(ram, rom, rom_size, obj, sp, x, y))
        return;
    const bool armed = ram_l(ram, obj + 0x16) != 0;
    if (known && !g_finale.on) {
        const BossSeen& was = it->second;
        if ((boss.how == Defeat::Disarmed && was.armed && !armed)
            || (boss.how == Defeat::Routine && routine == boss.routine && was.routine != routine)) {
            BossSeen now = was;
            now.x = x + cam_x, now.y = y + cam_y;
            start_finale(now, boss.unplaced);
        }
    }
    g_bosses[obj] = BossSeen{first, routine, armed, g_frame, x + cam_x, y + cam_y, (float)std::max(sp->w, sp->h)};
}

// The finale's light, `t` tables on: a great flash swelling out from the boss as it cools, the
// whole screen lit a moment, and a chain of bursts over its body.
void finale(float t, int cam_x, int cam_y)
{
    const Finale& f = g_finale;
    const float x = f.x - cam_x, y = f.y - cam_y;
    if (t < 90.0f) {
        Light l;
        l.x0 = l.x1 = x;
        l.y0 = l.y1 = y;
        l.radius = f.size * 0.5f + 30.0f + 150.0f * (1.0f - std::exp(-t / 10.0f));
        heat_color(std::max(0.0f, 1.0f - t / 70.0f), l.r, l.g, l.b);
        const float bright = 2.6f * std::exp(-t / 18.0f);
        l.r *= bright, l.g *= bright, l.b *= bright;
        l.light = std::min(1.0f, bright);
        l.kind = Explosion;
        g_built.push_back(l);
    }
    if (t < 30.0f) {                                    // (the screen, washed with light)
        Light l;
        l.x0 = l.x1 = x;
        l.y0 = l.y1 = y;
        l.radius = 420.0f;
        const float bright = 0.6f * std::exp(-t / 7.0f);
        l.r = bright, l.g = bright * 0.9f, l.b = bright * 0.7f;
        l.light = bright;
        l.kind = Explosion;
        g_built.push_back(l);
    }
    for (int at : {6, 16, 28, 42, 58, 76, 96, 120}) {   // (the chain, each with its own flash)
        const float dt = t - at;
        if (dt < 0.0f || dt >= 14.0f)
            continue;
        g_seed = f.start * 9781u + at * 7919u + 1;
        const float spread = f.size * 0.6f + 12.0f;
        const float bx = f.x + (random01() - 0.5f) * 2.0f * spread, by = f.y + (random01() - 0.5f) * 2.0f * spread;
        if (dt == 0.0f)
            burst(bx, by, 36, 4.2f, 0.4f, 55.0f, f.start + at, false, 70.0f);
        Light l;
        l.x0 = l.x1 = bx - cam_x;
        l.y0 = l.y1 = by - cam_y;
        l.radius = 60.0f + 2.0f * dt;
        const float bright = 2.2f * std::exp(-dt / 4.0f);
        l.r = bright, l.g = bright * 0.72f, l.b = bright * 0.36f;
        l.light = std::min(1.0f, bright);
        l.kind = Explosion;
        g_built.push_back(l);
    }
}

}  // namespace

void set_lighting(bool on)
{
    if (on == g_lighting)
        return;
    g_lighting = on;
    clear();
}
void set_dark_cave(bool on)
{
    if (on == g_dark_cave)
        return;
    g_dark_cave = on;
    clear();
}
bool enabled() { return g_lighting || g_dark_cave; }

void table_built(const uint8_t* ram, const uint8_t* rom, size_t rom_size, const uint32_t* colors, int margin)
{
    g_built.clear();
    g_dark_built = 0;
    if (!enabled())
        return;
    g_frame++;
    const int stage = ram[kStageIndex];
    const bool playing = ram_w(ram, kPlaying) != 0;
    // The Dark Cave: stage 4, fading in over a second and a half, out over less.
    const float target = g_dark_cave && playing && stage == 3 ? 1.0f : 0.0f;
    g_darkness = std::clamp(target, g_darkness - 1.0f / 45.0f, g_darkness + 1.0f / 90.0f);
    g_dark_built = g_darkness;
    const bool dark = g_darkness > 0;
    const int bottom = (int16_t)ram_w(ram, 0xF116);     // (the play area's last line: the HUD below)
    const int cam_x = (int16_t)ram_w(ram, 0xF22A), cam_y = (int16_t)ram_w(ram, 0xF22E);
    const uint16_t ships[2] = {ram_w(ram, kShips[0]), ram_w(ram, kShips[1])};
    int hit_bursts = 0;
    const BossEnd* boss = g_lighting && playing && stage < 8 && kBosses[stage].first >= 0 ? &kBosses[stage] : nullptr;
    const float finale_t = g_finale.on ? (float)(g_frame - g_finale.start) : 1e9f;
    if (finale_t >= kFinaleTables)
        g_finale.on = false;
    uint16_t obj = 0xA5E2;
    int count = ram_w(ram, 0xA5A6);                     // (the builder's loop, as strip_sprites)
    for (int guard = 0; count > 0 && guard < 1024; guard++) {
        obj = ram_w(ram, obj + 4);
        const uint16_t word = ram_w(ram, obj);
        if (!word)
            continue;
        count--;
        const int16_t first = (int16_t)ram_w(ram, obj + 0x26);
        if (first < 0)
            continue;
        const uint32_t routine = ram_l(ram, obj + 0x0A) & 0xFFFFFF;
        if (routine == kNeverShown)                     // (stage 5's fish generators: never on screen)
            continue;
        unsigned kind = (routine & 0xFFFFFF) == kSparkRoutine ? Spark : 0;
        const KindEntry* e = entry_of(first);
        if (!kind && e)
            kind = e->kind;
        if (!kind && dark)                              // (the Dark Cave: the Bioships, the Power Star, the rest)
            kind = obj == ships[0] || obj == ships[1] || first == kPowerStar ? Ship : Enemy;
        if (boss)
            watch_boss(ram, rom, rom_size, *boss, obj, first, routine, kind, cam_x, cam_y);
        if (!kind || (!g_lighting && !dark))
            continue;
        // Its tables seen (drawn or not): an explosion flashes as it starts, and throws sparks.
        const uint32_t key = (uint32_t)obj << 16 | (uint16_t)first;
        int age = 0;
        if (kind == Explosion || kind == Spark) {
            auto seen = g_ages.find(key);
            age = seen != g_ages.end() && g_frame - seen->second.last <= 4 ? seen->second.age + 1 : 0;
            g_ages[key] = Seen{age, g_frame};
        }
        const Stats* sp = nullptr;
        float x, y;
        if (!place_of(ram, rom, rom_size, obj, sp, x, y))
            continue;
        const Stats& s = *sp;
        // How big the explosion is (its set's largest drawing: $28D's fireball 46 pixels, $283's
        // cloud 32, $2A1's puff 16): the large ones burst harder.
        const float big = kind == Explosion ? std::clamp((set_size(rom, rom_size, first) - 24.0f) / 22.0f, 0.0f, 1.0f) : 0.0f;
        if (age == 0 && g_lighting) {                   // (thrown even when not drawn in its first table)
            if (kind == Explosion && g_finale.on && g_finale.waiting > 0) {    // (a plane boss: where it bursts)
                g_finale.sum_x += x + cam_x, g_finale.sum_y += y + cam_y;
                if (--g_finale.waiting == 0)
                    start_finale(BossSeen{0, 0, false, g_frame, g_finale.sum_x / 3.0f, g_finale.sum_y / 3.0f, std::max(g_finale.size, 90.0f)});
            }
            const bool grand = g_finale.on;             // (in a boss's finale: harder, longer)
            if (kind == Explosion)
                burst(x + cam_x, y + cam_y,
                      (std::clamp((int)(std::max(s.w, s.h) * 0.35f), 6, 16) + (int)(big * 26.0f)) * (grand ? 2 : 1) + (grand ? 12 : 0),
                      (2.6f + 1.6f * big) * (grand ? 1.35f : 1.0f), grand ? 0.45f : 0.3f,
                      (40.0f + 20.0f * big) * (grand ? 1.4f : 1.0f), key, false, grand ? 70.0f : 45.0f);
            else if (kind == Spark && hit_bursts++ < 3)     // (a few a table: hits come in streams)
                burst(x + cam_x, y + cam_y, 2, 2.6f, 0.0f, 9.0f, key);
        }
        const int8_t blink = (int8_t)ram[obj + 0x2A];   // (not drawn this frame: blinking)
        if (blink >= 0 && (int8_t)ram[obj + 0x2B] == blink)
            continue;
        const uint8_t flags = ram[obj];
        Light l;
        l.x0 = l.x1 = x;
        l.y0 = l.y1 = y;
        if (ram[obj + 1] & 0x20) {                      // a row of tiles: $52 cells long ($01056E)
            const int cells = ram_w(ram, obj + 0x52);
            if (!cells)
                continue;
            l.x0 = x - s.cx + 4;
            l.x1 = l.x0 + cells * 8 - 8;
        }
        if (std::max(l.x0, l.x1) < -margin - 24 || std::min(l.x0, l.x1) > 320 + margin + 24 || y < -24
            || y > bottom + 24)
            continue;
        const float size = (float)std::max(s.w, s.h);
        l.kind = (uint16_t)kind;
        if (kind == Ship || kind == Enemy) {            // (light only: no glow)
            l.r = l.g = l.b = 0;
            const bool star = first == kPowerStar;
            l.radius = kind == Enemy ? std::clamp(size * 0.7f + 8.0f, 14.0f, 48.0f) : star ? 52.0f : 104.0f;
            l.light = kind == Enemy ? 0.3f : star ? 0.7f : 1.0f;
            for (const DarkEntry& d : kDarkKinds)
                if (kind == Enemy && d.first == first)
                    l.radius = d.radius, l.light = d.light;
            g_built.push_back(l);
            continue;
        }
        const float strength = e ? e->strength : 0.9f;
        const float reach = e ? e->reach : 1.0f;
        float flash = 1.0f;
        if (kind == Explosion && g_lighting)
            flash = 1.0f + (0.8f + 0.5f * big + (g_finale.on ? 1.0f : 0.0f)) * std::max(0.0f, 1.0f - age / (8.0f + 4.0f * big));
        l.radius = std::clamp(size * 0.6f + 10.0f, 12.0f, 40.0f) * (kind == Explosion ? 1.6f : 1.0f) * reach;
        if (ram[obj + 1] & 0x20)
            l.radius = std::clamp(s.h * 0.8f + 8.0f, 12.0f, 24.0f);
        l.radius *= 1.0f + 0.25f * (flash - 1.0f);
        if (g_lighting) {
            if (e && e->r >= 0)
                l.r = e->r, l.g = e->g, l.b = e->b;
            else
                color_of(s, colors, (flags >> 5) & 3, kind, l.r, l.g, l.b);
            l.r *= strength * flash, l.g *= strength * flash, l.b *= strength * flash;
        } else {
            l.r = l.g = l.b = 0;
        }
        l.light = kind == Explosion || kind == Beam ? 1.0f : kind == Muzzle ? 0.5f : std::min(1.0f, 0.6f * strength);
        g_built.push_back(l);
    }
    if (g_frame % 64 == 0) {                            // (the long gone forgotten)
        for (auto it = g_ages.begin(); it != g_ages.end();)
            it = g_frame - it->second.last > 8 ? g_ages.erase(it) : std::next(it);
        for (auto it = g_bosses.begin(); it != g_bosses.end();)
            it = g_frame - it->second.last > 8 ? g_bosses.erase(it) : std::next(it);
    }
    if (g_finale.on && g_lighting && !g_finale.waiting)
        finale(finale_t, cam_x, cam_y);
    if (g_lighting)
        move_particles(cam_x, cam_y, margin, bottom);
    else
        g_particles.clear();
    // Stage 1's plasma sheath: rising as the clouds come (the camera, $FFF22A, as the descent's
    // place), gone in the blue sky. The Bioship falls more than it flies on: the bow is under
    // it, facing down and a little forward, the streaks trailing up and back (as a capsule's).
    if (g_lighting && playing && stage == 0) {
        const float heat = smoothstep(0x3C, 0x55, (float)cam_x) * (1.0f - smoothstep(0x98, 0xB8, (float)cam_x));
        for (uint16_t ship : ships) {
            const Stats* sp = nullptr;
            float x, y;
            if (heat <= 0.01f || !ship || !ram_w(ram, ship) || !place_of(ram, rom, rom_size, ship, sp, x, y))
                continue;
            const int8_t blink = (int8_t)ram[ship + 0x2A];
            if (blink >= 0 && (int8_t)ram[ship + 0x2B] == blink)
                continue;
            const float facing = ram[ship] & 8 ? -1.0f : 1.0f;
            const float mx = 0.42f * facing / 1.0846f, my = 1.0f / 1.0846f;     // (the way it falls)
            const float r = std::clamp(sp->w * 0.5f, 14.0f, 30.0f);
            const float in = sp->h * 0.5f - r * 0.55f;  // (the bow's centre: its shell just under the hull)
            const float len = sp->h + 56.0f;
            Light l;
            // Centred on the ship from tail to nose, each Bioship by its own (measured from its
            // pixels and the bow's: Orestes $0A6, Electra $0B0, Hecuba $0BA, Polyxena $0C4), the
            // bow's shell, facing a little forward, leaving as much past the nose as behind the tail.
            const uint16_t drawing = ram_w(ram, ship + 0x26);
            const float shift = drawing == 0x0B0 ? 4.5f : drawing == 0x0C4 ? 4.0f : 2.8f;
            const float mid = x - facing * sp->cx + facing * (sp->left + sp->w * 0.5f);
            l.x1 = mid + facing * shift + mx * in, l.y1 = y + my * in;
            l.x0 = l.x1 - mx * len, l.y0 = l.y1 - my * len;     // the streaks' end
            l.radius = r;
            l.r = 1.3f * heat, l.g = 0.62f * heat, l.b = 0.34f * heat;
            l.time = (float)g_frame;
            l.kind = Sheath;
            g_built.push_back(l);
        }
    }
    // Stage 4's crystal caves (level x $1C60-$203C, plane A's palette line 3): they glow in
    // their own colours (which cycle from green to red), the white points glinting.
    g_glow_built = PlaneGlow{};
    if (g_lighting && playing && stage == 3 && cam_x > 0x1C60 - 400 && cam_x < 0x203C + 40) {
        PlaneGlow& p = g_glow_built;
        p.on = true;
        for (int i : {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 14})
            p.mask[1] |= 1u << (16 + i);                // (colour 48 + i)
        p.spark = 48 + 1;
        p.lo = 0x1C60, p.hi = 0x203C;
        p.camera = cam_x;
        p.gain = 0.4f;
        p.time = (float)g_frame;
    }
}

void table_sent()
{
    g_sent = g_built;
    g_dark_sent = g_dark_built;
    g_glow_sent = g_glow_built;
}

void frame_start()
{
    g_shown = g_sent;
    g_dark_shown = g_dark_sent;
    g_glow_shown = g_glow_sent;
}

const std::vector<Light>& shown() { return g_shown; }
float shown_darkness() { return g_dark_shown; }
const PlaneGlow& shown_plane_glow() { return g_glow_shown; }

void clear()
{
    g_built.clear();
    g_sent.clear();
    g_shown.clear();
    g_particles.clear();
    g_ages.clear();
    g_bosses.clear();
    g_finale = Finale{};
    g_glow_built = g_glow_sent = g_glow_shown = PlaneGlow{};
    g_darkness = g_dark_built = g_dark_sent = g_dark_shown = 0;
}

}  // namespace lights
