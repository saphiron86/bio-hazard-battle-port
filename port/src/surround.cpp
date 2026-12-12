#include "surround.h"

#include <algorithm>
#include <cmath>

namespace {

// The music: the front speakers as in stereo, the surrounds a little lower and later (so it
// still comes from the front), and its bass in the LFE.
constexpr float kSurround = 0.6f;               // 5.1's surrounds, 7.1's sides: -4.4 dB
constexpr float kBack = 0.5f;                   // 7.1's backs: -6 dB
constexpr float kSurroundDelay = 0.012f;        // seconds (5.1)
constexpr float kSideDelay = 0.010f, kBackDelay = 0.015f;   // (7.1)
constexpr float kMusicLfe = 0.45f;              // -7 dB (receivers play the LFE 10 dB louder)
// The effects, by how loud they are just then (`spread`, 0-1, from their mean square followed
// over about 50 ms, between kQuiet and kLoud): the steady ones (shots) as before, three quarters
// of their power from the centre speaker and the rest from the front ones, the power together as
// in stereo; those panned to a side from that front speaker, as in stereo. The loud ones
// (explosions) spread round the room: the same power shared by the centre, the fronts and the
// surrounds (these a little later, for width), and more of their low end in the LFE. So they
// sound bigger, not louder.
constexpr float kQuiet = 2000, kLoud = 4500;    // the effects' level (16-bit units, RMS)
constexpr float kFollow = 0.050f;               // seconds
// Powers (of the effect's own, for one on both sides: 2 in all) when quiet and when loud.
constexpr float kCentreQuiet = 1.5f, kCentreLoud = 0.4f;
constexpr float kFrontQuiet = 0.25f, kFrontLoud = 0.4f;
constexpr float kAroundLoud = 0.4f;             // each surround (5.1); 7.1: sides and backs below
constexpr float kSideLoud = 0.25f, kBackLoud = 0.15f;
constexpr float kPannedAround = 0.4f;           // a panned one's power in its side's surround, loud
constexpr float kEffectsDelay = 0.008f;         // seconds: the surrounds' copy
constexpr float kEffectsLfe = 0.25f, kEffectsLfeLoud = 0.8f;
// The moving effect (the ship's death, a big explosion): from the front speakers with the LFE,
// round the sides (7.1) to the back as it dies away, an echo going round the room. Its power as
// an effect on both sides in stereo, shared by a pair of speakers at a time; the LFE's share falls
// from kMovingLfe to kEffectsLfe as it moves.
constexpr float kMovingLfe = 0.9f;
// With the speakers around them the effects sound louder than in stereo: turned down a little.
constexpr float kEffects = 0.78f;
constexpr float kCeiling = 32000, kRelease = 0.150f;

}  // namespace

void Surround::Biquad::low_pass(double hz, double q, int rate)
{
    const double w = 2 * 3.14159265358979 * hz / rate, alpha = std::sin(w) / (2 * q), c = std::cos(w);
    *this = Biquad();
    b1 = (1 - c) / (1 + alpha);
    b0 = b2 = b1 / 2;
    a1 = -2 * c / (1 + alpha);
    a2 = (1 - alpha) / (1 + alpha);
}

double Surround::Biquad::run(double x)
{
    const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
    x2 = x1, x1 = x;
    y2 = y1, y1 = y;
    return y;
}

Surround::Surround(int rate) : rate(rate) {}

void Surround::set(int channels, int lfe_hz)
{
    if (channels == count && lfe_hz == lfe)
        return;
    count = channels;
    lfe = lfe_hz;
    clear();
}

void Surround::clear()
{
    delayed.assign((size_t)(rate * kBackDelay + 2) * 5, 0.0f);
    loudness = 0;
    at = 0;
    low[0].low_pass(lfe, 0.5412, rate);             // (a fourth-order Butterworth's two halves)
    low[1].low_pass(lfe, 1.3066, rate);
    limit = 1;
}

