// Surround (Enhancements > Audio): the game's music and its effects, mixed for 5.1 and 7.1
// speakers. As the Castle of Illusion port's, without its stage 4 thunder. See
// docs/sound.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

class Surround {
public:
    static constexpr int kParts = 7;

    explicit Surround(int rate);

    // 6 channels (FL FR C LFE and the two surrounds) or 8 (FL FR C LFE BL BR SL SR), SDL's order.
    // Changing anything starts the delays and filters afresh.
    void set(int channels, int lfe_hz);
    int channels() const { return count; }
    void clear();

    // Each frame of `parts` is music L, R, effects panned L, R, effects on both, the moving
    // effect (the ship's death, a big explosion: both sides together) in 16-bit units, each
    // multiplied by `gain` (Game > Volume > Master), and where the moving effect has got to, 0
    // (front) to 1 (back). Appends to `out`.
    void mix(const float* parts, size_t frames, float gain, std::vector<int16_t>& out);

    float lowest_limit = 1;             // statistics: the furthest the limiter went down

private:
    struct Biquad {
        double b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        void low_pass(double hz, double q, int rate);
        double run(double x);
    };

    int rate, count = 0, lfe = 0;
    std::vector<float> delayed;         // the music's last samples (stereo) and the effects' (L, R,
    size_t at = 0;                      // both): 5 floats a frame, a ring
    Biquad low[2];                      // the LFE's low-pass, 24 dB an octave
    float limit = 1;
    float loudness = 0;                 // the effects' mean square, followed (their spread)
};