void Surround::mix(const float* parts, size_t frames, float gain, std::vector<int16_t>& out)
{
    const size_t ring = delayed.size() / 5;
    auto delay = [&](float seconds) { return (at + ring - (size_t)(seconds * rate)) % ring * 5; };
    const float recover = 1 - std::exp(-1 / (kRelease * rate));
    const float follow = 1 - std::exp(-1 / (kFollow * rate));
    for (size_t i = 0; i < frames; i++, parts += kParts) {
        float p[kParts];
        for (int k = 0; k < 6; k++)
            p[k] = parts[k] * gain;
        const float moved = parts[6];                    // (0 front, 1 back)
        std::copy(p, p + 5, &delayed[at * 5]);
        // (The level before the Master volume: the same sounds spread at any volume.)
        const float e2 = (parts[2] * parts[2] + parts[3] * parts[3]) / 2 + parts[4] * parts[4];
        loudness += (e2 - loudness) * follow;
        const float t = std::clamp((std::sqrt(loudness) - kQuiet) / (kLoud - kQuiet), 0.0f, 1.0f);
        const float spread = t * t * (3 - 2 * t);
        auto mixed = [&](float quiet, float loud) { return std::sqrt(quiet + (loud - quiet) * spread); };
        const float front = kEffects * mixed(kFrontQuiet, kFrontLoud), centre = kEffects * mixed(kCentreQuiet, kCentreLoud);
        const float panned = kEffects * mixed(1, 1 - kPannedAround), panned_around = kEffects * mixed(0, kPannedAround);
        const float* fx = &delayed[delay(kEffectsDelay)];   // (the effects, a little earlier)
        float v[8];
        for (int side = 0; side < 2; side++) {
            v[side] = p[side] + panned * p[2 + side] + front * p[4];
            const float fx_around = panned_around * fx[2 + side];
            if (count == 8) {
                v[4 + side] = kBack * delayed[delay(kBackDelay) + side] + fx_around * 0.6f
                            + kEffects * mixed(0, kBackLoud) * fx[4];
                v[6 + side] = kSurround * delayed[delay(kSideDelay) + side] + fx_around * 0.8f
                            + kEffects * mixed(0, kSideLoud) * fx[4];
            } else {
                v[4 + side] = kSurround * delayed[delay(kSurroundDelay) + side] + fx_around
                            + kEffects * mixed(0, kAroundLoud) * fx[4];
            }
        }
        v[2] = centre * p[4];
        // The moving effect: front to back (5.1); front to sides, then sides to back (7.1).
        const float m = kEffects * p[5];
        if (count == 8) {
            const float a = (moved < 0.5f ? moved : moved - 0.5f) * 3.14159265f;
            const float from = m * std::cos(a), to = m * std::sin(a);
            for (int side = 0; side < 2; side++) {
                if (moved < 0.5f) {
                    v[side] += from;
                    v[6 + side] += to;
                } else {
                    v[6 + side] += from;
                    v[4 + side] += to;
                }
            }
        } else {
            const float a = moved * 1.5707963f;
            for (int side = 0; side < 2; side++) {
                v[side] += m * std::cos(a);
                v[4 + side] += m * std::sin(a);
            }
        }
        const double bass = kMusicLfe * (p[0] + p[1]) / 2
                          + (kEffectsLfe + (kEffectsLfeLoud - kEffectsLfe) * spread) * ((p[2] + p[3]) / 2 + p[4])
                          + (kMovingLfe + (kEffectsLfe - kMovingLfe) * moved) * p[5];
        v[3] = (float)low[1].run(low[0].run(bass));
        at = (at + 1) % ring;

        // All the speakers dip together if one would clip, and come back over 150 ms.
        limit += (1 - limit) * recover;
        float peak = 0;
        for (int c = 0; c < count; c++)
            peak = std::max(peak, std::fabs(v[c]));
        if (peak * limit > kCeiling)
            limit = kCeiling / peak;
        lowest_limit = std::min(lowest_limit, limit);
        for (int c = 0; c < count; c++)
            out.push_back((int16_t)std::clamp((int)(v[c] * limit), -32768, 32767));
    }
}
